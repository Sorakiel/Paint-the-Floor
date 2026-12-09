find_package(SFML 2.6 CONFIG REQUIRED COMPONENTS graphics window system)

add_library(paint_client_session STATIC connection.cpp session.cpp mock_transport.cpp)
target_include_directories(paint_client_session PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(paint_client_session PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(paint_client_session PUBLIC /utf-8)
endif()

add_executable(paint_client main.cpp screens.cpp)
target_link_libraries(paint_client PRIVATE paint_client_session sfml-graphics sfml-window sfml-system)
set_target_properties(paint_client PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

if(WIN32 AND NOT SFML_STATIC_LIBRARIES)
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
