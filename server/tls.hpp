#pragma once
#include "socket.hpp"
#include "credentials.hpp"
#include <cstdlib>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

namespace net {
// Общая конфигурация сервера живёт дольше всех защищённых подключений.
struct TlsConfig {
    mbedtls_ssl_config config;
    mbedtls_x509_crt cert;
    mbedtls_pk_context key;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context random;
    TlsConfig() {
        mbedtls_ssl_config_init(&config);
        mbedtls_x509_crt_init(&cert);
        mbedtls_pk_init(&key);
        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&random);
    }
    void setup(const char *cert_file, const char *key_file) {
        if (mbedtls_ctr_drbg_seed(&random, mbedtls_entropy_func, &entropy, nullptr, 0))
            throw std::runtime_error("TLS random generator failed");
        // При первом запуске создаём сертификат и ключ вместе. Если остался
        // только один файл из пары, загрузка завершится ошибкой.
        if (!cert_file && !key_file) {
            cert_file = "paint-ca.pem";
            key_file = "paint-tls.key";
            if (!std::filesystem::exists(cert_file) && !std::filesystem::exists(key_file))
                credentials::localCertificate(key, random);
        }
        // После генерации ключ уже находится в памяти. При повторном запуске
        // читаем его с диска и проверяем соответствие сертификату.
        if (!cert_file || !key_file || mbedtls_x509_crt_parse_file(&cert, cert_file) ||
            (mbedtls_pk_get_type(&key) == MBEDTLS_PK_NONE &&
             mbedtls_pk_parse_keyfile(&key, key_file, nullptr, mbedtls_ctr_drbg_random, &random)) ||
            mbedtls_pk_check_pair(&cert.pk, &key, mbedtls_ctr_drbg_random, &random) ||
            mbedtls_ssl_config_defaults(&config, MBEDTLS_SSL_IS_SERVER,
                                        MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) ||
            mbedtls_ssl_conf_own_cert(&config, &cert, &key))
            throw std::runtime_error("TLS configuration failed");
        mbedtls_ssl_conf_rng(&config, mbedtls_ctr_drbg_random, &random);
    }
    ~TlsConfig() {
        mbedtls_ssl_config_free(&config);
        mbedtls_x509_crt_free(&cert);
        mbedtls_pk_free(&key);
        mbedtls_ctr_drbg_free(&random);
        mbedtls_entropy_free(&entropy);
    }
};
class Tls {
    mbedtls_ssl_context ssl_;
    // Для неблокирующего сокета временная недоступность чтения или записи
    // означает, что Mbed TLS сможет продолжить операцию на следующем проходе.
    static int transmit(void *socket, const unsigned char *data, size_t size) {
        int n = ::send(*static_cast<SOCKET *>(socket), reinterpret_cast<const char *>(data),
                       int(size), 0);
        if (n >= 0) return n;
        int error = WSAGetLastError();
        return error == WSAEWOULDBLOCK || error == WSAEINTR ? MBEDTLS_ERR_SSL_WANT_WRITE
                                                            : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    static int receive(void *socket, unsigned char *data, size_t size) {
        int n =
            ::recv(*static_cast<SOCKET *>(socket), reinterpret_cast<char *>(data), int(size), 0);
        if (n >= 0) return n;
        int error = WSAGetLastError();
        return error == WSAEWOULDBLOCK || error == WSAEINTR ? MBEDTLS_ERR_SSL_WANT_READ
                                                            : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }

  public:
    bool ready = false;
    Tls() { mbedtls_ssl_init(&ssl_); }
    ~Tls() { mbedtls_ssl_free(&ssl_); }
    static bool pending(int n) {
        return n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE;
    }
    void setup(TlsConfig &config, SOCKET &socket) {
        if (mbedtls_ssl_setup(&ssl_, &config.config))
            throw std::runtime_error("TLS session failed");
        // Mbed TLS хранит адрес дескриптора и передаёт его в transmit и receive.
        // Поэтому сам дескриптор хранится в Peer на всё время соединения.
        mbedtls_ssl_set_bio(&ssl_, &socket, transmit, receive, nullptr);
    }
    void handshake() {
        int n = mbedtls_ssl_handshake(&ssl_);
        if (n == 0)
            ready = true;
        else if (!pending(n))
            throw std::runtime_error("TLS handshake failed");
    }
    bool buffered() const { return mbedtls_ssl_check_pending(&ssl_) != 0; }
    int read(char *data, int size) {
        return mbedtls_ssl_read(&ssl_, reinterpret_cast<unsigned char *>(data), size);
    }
    int write(const char *data, int size) {
        return mbedtls_ssl_write(&ssl_, reinterpret_cast<const unsigned char *>(data), size);
    }
};
} // namespace net
