# Another project, built on the installed libraries (tests/library_package.sh):
#     cmake -S tests/recorder -B b -DCMAKE_PREFIX_PATH=DIR
cmake_minimum_required(VERSION 3.17)
project(Recorder LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Comtrader 0.2 REQUIRED)

# a recorder: COMTRADE alone
add_executable(recorder recorder.cpp)
target_link_libraries(recorder PRIVATE Comtrader::comtrade)

# what it wrote, opened and analyzed
add_executable(analysis analysis.cpp)
target_link_libraries(analysis PRIVATE Comtrader::comtrader)
