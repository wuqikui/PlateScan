cmake_minimum_required(VERSION 3.21)
project(PlateScan VERSION 1.2 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
if(MSVC)
    add_compile_options(/utf-8 /W4)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

add_library(signal_core STATIC signalmodel.h signalmodel.cpp batch.h batch.cpp
    parallel.h parallel.cpp spatial.h spatial.cpp)
set_target_properties(signal_core PROPERTIES AUTOMOC OFF)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network Sql)
add_library(scan_core STATIC
    device.h device.cpp
    scanworker.h scanworker.cpp offline.cpp analysisstore.cpp
    session.h session.cpp)
target_link_libraries(scan_core PUBLIC signal_core Qt6::Network Qt6::Sql)
target_include_directories(scan_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

add_library(scan_ui STATIC window.h window.cpp plots.h plots.cpp report.h report.cpp
    analysisdialog.h analysisdialog.cpp)
target_link_libraries(scan_ui PUBLIC scan_core Qt6::Widgets)
qt_add_executable(PlateScan WIN32 main.cpp)
target_link_libraries(PlateScan PRIVATE scan_ui)

add_executable(scan_bench benchmarks.cpp)
set_target_properties(scan_bench PROPERTIES AUTOMOC OFF)
target_link_libraries(scan_bench PRIVATE signal_core)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(scan_tests tests.cpp)
    target_link_libraries(scan_tests PRIVATE scan_ui Qt6::Test)
    add_dependencies(scan_tests PlateScan scan_bench)
    add_test(NAME scan_tests COMMAND scan_tests)
    # 独立进程覆盖长帧 FFT 与线程池退出，避免只检查结果数值而漏掉退出异常。
    add_test(NAME batch_fft_exit COMMAND scan_bench D 4)
    set_tests_properties(scan_tests batch_fft_exit PROPERTIES TIMEOUT 240)
    if(NOT WIN32)
        set_tests_properties(scan_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
endif()
