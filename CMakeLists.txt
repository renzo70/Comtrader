cmake_minimum_required(VERSION 3.17)
project(Comtrader VERSION 0.2.0 LANGUAGES CXX)

# What `comtrader version` says: this number, with -dev between releases (a
# release: the suffix taken off, the commit tagged vX.Y.Z, the suffix put
# back on the next), and the commit it is built from (cmake/Version.cmake).
set(COMTRADER_VERSION "${PROJECT_VERSION}-dev")

# With no build type said, the fast one: a record of a million samples takes
# ten times longer without it.
get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT multi_config AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The web build (emcmake cmake ...): C++ exceptions as WebAssembly's own, in
# every object and at the link.
if(EMSCRIPTEN)
    add_compile_options(-fwasm-exceptions -msimd128)     # (and its vector instructions: the plot's pixels)
    add_link_options(-fwasm-exceptions)
endif()

# The library: readers, the canonical store, writers and measurements. No
# command line, no project state, no drawing: what another program links to
# read a record and measure it (tests/library_use.cpp is the smallest one).
add_library(comtrader_lib STATIC
        Comtrader/lib/Record.cpp
        Comtrader/store/Store.cpp
        Comtrader/measure/Measure.cpp
        Comtrader/measure/Fault.cpp
        Comtrader/measure/Envelope.cpp
        Comtrader/measure/Pwm.cpp
        # Reused core (parser), headless-safe (no drawing)
        Comtrader/core/Comtrade.cpp
        Comtrader/core/cfg_analog.cpp
        Comtrader/core/cfg_digital.cpp
        Comtrader/core/Signal.cpp
        Comtrader/core/SignalFile.cpp
        Comtrader/core/Limits.cpp
        # IO layer
        Comtrader/io/ComtradeReader.cpp
        Comtrader/io/ComtradeWriter.cpp
        Comtrader/io/Pl4Reader.cpp
        Comtrader/io/CevReader.cpp)
set_target_properties(comtrader_lib PROPERTIES OUTPUT_NAME comtrader)
target_include_directories(comtrader_lib PUBLIC Comtrader)

