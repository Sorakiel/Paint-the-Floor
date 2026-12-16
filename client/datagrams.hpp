#pragma once
#include "../server/socket.hpp"
#include "../server/protocol.hpp"
#include <chrono>
#include <optional>

namespace client {

// TCP сообщает адрес порта и одноразовый токен текущего матча.
// Пока сервер не подтвердил привязку, все команды идут по TCP.
class Datagrams {
  public:
    Datagrams() = default;
    // Дескриптор закрывает владелец. Копия объекта с тем же SOCKET могла бы
    // закрыть канал, которым ещё пользуется оригинал.
    Datagrams(const Datagrams&) = delete;
    Datagrams& operator=(const Datagrams&) = delete;
    ~Datagrams() { reset(); }
    void reset();
    void bindSession(sockaddr_in peer, int port, const std::string& token, wire::Outbox& tcp);
    bool sendInput(const std::string& body, wire::Outbox& tcp);
    std::optional<std::string> poll(wire::Outbox& tcp);
    bool active() const { return active_; }
    // Чтение флага одновременно сбрасывает его. Одна потеря канала должна
    // вызвать один запрос снимка, даже если окно опрашивает сеть каждый кадр.
    bool needsSnapshot() { return std::exchange(resync_, false); }
    // Таймер продлевает принятая дельта. Пакеты с чужим токеном и дубликаты
    // не должны создавать впечатление, что карта обновляется.
    void acceptedTick() { deadline_ = Clock::now() + std::chrono::seconds(1); }
    bool failed() const { return failed_; }

  private:
    using Clock = std::chrono::steady_clock;
    SOCKET socket_ = INVALID_SOCKET;
    bool active_ = false, failed_ = false, resync_ = false;
    std::string prefix_, unconfirmed_;
    Clock::time_point nextRetry_{}, deadline_{}, ackDeadline_{};
    bool transmit(const std::string& body);
    void fallback(wire::Outbox& tcp);
};
} // namespace client
