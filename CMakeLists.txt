cmake_minimum_required(VERSION 3.20)
project(PaintTheFloor LANGUAGES CXX)

find_package(Threads REQUIRED)
option(BUILD_TESTING "Собирать вспомогательные проверки (нужен Python)" OFF)
include(CTest)

add_library(paint_socket INTERFACE)
target_compile_features(paint_socket INTERFACE cxx_std_17)
target_compile_definitions(paint_socket INTERFACE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(paint_socket INTERFACE ws2_32)

option(PAINT_BUILD_CLIENT "Build the SFML graphical client" OFF)
if(PAINT_BUILD_CLIENT)
    if(BUILD_TESTING)
        enable_testing()
    endif()
    add_subdirectory(client)
endif()

add_executable(paint_server server/main.cpp)
target_link_libraries(paint_server PRIVATE paint_socket)

add_executable(paint_console server/console.cpp)
target_link_libraries(paint_console PRIVATE paint_socket Threads::Threads)

if(BUILD_TESTING)
    add_executable(paint_tests tests/unit.cpp)
    target_include_directories(paint_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(paint_tests PRIVATE paint_socket)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME core COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_core.py $<TARGET_FILE:paint_tests>)
    set_tests_properties(core PROPERTIES TIMEOUT 45)
endif()
