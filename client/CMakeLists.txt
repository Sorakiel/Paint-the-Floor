add_subdirectory(cmake/installed-sfml)
if(NOT TARGET sfml-graphics)
    include(FetchContent)
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()

    set(SFML_BUILD_AUDIO OFF)
    set(SFML_BUILD_NETWORK OFF)
    if(SFML_STATIC_LIBRARIES)
        set(BUILD_SHARED_LIBS OFF)
    endif()
    if(MSVC_VERSION GREATER_EQUAL 1940)
        # SFML 2.6.2 only detects MSVC through 19.39. Use its modern CRT libraries.
        set(SFML_MSVC_VERSION 17)
    endif()

    message(STATUS "Using SFML 2.6.2 via FetchContent")
    FetchContent_Declare(sfml
        URL https://www.sfml-dev.org/files/SFML-2.6.2-sources.zip
        URL_HASH SHA256=19d6dbd9c901c74441d9888c13cb1399f614fe8993d59062a72cfbceb00fed04)
    FetchContent_MakeAvailable(sfml)
endif()

add_library(paint_client_session STATIC connection.cpp session.cpp mock_transport.cpp)
target_include_directories(paint_client_session PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(paint_client_session PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(paint_client_session PUBLIC /utf-8)
endif()

include(tls.cmake)
add_executable(paint_client main.cpp screens.cpp network.cpp tls.cpp datagrams.cpp)
target_link_libraries(paint_client PRIVATE paint_client_session paint_socket MbedTLS::mbedtls sfml-graphics sfml-window sfml-system)
set_target_properties(paint_client PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

get_target_property(sfml_window_type sfml-window TYPE)
if(WIN32 AND sfml_window_type STREQUAL "SHARED_LIBRARY")
    add_custom_command(TARGET paint_client POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:sfml-graphics> $<TARGET_FILE:sfml-window> $<TARGET_FILE:sfml-system>
            $<TARGET_FILE_DIR:paint_client>
        VERBATIM)
endif()

if(BUILD_TESTING)
    add_executable(paint_client_scenarios ../tests/client_scenarios.cpp)
    target_link_libraries(paint_client_scenarios PRIVATE paint_client_session)
    add_test(NAME client_scenarios COMMAND paint_client_scenarios
        "${PROJECT_SOURCE_DIR}/tests/fixtures/exchange.txt")
endif()
