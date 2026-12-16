include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
# Сервер и графический клиент используют одну сборку Mbed TLS.
# Отключаем примеры и тесты самой библиотеки.
set(ENABLE_PROGRAMS OFF CACHE BOOL "Build Mbed TLS programs")
set(ENABLE_TESTING OFF CACHE BOOL "Build Mbed TLS tests")
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "Treat Mbed TLS warnings as errors")
FetchContent_Declare(mbedtls
    URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2
    URL_HASH SHA256=bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b)
FetchContent_MakeAvailable(mbedtls)
