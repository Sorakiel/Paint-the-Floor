find_package(SFML 2.6 CONFIG REQUIRED COMPONENTS graphics window system)

add_executable(paint_client main.cpp connection.cpp session.cpp mock_transport.cpp screens.cpp)
target_compile_features(paint_client PRIVATE cxx_std_17)
target_link_libraries(paint_client PRIVATE sfml-graphics sfml-window sfml-system)
set_target_properties(paint_client PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
if(MSVC)
    target_compile_options(paint_client PRIVATE /utf-8)
endif()

if(WIN32 AND NOT SFML_STATIC_LIBRARIES)
    add_custom_command(TARGET paint_client POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:sfml-graphics> $<TARGET_FILE:sfml-window> $<TARGET_FILE:sfml-system>
            $<TARGET_FILE_DIR:paint_client>
        VERBATIM)
endif()
