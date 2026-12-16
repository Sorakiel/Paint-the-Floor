#pragma once

#include "connection.hpp"
#include <array>
#include <chrono>
#include <string>
#include <vector>

namespace client {

constexpr int boardWidth = 20, boardHeight = 15, cellCount = boardWidth * boardHeight;
// Фаза описывает положение клиента на сервере. Открытие чата или рейтинга
// меняет экран, но само по себе не выводит игрока из комнаты или лобби.
enum class Phase { Offline, Connecting, Lobby, Room, Match, Result };

struct RoomInfo {
    int id, count;
    bool playing;
};
struct Member {
    int id;
    std::string name;
    bool ready;
};
struct Player {
    int id = 0;
    std::string name;
    int x = 0, y = 0, score = 0;
};
// Локальная копия последнего принятого состояния. Индекс клетки равен y * ширина + x.
// Ноль означает свободную клетку, 1 и 2 соответствуют игрокам с индексами 0 и 1.
struct Match {
    int roomId = 0;
    std::string id;
    int tick = 0, remainingMs = 0;
    std::array<int, cellCount> cells{};
    std::array<Player, 2> players{};
    std::string reason;
    int winner = 0;
    bool ranked = false;
};
struct Score {
    std::string name;
    int points;
    std::string matchId, achievedAt;
};

// Session переводит действия пользователя в команды и обновляет модель по ответам.
// Ссылка на транспорт заимствована. Владелец должен жить дольше сеанса.
class Session {
  public:
    explicit Session(Transport& transport) : transport_(transport) {}

    Phase phase = Phase::Offline;
    int playerId = 0, roomId = 0;
    // Pending отмечает отправленный запрос до ответа сервера. resultOffline позволяет
    // оставить итог на экране, даже если соединение уже закрылось.
    bool roomPending = false, scoresPending = false, resultOffline = false;
    std::string error;
    std::vector<RoomInfo> rooms;
    std::vector<Member> members;
    Match match;
    std::vector<Score> scores;
    std::vector<std::string> lobbyChat, roomChat, awards;
    std::string nickname, newAward;
    bool spectator = false, authenticated = false, awardsPending = false;
    bool syncing() const { return syncing_; }

    void authenticate(const Endpoint&, const std::string& login, const std::string& password, bool signup);
    void watch(int id);
    void post(const std::string& message);
    void requestAwards();

    void connect(const Endpoint& endpoint, const std::string& nickname);
    void disconnect();
    std::string status() const { return transport_.status(); }
    void poll();
    void refreshRooms();
    void createRoom();
    void joinRoom(int id);
    void toggleReady();
    void leaveRoom();
    void returnToLobby();
    void requestScores();
    void move(const std::string& direction);

  private:
    Transport& transport_;
    // Подтверждения входа, наблюдения и синхронизации приходят асинхронно.
    // До ответа помним, какой переход запрашивали и снимок какой комнаты ожидаем.
    bool syncing_ = false, loginPending_ = false;
    int watchPending_ = 0;
    std::chrono::steady_clock::time_point syncDeadline_{};
    // sequence_ нумерует изменения направления игрока. Серверный tick из Match
    // считает шаги симуляции независимо от количества команд.
    int sequence_ = 0;
    std::string direction_ = "stop";

    void resync();
    void receive(const std::string& body);
    void roomCommand(const std::string& body);
    void send(const std::string& body);
    void lobby();
};

} // namespace client
