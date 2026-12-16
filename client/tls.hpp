#pragma once
#include "../server/socket.hpp"
#include <mbedtls/ssl.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>

namespace client {
// Обёртка владеет криптографическими контекстами, а сам сокет принадлежит Link.
// Копирование запрещено, чтобы два объекта не освободили одни ресурсы.
class Tls {
  public:
    Tls();
    ~Tls();
    Tls(const Tls&) = delete;
    Tls& operator=(const Tls&) = delete;
    // setup связывает библиотеку с сокетом и именем сервера. handshake вызывается
    // повторно по мере готовности сети, пока защищённое соединение не установлено.
    void setup(SOCKET& socket, const std::string& host);
    bool handshake();
    int write(const char* data, int size);
    int read(char* data, int size);

  private:
    mbedtls_entropy_context entropy_;
    mbedtls_ctr_drbg_context random_;
    mbedtls_x509_crt trust_;
    mbedtls_ssl_config config_;
    mbedtls_ssl_context ssl_;
};
} // namespace client
