#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <stdexcept>

namespace client {

struct Endpoint {
    std::string host;
    std::uint16_t port;
};

Endpoint parseEndpoint(const std::string& host, const std::string& port);
std::string makeHello(const std::string& nickname);
int readWelcome(const std::string& body);

// Интерфейс принимает тела сообщений UTF-8. Заголовок длины относится к TCP-транспорту.
class Transport {
  public:
    virtual ~Transport() = default;
    virtual void open(const Endpoint& endpoint) = 0;
    virtual void openSecure(const Endpoint&) { throw std::runtime_error("TLS недоступен."); }
    virtual std::string status() const { return "Локальная игра"; }
    virtual void offerUdp(int, const std::string&) {}
    virtual void endMatch() {}
    virtual bool needsSnapshot() { return false; }
    virtual void acceptedTick() {}
    virtual void send(const std::string& body) = 0;
    virtual std::optional<std::string> poll() = 0;
    virtual void close() = 0;
};

} // namespace client
