#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>

#include <memory>
#include <stdexcept>
#include <string>

namespace net {

using namespace std;

inline runtime_error failure(const string &operation) {
    return runtime_error(operation + " failed (" + to_string(WSAGetLastError()) + ")");
}

// Winsock требует инициализации перед первым сокетом и освобождения при выходе.
class Runtime {
  public:
    Runtime() {
        WSADATA data{};
        const int error = WSAStartup(MAKEWORD(2, 2), &data);
        if (error != 0) {
            throw runtime_error("WSAStartup failed (" + to_string(error) + ")");
        }
    }

    ~Runtime() {
        WSACleanup();
    }

    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;
};

// Неблокирующий режим позволяет одному циклу обслуживать все соединения.
inline void nonblocking(SOCKET handle) {
    unsigned long enabled = 1;
    if (ioctlsocket(handle, FIONBIO, &enabled) != 0)
        throw failure("ioctlsocket");
}

// Здесь вызываются системные socket/connect/bind/listen; сетевой библиотеки-обёртки нет.
// Успешно открытый дескриптор закрывает вызывающая сторона.
inline SOCKET open_tcp(const char *host, const char *port, bool listener) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_NUMERICSERV | (listener ? AI_PASSIVE : 0);

    addrinfo *raw = nullptr;
    const int error = getaddrinfo(host, port, &hints, &raw);
    if (error != 0) {
        throw runtime_error("getaddrinfo failed (" + to_string(error) + ")");
    }
    // Одному имени могут соответствовать несколько адресов. При неудаче
    // закрываем сокет и пробуем следующий адрес из списка.
    const unique_ptr<addrinfo, decltype(&freeaddrinfo)> addresses(raw, freeaddrinfo);
    for (auto *address = addresses.get(); address; address = address->ai_next) {
        SOCKET socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (socket == INVALID_SOCKET)
            continue;
        const auto length = static_cast<int>(address->ai_addrlen);
        if (!listener) {
            if (connect(socket, address->ai_addr, length) == 0)
                return socket;
            closesocket(socket);
            continue;
        }

        // До вызова bind просим Winsock закрепить адрес и порт за этим сервером.
        const int enabled = 1;
        if (setsockopt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<const char *>(&enabled), sizeof(enabled)) != 0) {
            closesocket(socket);
            continue;
        }
        // Указываем системный ::bind, чтобы отличить его от std::bind.
        if (::bind(socket, address->ai_addr, length) == 0 && listen(socket, SOMAXCONN) == 0) {
            return socket;
        }
        closesocket(socket);
    }
    throw failure(listener ? "listen" : "connect");
}

}