# The figures (plot) are drawn by Comtrader/draw/: PDF, SVG and PNG written
# here, no library. Their two fonts go into the binary as byte arrays, read
# by draw::Font: no system font is consulted, so a figure is the same on
# every machine.
set(FONT_GEN_DIR ${CMAKE_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${FONT_GEN_DIR})
function(embed_font var ttf out)
    add_custom_command(
        OUTPUT ${out}
        COMMAND ${CMAKE_COMMAND}
                -DFONT_IN=${ttf} -DFONT_OUT=${out} -DVAR=${var}
                -P ${CMAKE_SOURCE_DIR}/cmake/EmbedFont.cmake
        DEPENDS ${ttf} ${CMAKE_SOURCE_DIR}/cmake/EmbedFont.cmake
        COMMENT "Embedding font ${ttf}")
endfunction()
embed_font(kFontSans ${CMAKE_SOURCE_DIR}/Comtrader/app/fonts/DejaVuSans.ttf ${FONT_GEN_DIR}/font_sans.cpp)
embed_font(kFontMono ${CMAKE_SOURCE_DIR}/Comtrader/app/fonts/JetBrainsMono-Regular.ttf ${FONT_GEN_DIR}/font_mono.cpp)

# The version and the commit, written again at each build (only when they
# change: a commit made, or changes made to the source).
set(VERSION_GEN ${FONT_GEN_DIR}/version.cpp)
# (the page's engine says the number alone: the page is kept in the
# repository, and a commit in it would change with every commit)
if(EMSCRIPTEN)
    set(VERSION_NOCOMMIT -DNOCOMMIT=1)
endif()
set(VERSION_ARGS -DSRC=${CMAKE_SOURCE_DIR} -DOUT=${VERSION_GEN} -DVERSION=${COMTRADER_VERSION} ${VERSION_NOCOMMIT}
                 -P ${CMAKE_SOURCE_DIR}/cmake/Version.cmake)
execute_process(COMMAND ${CMAKE_COMMAND} ${VERSION_ARGS})
add_custom_target(comtrader_version COMMAND ${CMAKE_COMMAND} ${VERSION_ARGS} BYPRODUCTS ${VERSION_GEN}
                  COMMENT "The version and the commit")

# The commands, all but the fault locators: what the command line and the
# web page's engine both hold.
set(COMTRADER_COMMAND_SOURCES
        ${VERSION_GEN}
        Comtrader/main.cpp
        Comtrader/app/Project.cpp
        Comtrader/app/CommandsCore.cpp
        Comtrader/app/CommandsRecord.cpp
        Comtrader/app/CommandsStore.cpp
        Comtrader/app/CommandsDerive.cpp
        Comtrader/app/CommandsAnalyze.cpp
        Comtrader/app/CommandsMeasure.cpp
        Comtrader/app/CommandsIntervals.cpp
        Comtrader/app/CommandsLook.cpp
        Comtrader/app/CommandsReport.cpp
        Comtrader/app/CommandsQuery.cpp
        Comtrader/app/CommandsAlign.cpp
        Comtrader/app/CommandsAnalysis.cpp
        Comtrader/app/CommandsTable.cpp
        Comtrader/app/CommandsPlot.cpp
        Comtrader/app/CommandsExport.cpp
        Comtrader/app/Findings.cpp
        Comtrader/app/FileMode.cpp
        Comtrader/draw/Font.cpp
        Comtrader/draw/Deflate.cpp
        Comtrader/draw/Canvas.cpp
        Comtrader/draw/Embedded.cpp
        Comtrader/view/Scope.cpp
        ${FONT_GEN_DIR}/font_sans.cpp
        ${FONT_GEN_DIR}/font_mono.cpp)

# The web page's engine: the commands and the library as one WebAssembly
# module, in one .js file that carries it (Comtrader/wasm/Api.cpp,
# web/engine.js). Built with Emscripten:
#     emcmake cmake -S . -B build-wasm -DCMAKE_BUILD_TYPE=Release
#     cmake --build build-wasm
# No fault locators. tests/engine.js runs it
# under node.
if(EMSCRIPTEN)
    add_executable(comtrader_engine ${COMTRADER_COMMAND_SOURCES} Comtrader/wasm/Api.cpp)
    target_compile_definitions(comtrader_engine PRIVATE COMTRADER_NO_MAIN)
    target_include_directories(comtrader_engine PRIVATE Comtrader)
    target_link_libraries(comtrader_engine PRIVATE comtrader_lib)
    add_dependencies(comtrader_engine comtrader_version)
    target_link_options(comtrader_engine PRIVATE
            --no-entry
            -sMODULARIZE=1 -sEXPORT_NAME=ComtraderEngine -sSINGLE_FILE=1
            -sENVIRONMENT=web,worker,node -sFORCE_FILESYSTEM=1
            -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=4194304
            -sEXPORTED_FUNCTIONS=_malloc,_free
            -sEXPORTED_RUNTIME_METHODS=FS,ccall,cwrap,UTF8ToString,HEAPF32,HEAPF64,HEAPU8)

    # The page: the viewer (web/) with the engine written into it, one file
    # that opens from the disk and that `comtrader view` serves. The native
    # build takes it from web/dist/ into the binary.
    set(VIEWER_PAGE ${CMAKE_SOURCE_DIR}/web/dist/comtrader.html)
    add_custom_command(
        OUTPUT ${VIEWER_PAGE}
        COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} ${CMAKE_SOURCE_DIR}/web/build.js
                $<TARGET_FILE:comtrader_engine> ${VIEWER_PAGE}
        DEPENDS comtrader_engine ${CMAKE_SOURCE_DIR}/web/build.js ${CMAKE_SOURCE_DIR}/web/viewer.html
                ${CMAKE_SOURCE_DIR}/web/viewer.css ${CMAKE_SOURCE_DIR}/web/viewer.js ${CMAKE_SOURCE_DIR}/web/engine.js
        COMMENT "Putting the page together")
    add_custom_target(comtrader_page ALL DEPENDS ${VIEWER_PAGE})

    # The demonstrator: a terminal with comtrader beside the same viewer, the
    # record of examples/1-comtrade open in it. Built here, not kept in the
    # repository: it is what is published as a web page.
    set(DEMO_PAGE ${CMAKE_BINARY_DIR}/demo/index.html)
    set(DEMO_EXAMPLE ${CMAKE_SOURCE_DIR}/examples/1-comtrade)
    add_custom_command(
        OUTPUT ${DEMO_PAGE}
        COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} ${CMAKE_SOURCE_DIR}/web/build.js --demo
                $<TARGET_FILE:comtrader_engine> ${DEMO_PAGE}
        DEPENDS comtrader_engine ${CMAKE_SOURCE_DIR}/web/build.js ${CMAKE_SOURCE_DIR}/web/viewer.html
                ${CMAKE_SOURCE_DIR}/web/viewer.css ${CMAKE_SOURCE_DIR}/web/viewer.js ${CMAKE_SOURCE_DIR}/web/engine.js
                ${CMAKE_SOURCE_DIR}/web/demo.html ${CMAKE_SOURCE_DIR}/web/demo.css ${CMAKE_SOURCE_DIR}/web/terminal.js
                ${DEMO_EXAMPLE}/sel421_ag_fault.cfg ${DEMO_EXAMPLE}/sel421_ag_fault.dat
        COMMENT "Putting the demonstrator together")
    add_custom_target(comtrader_demo ALL DEPENDS ${DEMO_PAGE})

    # Its tests run against the native command (the same answers, and the
    # one that serves the page): -DCOMTRADER_NATIVE=path/to/comtrader, by
    # default the one in build/. The page's needs a Firefox.
    set(COMTRADER_NATIVE ${CMAKE_SOURCE_DIR}/build/comtrader CACHE FILEPATH "The native comtrader, for the engine's tests")
    enable_testing()
    if(EXISTS ${COMTRADER_NATIVE})
        add_test(NAME engine COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} ${CMAKE_SOURCE_DIR}/tests/engine.js
                 $<TARGET_FILE:comtrader_engine> ${CMAKE_SOURCE_DIR}/examples ${COMTRADER_NATIVE})
        find_program(FIREFOX NAMES firefox firefox-esr)
        if(FIREFOX)
            # (with the ring's test writer beside the native command, the live mode too)
            get_filename_component(NATIVE_DIR ${COMTRADER_NATIVE} DIRECTORY)
            add_test(NAME viewer COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} ${CMAKE_SOURCE_DIR}/tests/viewer.js
                     ${VIEWER_PAGE} ${COMTRADER_NATIVE} ${CMAKE_SOURCE_DIR}/examples ${NATIVE_DIR}/test_ring_writer)
            set_tests_properties(viewer PROPERTIES ENVIRONMENT "FIREFOX=${FIREFOX}" TIMEOUT 300)
            add_test(NAME demo COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} ${CMAKE_SOURCE_DIR}/tests/demo.js
                     ${DEMO_PAGE} ${COMTRADER_NATIVE} ${CMAKE_SOURCE_DIR}/examples)
            set_tests_properties(demo PROPERTIES ENVIRONMENT "FIREFOX=${FIREFOX}" TIMEOUT 300)
        endif()
    endif()
    return()
