#pragma once

#include "session.hpp"
#include <chrono>
#include <deque>
#include <functional>
#include <ostream>

namespace client {

// Локальный собеседник для графического клиента. Только заглушка рассчитывает тики.
// Заглушка принимает те же текстовые команды, что и сервер, и ставит ответы
// в очередь. Это позволяет проверять клиент без сокетов и второго игрока.
class MockTransport final : public Transport {
public:
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;
    // В игре используем монотонные часы. В тесте передаём функцию, возвращающую
    // управляемое время, и можем пройти целый раунд без реального ожидания.
    explicit MockTransport(Now now = Clock::now);

    void open(const Endpoint&) override;
    void send(const std::string& body) override;
    std::optional<std::string> poll() override;
    void close() override;

private:
    Now now_;
    std::deque<std::string> replies_;
    bool connected_ = false, guestReady_ = false, botPresent_ = false, hosting_ = false;
    std::string nickname_, direction_ = "stop";
    int room_ = 0, waitingRoom_ = 1, nextRoom_ = 3, nextMatch_ = 1, lastInput_ = -1;
    Clock::time_point botArrival_, start_;
    Match game_;
    std::vector<Score> scores_;

    void advance(Clock::time_point now);
    void enter(int room, bool host, Clock::time_point now);
    void publishRoom();
    void startMatch(Clock::time_point now);
    void writePlayers(std::ostream& out) const;
    void snapshot(const char* type);
    void step();
    void finish(bool timeout);
    void publishScores();
};

} // namespace client
