#pragma once

#include <cstdint>
#include <optional>
#include <string>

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
    virtual void send(const std::string& body) = 0;
    virtual std::optional<std::string> poll() = 0;
    virtual void close() = 0;
};

class MockTransport final : public Transport {
public:
    void open(const Endpoint& endpoint) override;
    void send(const std::string& body) override;
    std::optional<std::string> poll() override;
    void close() override;

private:
    bool connected_ = false;
    bool greeted_ = false;
    std::optional<std::string> reply_;
};

} // namespace client