endif()

# The command: the project (.comtrader/), the commands and the plots, on
# the library.
add_executable(comtrader
        ${COMTRADER_COMMAND_SOURCES}
        Comtrader/app/CommandsLocate.cpp
        Comtrader/app/CommandsView.cpp
        Comtrader/app/CommandsCapture.cpp)
target_link_libraries(comtrader PRIVATE comtrader_lib)
add_dependencies(comtrader comtrader_version)

# The page of `comtrader view` (web/dist/comtrader.html, made by the web
# build: see comtrader_engine above) goes into the binary when it is there.
# Without it the command still runs with --page FILE.
set(VIEWER_PAGE ${CMAKE_SOURCE_DIR}/web/dist/comtrader.html)
if(EXISTS ${VIEWER_PAGE})
    set(PAGE_GEN_DIR ${CMAKE_BINARY_DIR}/generated)
    file(MAKE_DIRECTORY ${PAGE_GEN_DIR})
    add_custom_command(
        OUTPUT ${PAGE_GEN_DIR}/viewer_page.cpp
        COMMAND ${CMAKE_COMMAND} -DFONT_IN=${VIEWER_PAGE} -DFONT_OUT=${PAGE_GEN_DIR}/viewer_page.cpp
                -DVAR=kViewerPage -P ${CMAKE_SOURCE_DIR}/cmake/EmbedFont.cmake
        DEPENDS ${VIEWER_PAGE} ${CMAKE_SOURCE_DIR}/cmake/EmbedFont.cmake
        COMMENT "Embedding the viewer's page")
    target_sources(comtrader PRIVATE ${PAGE_GEN_DIR}/viewer_page.cpp)
    target_compile_definitions(comtrader PRIVATE COMTRADER_HAS_PAGE)
