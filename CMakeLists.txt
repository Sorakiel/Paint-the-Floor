cmake_minimum_required(VERSION 3.20)
project(PaintTheFloor LANGUAGES C CXX)

find_package(Threads REQUIRED)
option(BUILD_TESTING "Собирать вспомогательные проверки (нужен Python)" OFF)
include(CTest)

# Через INTERFACE передаём общие сетевые настройки всем целям,
# которые подключают paint_socket. Отдельный файл библиотеки не создаётся.
add_library(paint_socket INTERFACE)
target_compile_features(paint_socket INTERFACE cxx_std_17)
if(MSVC)
    target_compile_options(paint_socket INTERFACE /utf-8)
endif()
if(WIN32)
    target_compile_definitions(paint_socket INTERFACE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(paint_socket INTERFACE ws2_32)
endif()

include(tls.cmake)
# Сетевой код графического клиента пока использует Winsock.
include(CMakeDependentOption)
cmake_dependent_option(PAINT_BUILD_CLIENT "Build the SFML graphical client" ON "WIN32" OFF)
if(PAINT_BUILD_CLIENT)
    add_subdirectory(client)
endif()

if(WIN32)
    # v143 в пути обозначает каталог готовой DLL в архиве, а не выбор компилятора проекта.
    FetchContent_Declare(libsodium
        URL https://download.libsodium.org/libsodium/releases/libsodium-1.0.22-msvc.zip
        URL_HASH SHA256=3e03a726fac4bc09cb61d8f29d658ef7a5eca0811de59082130414f7ca2e4279)
    FetchContent_MakeAvailable(libsodium)

    # Для каждой конфигурации берём .lib и DLL из одного каталога.
    # После сборки копируем DLL рядом с программой, чтобы Windows нашла её при запуске.
    function(link_sodium target)
        set(sodium_dir "${libsodium_SOURCE_DIR}/x64/$<IF:$<CONFIG:Debug>,Debug,Release>/v143/dynamic")
        target_include_directories(${target} PRIVATE "${libsodium_SOURCE_DIR}/include")
        target_link_libraries(${target} PRIVATE "${sodium_dir}/libsodium.lib")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${sodium_dir}/libsodium.dll" "$<TARGET_FILE_DIR:${target}>"
            VERBATIM)
    endfunction()
else()
    find_path(SODIUM_INCLUDE_DIR sodium.h HINTS /opt/homebrew/include REQUIRED)
    find_library(SODIUM_LIBRARY sodium HINTS /opt/homebrew/lib REQUIRED)
    function(link_sodium target)
        target_include_directories(${target} PRIVATE "${SODIUM_INCLUDE_DIR}")
        target_link_libraries(${target} PRIVATE "${SODIUM_LIBRARY}")
    endfunction()
endif()

add_executable(paint_server server/main.cpp)
link_sodium(paint_server)
target_link_libraries(paint_server PRIVATE paint_socket MbedTLS::mbedtls)

add_executable(paint_console server/console.cpp)
target_link_libraries(paint_console PRIVATE paint_socket Threads::Threads)

if(BUILD_TESTING)
    add_executable(paint_tests tests/unit.cpp)
    target_include_directories(paint_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(paint_tests PRIVATE paint_socket)
    # Для проверки обмена с сервером достаточно логики клиентского сеанса.
    # Окно SFML и сетевое соединение в этом тесте не нужны.
    add_executable(paint_protocol_integration tests/protocol_integration.cpp client/session.cpp client/connection.cpp)
    target_include_directories(paint_protocol_integration PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(paint_protocol_integration PRIVATE paint_socket)
    add_executable(paint_bonus_tests tests/bonuses.cpp)
    target_include_directories(paint_bonus_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(paint_bonus_tests PRIVATE paint_socket)
    link_sodium(paint_bonus_tests)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME bonuses COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_core.py $<TARGET_FILE:paint_bonus_tests>)
    add_test(NAME core COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_core.py $<TARGET_FILE:paint_tests>)
    add_test(NAME protocol_integration COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_core.py $<TARGET_FILE:paint_protocol_integration>)
    add_test(NAME tcp_integration COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration.py $<TARGET_FILE:paint_server> $<TARGET_FILE:paint_console>)
    set_tests_properties(core protocol_integration tcp_integration bonuses PROPERTIES TIMEOUT 45)
endif()
