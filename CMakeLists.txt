cmake_minimum_required(VERSION 3.17)
project(Comtrader)

set(CMAKE_CXX_STANDARD 14)

add_executable(Comtrader Comtrader/main.cpp Comtrader/comtrade.cpp Comtrader/comtrade.hpp Comtrader/cfg_analog.cpp Comtrader/cfg_analog.hpp Comtrader/cfg_digital.cpp Comtrader/cfg_digital.hpp Comtrader/plot.cpp Comtrader/plot.hpp Comtrader/plot_analog.cpp Comtrader/plot_analog.hpp Comtrader/plot_axeAnalog.cpp Comtrader/plot_axeAnalog.hpp Comtrader/plot_axe.cpp Comtrader/plot_axe.hpp Comtrader/plot_position.cpp Comtrader/plot_position.hpp Comtrader/plot_limits.cpp Comtrader/plot_limits.hpp Comtrader/plot_data.cpp Comtrader/plot_data.hpp Comtrader/plot_axeDigital.cpp Comtrader/plot_axeDigital.hpp Comtrader/plot_dataAnalog.cpp Comtrader/plot_dataAnalog.hpp Comtrader/plot_signal.cpp Comtrader/plot_signal.hpp Comtrader/plot_color.cpp Comtrader/plot_color.hpp Comtrader/plot_dataDigital.cpp Comtrader/plot_dataDigital.hpp Comtrader/plot_dataAnalogCurve.cpp Comtrader/plot_dataAnalogCurve.hpp Comtrader/globals.hpp Comtrader/plot_ticks.cpp Comtrader/plot_ticks.hpp Comtrader/plot_point.cpp Comtrader/plot_point.hpp Comtrader/plot_xticks.cpp Comtrader/plot_xticks.hpp Comtrader/plot_text.cpp Comtrader/plot_text.hpp Comtrader/plot_yticks.cpp Comtrader/plot_yticks.hpp Comtrader/plot_digital.cpp Comtrader/plot_digital.hpp)

add_library(cairo STATIC IMPORTED)
set_property(TARGET cairo PROPERTY IMPORTED_LOCATION /usr/lib64/libcairo.so)
include_directories(/usr/include/cairo /usr/include/freetype2)


add_library(cairomm STATIC IMPORTED)
set_property(TARGET cairomm PROPERTY IMPORTED_LOCATION /usr/lib64/libcairomm-1.0.so)
include_directories(/usr/include/cairomm-1.0
        /usr/include/cairomm-1.0/cairomm
        /usr/lib64/cairomm-1.0/include
        /usr/include/sigc++-2.0
        /usr/lib64/sigc++-2.0/include/)

target_link_libraries(Comtrader cairo cairomm)