else()
    message(STATUS "web/dist/comtrader.html not found: 'comtrader view' will need --page FILE")
endif()
find_package(Threads REQUIRED)
target_link_libraries(comtrader PRIVATE Threads::Threads)
if(WIN32)
    target_link_libraries(comtrader PRIVATE ws2_32)   # view's sockets (Winsock)
endif()
if(MINGW)
    # g++ on Windows: its own libraries inside the .exe, so it runs where it
    # is copied to, with no DLL beside it
    target_link_options(comtrader PRIVATE -static)
endif()

target_include_directories(comtrader PRIVATE Comtrader)

# cmake --install build [--prefix DIR]: the command alone, in DIR/bin (the
# page and the fonts are inside it). install.sh and install.ps1 use it.
include(GNUInstallDirs)
install(TARGETS comtrader RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# man comtrader (doc/comtrader.1.in, with the version and the date written
# in), in DIR/share/man/man1: where man looks for a command in DIR/bin. Not
# on Windows, which has no man (comtrader help COMMAND there).
string(TIMESTAMP COMTRADER_MAN_DATE "%Y-%m-%d" UTC)
configure_file(${CMAKE_SOURCE_DIR}/doc/comtrader.1.in ${CMAKE_BINARY_DIR}/comtrader.1 @ONLY)
if(NOT WIN32)
    install(FILES ${CMAKE_BINARY_DIR}/comtrader.1 DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
endif()

# tests: ctest in the build directory
enable_testing()

# the fault analysis of the library on faults made in the test, whose answers
# are known (every type, the phases turning a-c-b, cleared here or elsewhere)
add_executable(test_fault_analysis tests/fault_analysis.cpp)
target_link_libraries(test_fault_analysis PRIVATE comtrader_lib)
add_test(NAME fault_analysis COMMAND test_fault_analysis)

# draw/: the fonts, the subsets, deflate, PNG, PDF and SVG
add_executable(test_draw tests/draw.cpp Comtrader/draw/Font.cpp Comtrader/draw/Deflate.cpp Comtrader/draw/Canvas.cpp)
target_include_directories(test_draw PRIVATE Comtrader)
add_test(NAME draw COMMAND test_draw ${CMAKE_SOURCE_DIR}/Comtrader/app/fonts/DejaVuSans.ttf
         ${CMAKE_SOURCE_DIR}/Comtrader/app/fonts/JetBrainsMono-Regular.ttf)

# the viewer's plot
add_executable(test_scope tests/scope.cpp Comtrader/view/Scope.cpp Comtrader/draw/Font.cpp Comtrader/draw/Deflate.cpp
    Comtrader/draw/Canvas.cpp Comtrader/draw/Embedded.cpp ${FONT_GEN_DIR}/font_sans.cpp ${FONT_GEN_DIR}/font_mono.cpp)
target_link_libraries(test_scope PRIVATE comtrader_lib)
add_test(NAME scope COMMAND test_scope)

# the envelope a screen draws, against going over every sample
add_executable(test_envelope tests/envelope.cpp)
target_link_libraries(test_envelope PRIVATE comtrader_lib)
add_test(NAME envelope COMMAND test_envelope)

# 50 or 60 Hz, as the signals show it; and a run that has both
add_executable(test_frequency tests/frequency.cpp)
target_link_libraries(test_frequency PRIVATE comtrader_lib)
add_test(NAME frequency COMMAND test_frequency)

# the library alone, as another program would use it
add_executable(test_library_use tests/library_use.cpp)
target_link_libraries(test_library_use PRIVATE comtrader_lib)
add_test(NAME library_use COMMAND test_library_use
         ${CMAKE_SOURCE_DIR}/examples/1-comtrade/sel421_ag_fault.cfg)

# analyze on the examples' records, as files and in a project
# on Windows: the command, and view serving a project (Winsock)
if(WIN32)
    add_test(NAME windows COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_SOURCE_DIR}/tests/windows.ps1
             $<TARGET_FILE:comtrader> ${CMAKE_SOURCE_DIR}/examples)
endif()
if(NOT WIN32)
    add_test(NAME version COMMAND sh ${CMAKE_SOURCE_DIR}/tests/version.sh $<TARGET_FILE:comtrader>
             ${CMAKE_COMMAND} ${CMAKE_SOURCE_DIR})
    # the manual: every command in it, as the program lists them; help of one command
    add_test(NAME manual COMMAND sh ${CMAKE_SOURCE_DIR}/tests/manual.sh $<TARGET_FILE:comtrader>
             ${CMAKE_BINARY_DIR}/comtrader.1 ${CMAKE_COMMAND} ${CMAKE_BINARY_DIR})
    add_test(NAME analyze_file COMMAND sh ${CMAKE_SOURCE_DIR}/tests/analyze_file.sh $<TARGET_FILE:comtrader>
             ${CMAKE_SOURCE_DIR}/examples)
    # C37.111's records, as each revision allows them
    add_test(NAME comtrade_conformance COMMAND sh ${CMAKE_SOURCE_DIR}/tests/comtrade_conformance.sh
             $<TARGET_FILE:comtrader>)
endif()

# a run's store as CTP writes it: channels named as the case names them, in
# groups (P.v: P.a.v, P.b.v, P.c.v) that every list of channels takes
if(NOT WIN32)
    add_executable(test_store_writer tests/store_writer.cpp)
    add_test(NAME ctp_store COMMAND sh ${CMAKE_SOURCE_DIR}/tests/ctp_store.sh $<TARGET_FILE:comtrader>
             $<TARGET_FILE:test_store_writer> plot)
    add_test(NAME two_frequencies COMMAND sh ${CMAKE_SOURCE_DIR}/tests/frequency.sh $<TARGET_FILE:comtrader>
             $<TARGET_FILE:test_frequency>)
endif()

# view: what its server hands out and what it refuses (with curl); and a
# live ring written to the specification, for the live mode's tests
if(NOT WIN32)
    add_executable(test_ring_writer tests/ring_writer.cpp)
    target_link_libraries(test_ring_writer PRIVATE Threads::Threads)
    add_test(NAME view_serve COMMAND sh ${CMAKE_SOURCE_DIR}/tests/view_serve.sh $<TARGET_FILE:comtrader>
             ${CMAKE_SOURCE_DIR}/examples $<TARGET_FILE:test_ring_writer>)
    set_tests_properties(view_serve PROPERTIES TIMEOUT 120)
    add_test(NAME capture COMMAND sh ${CMAKE_SOURCE_DIR}/tests/capture.sh $<TARGET_FILE:comtrader> $<TARGET_FILE:test_ring_writer>)
    set_tests_properties(capture PROPERTIES TIMEOUT 120)
endif()

# look and soe on a record's file, outside any project
if(NOT WIN32)
    add_test(NAME look_file COMMAND sh ${CMAKE_SOURCE_DIR}/tests/look_file.sh $<TARGET_FILE:comtrader>
             ${CMAKE_SOURCE_DIR}/examples/1-comtrade/sel421_ag_fault.cfg)
endif()
# report: a fault on one page, on a file, in a project, and with no ratios
if(NOT WIN32)
    add_test(NAME report COMMAND sh ${CMAKE_SOURCE_DIR}/tests/report.sh $<TARGET_FILE:comtrader>
             ${CMAKE_SOURCE_DIR}/examples/1-comtrade/sel421_ag_fault.cfg
             ${CMAKE_SOURCE_DIR}/examples/3-pl4/psrc074.pl4)
endif()
