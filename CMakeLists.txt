cmake_minimum_required(VERSION 3.21)
project(PlateScan VERSION 1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
if(MSVC)
    add_compile_options(/utf-8 /W4)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network Sql)
add_library(scan_core STATIC
    signalmodel.h signalmodel.cpp
    device.h device.cpp
    scanworker.h scanworker.cpp
    session.h session.cpp)
target_link_libraries(scan_core PUBLIC Qt6::Network Qt6::Sql)
target_include_directories(scan_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

add_library(scan_ui STATIC window.h window.cpp plots.h plots.cpp report.h report.cpp)
target_link_libraries(scan_ui PUBLIC scan_core Qt6::Widgets)
qt_add_executable(PlateScan WIN32 main.cpp)
target_link_libraries(PlateScan PRIVATE scan_ui)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(scan_tests tests.cpp)
    target_link_libraries(scan_tests PRIVATE scan_ui Qt6::Test)
    add_dependencies(scan_tests PlateScan)
    add_test(NAME scan_tests COMMAND scan_tests)
    set_tests_properties(scan_tests PROPERTIES TIMEOUT 120)
    if(NOT WIN32)
        set_tests_properties(scan_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
endif()
