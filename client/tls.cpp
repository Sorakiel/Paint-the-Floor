#include "tls.hpp"
#include <cstdlib>
#ifdef _WIN32
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#endif

namespace client {
namespace {
// Адаптируем коды Winsock к контракту Mbed TLS. Временная нехватка данных
// или места в буфере превращается в WANT_READ либо WANT_WRITE.
int socketResult(int result, int pending) {
    if (result >= 0)
        return result;
    const auto code = WSAGetLastError();
    return code == WSAEWOULDBLOCK || code == WSAEINTR ? pending : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

// Mbed TLS вызывает эти функции для передачи зашифрованных байтов.
// Через указатель контекста получаем тот же сокет, который подключил Network.
int transmit(void* socket, const unsigned char* data, size_t size) {
    return socketResult(
        ::send(*static_cast<SOCKET*>(socket), reinterpret_cast<const char*>(data), static_cast<int>(size), 0),
        MBEDTLS_ERR_SSL_WANT_WRITE);
}

int receive(void* socket, unsigned char* data, size_t size) {
    return socketResult(
        ::recv(*static_cast<SOCKET*>(socket), reinterpret_cast<char*>(data), static_cast<int>(size), 0),
        MBEDTLS_ERR_SSL_WANT_READ);
}

bool pending(int rc) {
    return rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE;
}

// Внешний цикл понимает 0 как просьбу повторить операцию позже. Отличаем это
// от закрытия TLS-соединения, при котором продолжать обмен уже нельзя.
int transferred(int rc) {
    if (pending(rc))
        return 0;
    if (rc <= 0)
        throw std::runtime_error("Защищённое соединение прервано.");
    return rc;
}
} // namespace

Tls::Tls() {
    mbedtls_entropy_init(&entropy_);
    mbedtls_ctr_drbg_init(&random_);
    mbedtls_x509_crt_init(&trust_);
    mbedtls_ssl_config_init(&config_);
    mbedtls_ssl_init(&ssl_);
}

Tls::~Tls() {
    mbedtls_ssl_free(&ssl_);
    mbedtls_ssl_config_free(&config_);
    mbedtls_x509_crt_free(&trust_);
    mbedtls_ctr_drbg_free(&random_);
    mbedtls_entropy_free(&entropy_);
}

// Явный путь имеет приоритет. Локальный сервер создаёт собственную пару
// в рабочей папке, а сертификат Mac поставляется рядом с клиентом.
void Tls::setup(SOCKET& socket, const std::string& host) {
    const char* file = std::getenv("PAINT_CA_FILE");
#ifdef _WIN32
    if ((!file || !*file) && host != "localhost" && host != "127.0.0.1") {
        std::wstring path(32768, L'\0');
        const DWORD size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!size || size >= path.size())
            throw std::runtime_error("Не удалось определить папку клиента.");
        path.resize(size);
        // Читаем через широкий путь, в том числе из папок с кириллицей.
        std::ifstream input(std::filesystem::path(path).parent_path() / L"paint-lan.pem", std::ios::binary);
        const std::string pem(std::istreambuf_iterator<char>{input}, {});
        if (pem.empty() || mbedtls_x509_crt_parse(&trust_,
                reinterpret_cast<const unsigned char*>(pem.c_str()), pem.size() + 1) != 0)
            throw std::runtime_error("Проверьте paint-lan.pem рядом с paint_client.exe.");
    } else
#endif
    if (mbedtls_x509_crt_parse_file(&trust_, file && *file ? file : "paint-ca.pem") != 0)
        throw std::runtime_error("Проверьте PAINT_CA_FILE или локальный файл paint-ca.pem.");
    if (mbedtls_ctr_drbg_seed(&random_, mbedtls_entropy_func, &entropy_, nullptr, 0) ||
        mbedtls_ssl_config_defaults(&config_, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT))
        throw std::runtime_error("Ошибка инициализации TLS.");
    mbedtls_ssl_conf_authmode(&config_, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&config_, &trust_, nullptr);
    mbedtls_ssl_conf_rng(&config_, mbedtls_ctr_drbg_random, &random_);
    // Для локальной игры имя или IP из формы должно присутствовать в сертификате.
    // Передаём исходный host, даже если DNS уже вернул числовой адрес.
    if (mbedtls_ssl_setup(&ssl_, &config_) || mbedtls_ssl_set_hostname(&ssl_, host.c_str()))
        throw std::runtime_error("Ошибка настройки TLS.");
    mbedtls_ssl_set_bio(&ssl_, &socket, transmit, receive, nullptr);
}

// Пока библиотеке требуется чтение или запись, управление возвращается окну.
// При ошибке проверки соединение прерывается до отправки учётных данных.
bool Tls::handshake() {
    int rc = mbedtls_ssl_handshake(&ssl_);
    if (pending(rc))
        return false;
    if (rc || mbedtls_ssl_get_verify_result(&ssl_) != 0)
        throw std::runtime_error("Ошибка TLS. Проверьте адрес, порт и сертификат сервера.");
    return true;
}

int Tls::write(const char* data, int size) {
    return transferred(mbedtls_ssl_write(&ssl_, reinterpret_cast<const unsigned char*>(data), size));
}
int Tls::read(char* data, int size) {
    int rc;
    do {
        rc = mbedtls_ssl_read(&ssl_, reinterpret_cast<unsigned char*>(data), size);
    } while (rc == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET);
    return transferred(rc);
}
} // namespace client
