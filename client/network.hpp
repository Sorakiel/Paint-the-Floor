#pragma once
#include "connection.hpp"
#include <memory>

namespace client {
// Реализация Transport для игры по сети. Окно периодически вызывает poll(),
// который продвигает подключение и возвращает максимум одно готовое сообщение.
class Network final : public Transport {
  public:
    Network();
    ~Network() override;
    void open(const Endpoint&) override;
    void openSecure(const Endpoint&) override;
    void offerUdp(int port, const std::string& token) override;
    void endMatch() override;
    bool needsSnapshot() override;
    void acceptedTick() override;
    void send(const std::string&) override;
    std::optional<std::string> poll() override;
    void close() override;
    std::string status() const override;

  private:
    // Link объединяет ресурсы одного подключения. Его определение скрыто в .cpp,
    // поэтому пользователям Network не нужны заголовки Winsock и Mbed TLS.
    struct Link;
    std::unique_ptr<Link> link_;
    void start(const Endpoint&, bool secure);
};
} // namespace client
