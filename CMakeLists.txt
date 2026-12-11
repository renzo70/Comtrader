cmake_minimum_required(VERSION 3.17)
project(Comtrader VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Optional plotting backend (Cairo). The analyzer builds and runs without it.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(CAIROMM QUIET cairomm-1.0)
    if(NOT CAIROMM_FOUND)
        pkg_check_modules(CAIROMM QUIET cairomm-1.16)
    endif()
endif()

add_executable(comtrader
        Comtrader/main.cpp
        Comtrader/app/Project.cpp
        Comtrader/app/CommandsCore.cpp
        Comtrader/app/CommandsRecord.cpp
        Comtrader/app/CommandsStore.cpp
        Comtrader/app/CommandsDerive.cpp
        Comtrader/app/CommandsMeasure.cpp
        Comtrader/app/CommandsLocate.cpp
        Comtrader/app/CommandsIntervals.cpp
    Comtrader/app/CommandsLook.cpp
        Comtrader/app/CommandsQuery.cpp
        Comtrader/app/CommandsAlign.cpp
        Comtrader/app/CommandsAnalysis.cpp
        Comtrader/app/CommandsTable.cpp
        Comtrader/app/CommandsPlot.cpp
        Comtrader/app/CommandsExport.cpp
        Comtrader/app/Findings.cpp
        Comtrader/store/Store.cpp
        Comtrader/measure/Measure.cpp
        # Reused core (parser), headless-safe (no Cairo dependency)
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

target_include_directories(comtrader PRIVATE Comtrader)

if(CAIROMM_FOUND)
    # FreeType + the cairo-ft bridge: load our own bundled fonts directly,
    # bypassing fontconfig so the PDF renders identically on every OS.
    pkg_check_modules(CAIRO_FT QUIET cairo-ft)
    pkg_check_modules(FREETYPE2 QUIET freetype2)

    # Compile the bundled .ttf files into the binary as byte arrays. The plot
    # code loads these via FreeType, so no system font is ever consulted.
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
    embed_font(kFontSans
        ${CMAKE_SOURCE_DIR}/Comtrader/app/fonts/DejaVuSans.ttf
        ${FONT_GEN_DIR}/font_sans.cpp)
    embed_font(kFontMono
        ${CMAKE_SOURCE_DIR}/Comtrader/app/fonts/JetBrainsMono-Regular.ttf
        ${FONT_GEN_DIR}/font_mono.cpp)
    target_sources(comtrader PRIVATE
        ${FONT_GEN_DIR}/font_sans.cpp
        ${FONT_GEN_DIR}/font_mono.cpp)

    target_compile_definitions(comtrader PRIVATE COMTRADER_HAS_PLOT)
    target_include_directories(comtrader PRIVATE
        ${CAIROMM_INCLUDE_DIRS} ${CAIRO_FT_INCLUDE_DIRS} ${FREETYPE2_INCLUDE_DIRS})
    target_link_directories(comtrader PRIVATE
        ${CAIROMM_LIBRARY_DIRS} ${CAIRO_FT_LIBRARY_DIRS} ${FREETYPE2_LIBRARY_DIRS})
    target_link_libraries(comtrader PRIVATE
        ${CAIROMM_LIBRARIES} ${CAIRO_FT_LIBRARIES} ${FREETYPE2_LIBRARIES})
else()
    message(WARNING "cairomm not found; plot/report support will be unavailable")
endif()
