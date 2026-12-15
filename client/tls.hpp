#pragma once
#include "../server/socket.hpp"
#include <mbedtls/ssl.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>

namespace client {
class Tls {
  public:
    Tls();
    ~Tls();
    Tls(const Tls&) = delete;
    Tls& operator=(const Tls&) = delete;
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
