#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <stdexcept>

namespace client {

// Адрес хранится отдельно от имени игрока. Разрешение имени хоста в IP
// происходит позже, когда выбран сетевой транспорт.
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
    // Защищённое подключение требует явной реализации. Если транспорт его не умеет,
    // останавливаем вход до отправки логина и пароля.
    virtual void openSecure(const Endpoint&) { throw std::runtime_error("TLS недоступен."); }
    virtual std::string status() const { return "Локальная игра"; }
    // Поддержка UDP необязательна. Заглушка обходится базовыми реализациями,
    // а сетевой клиент использует эти вызовы для управления каналом одного матча.
    virtual void offerUdp(int, const std::string&) {}
    virtual void endMatch() {}
    virtual bool needsSnapshot() { return false; }
    virtual void acceptedTick() {}
    // На этой границе передаётся тело сообщения без заголовка длины.
    // Пустой optional означает, что готового сообщения сейчас нет. Ошибки идут через исключения.
    virtual void send(const std::string& body) = 0;
    virtual std::optional<std::string> poll() = 0;
    virtual void close() = 0;
};

} // namespace client
