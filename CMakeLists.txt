cmake_minimum_required(VERSION 3.20)
project(PaintTheFloor LANGUAGES CXX)


find_package(Threads REQUIRED)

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

