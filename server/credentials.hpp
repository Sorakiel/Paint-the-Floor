#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <mbedtls/x509_crt.h>
#include <mbedtls/ctr_drbg.h>
#include <sodium.h>

namespace credentials {
using namespace std;

// Режим x запрещает перезапись, даже если одновременно стартовали два сервера.
inline void create(const char *path, const unsigned char *data, size_t size) {
    FILE *file = fopen(path, "wbx");
    if (!file) throw runtime_error(string("Cannot create ") + path);
    size_t written = fwrite(data, 1, size, file);
    if (fclose(file) != 0 || written != size)
        throw runtime_error(string("Cannot save ") + path);
}

inline const char *databaseKey(const string &scores) {
    if (const char *path = getenv("PAINT_DB_KEY_FILE")) return path;
    const char *path = "database.key";
    if (filesystem::exists(path)) return path;
    // Если сохранилась хотя бы одна база или её резервная копия, нужен
    // прежний ключ. С новым ключом прочитать эти данные не получится.
    for (const auto &file : {scores, scores + ".accounts.db"})
        if (filesystem::exists(file) || filesystem::exists(file + ".bak") ||
            filesystem::exists(file + ".tmp"))
            throw runtime_error("Existing database: restore the original database.key");

    if (sodium_init() < 0) throw runtime_error("Cannot initialize libsodium");
    unsigned char key[crypto_secretbox_KEYBYTES];
    crypto_secretbox_keygen(key);
    create(path, key, sizeof(key));
    sodium_memzero(key, sizeof(key));
    return path;
}

// Для локальной игры клиент доверяет только сохранённому сертификату сервера.
inline void localCertificate(mbedtls_pk_context &key, mbedtls_ctr_drbg_context &random) {
    auto rng = mbedtls_ctr_drbg_random;
    if (mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) ||
        mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), rng, &random))
        throw runtime_error("Cannot generate TLS key");

    unsigned char dns[] = "localhost", ip[] = {127, 0, 0, 1};
    mbedtls_x509_san_list host{}, address{};
    host.node.type = MBEDTLS_X509_SAN_DNS_NAME;
    host.node.san.unstructured_name = {0, sizeof(dns) - 1, dns};
    host.next = &address;
    address.node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
    address.node.san.unstructured_name = {0, sizeof(ip), ip};

    time_t start = time(nullptr) - 86400;
    time_t end = start + 5LL * 365 * 86400;
    char from[16], until[16];
    strftime(from, sizeof(from), "%Y%m%d%H%M%S", gmtime(&start));
    strftime(until, sizeof(until), "%Y%m%d%H%M%S", gmtime(&end));
    unsigned char serial[16], pem[2048], secret[512];
    randombytes_buf(serial, sizeof(serial));
    serial[0] = (serial[0] & 0x7f) | 1;
    mbedtls_x509write_cert crt;
    mbedtls_x509write_crt_init(&crt);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &key);
    mbedtls_x509write_crt_set_issuer_key(&crt, &key);
    bool failed = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof(serial)) ||
                  mbedtls_x509write_crt_set_subject_name(&crt, "CN=localhost") ||
                  mbedtls_x509write_crt_set_issuer_name(&crt, "CN=localhost") ||
                  mbedtls_x509write_crt_set_validity(&crt, from, until) ||
                  mbedtls_x509write_crt_set_subject_alternative_name(&crt, &host) ||
                  mbedtls_x509write_crt_pem(&crt, pem, sizeof(pem), rng, &random) ||
                  mbedtls_pk_write_key_pem(&key, secret, sizeof(secret));
    mbedtls_x509write_crt_free(&crt);
    if (failed) throw runtime_error("Cannot generate localhost certificate");
    // Закрытый ключ остаётся на сервере. Для проверки сертификата клиенту
    // достаточно файла paint-ca.pem.
    create("paint-tls.key", secret, strlen(reinterpret_cast<char *>(secret)));
    sodium_memzero(secret, sizeof(secret));
    create("paint-ca.pem", pem, strlen(reinterpret_cast<char *>(pem)));
}
}
