#include "mock_transport.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

namespace {
using namespace client;
using namespace std::chrono_literals;

void check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

using Examples = std::map<std::string, std::string>;
// Общие примеры связывают проверку клиента с текстовым протоколом проекта.
// Тест подставляет готовые ответы сервера и сверяет исходящие команды.
Examples loadExamples(const char* path) {
    std::ifstream input(path);
    check(input.is_open(), "Cannot open exchange.txt");
    Examples examples;
    for (std::string line; std::getline(input, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const auto sep = line.find(" = ");
        if (sep != std::string::npos)
            examples.emplace(line.substr(0, sep), line.substr(sep + 3));
    }
    return examples;
}

// Входящую очередь наполняет сам сценарий. Исходящие команды записываются отдельно,
// что позволяет заметить лишнюю отправку даже при правильном состоянии экрана.
class Replay : public Transport {
public:
    std::deque<std::string> incoming;
    std::vector<std::string> outgoing;
    void open(const Endpoint&) override {}
    void close() override { incoming.clear(); }
    void send(const std::string& body) override { outgoing.push_back(body); }
    std::optional<std::string> poll() override {
        if (incoming.empty())
            return std::nullopt;
        auto body = incoming.front();
        incoming.pop_front();
        return body;
    }
};

const std::string players = R"( 1 "A" 1 0 0 0 2 "B" 2 19 14 0)";
std::string snapshot(const std::string& type, int tick, const std::string& board) {
    return type + " 1 1 " + std::to_string(tick) + " 60000 20 15 100 " + board + players;
}

// Проходим сеанс по шагам и проверяем состояние после обработки сообщений.
// Для воспроизведения запоздалых пакетов достаточно изменить порядок в очереди.
void replayExamples(const Examples& ex) {
    Replay wire;
    Session s(wire);
    s.connect({"localhost", 54000}, "Tester");
    check(wire.outgoing.back() == ex.at("hello"), "HELLO fixture");
    wire.incoming.push_back(ex.at("welcome"));
    s.poll();
    check(s.phase == Phase::Lobby && wire.outgoing.back() == ex.at("list_rooms"), "WELCOME to lobby");
    wire.incoming.push_back("ROOM_LIST 2 1 1 waiting 2 2 playing");
    s.poll();
    check(s.rooms.size() == 2 && s.rooms[1].playing, "room list and status");
    s.joinRoom(2);
    wire.incoming.push_back(ex.at("full_room_error"));
    s.poll();
    check(s.phase == Phase::Lobby && !s.roomPending && s.error.find("ROOM_FULL") == 0,
          "room error is recoverable");
    s.createRoom();
    check(wire.outgoing.back() == ex.at("create_room"), "CREATE_ROOM fixture");
    wire.incoming.push_back(R"(ROOM_STATE 1 2 1 "A" 0 2 "B" 1)");
    s.poll();
    s.toggleReady();
    check(wire.outgoing.back() == ex.at("ready"), "READY fixture");
    const std::string neutral(cellCount, '0');
    wire.incoming.push_back(R"(ROOM_STATE 1 2 1 "A" 1 2 "B" 1)");
    wire.incoming.push_back(snapshot("MATCH_START", 0, neutral));
    s.poll();
    check(s.phase == Phase::Match && s.match.players[1].x == 19, "snapshot and positions");
    // Повторное нажатие того же направления не должно создавать новую команду.
    // Остановка меняет направление, поэтому ей нужен следующий номер.
    s.move("right");
    check(wire.outgoing.back() == ex.at("input"), "INPUT fixture");
    const auto count = wire.outgoing.size();
    s.move("right");
    s.move("stop");
    check(wire.outgoing.size() == count + 1 && wire.outgoing.back() == "INPUT 2 stop",
          "held direction and stop");

    wire.incoming.push_back(ex.at("empty_tick"));
    s.poll();
    check(s.match.tick == 1 && s.match.remainingMs == 59900 && s.match.cells[0] == 0, "empty delta");
    wire.incoming.push_back(ex.at("one_cell"));
    s.poll();
    check(s.match.cells[1] == 1 && s.match.players[0].score == 1, "one changed cell");
    wire.incoming.push_back(ex.at("two_cells"));
    s.poll();
    check(s.match.cells[1] == 1 && s.match.cells[2] == 1 && s.match.cells[298] == 2 &&
              s.match.players[1].x == 18,
          "two changes keep earlier cells");
    const auto before = wire.outgoing.size();
    wire.incoming.push_back(ex.at("empty_tick"));
    wire.incoming.push_back("MATCH_DELTA 2 9 10 59000 0" + players);
    s.poll();
    check(s.match.tick == 3 && wire.outgoing.size() == before, "stale and foreign deltas");
    wire.incoming.push_back(ex.at("repaint"));
    wire.incoming.push_back(ex.at("repaint"));
    s.poll();
    check(s.match.tick == 3 && wire.outgoing.size() == before + 1 && wire.outgoing.back() == "SYNC",
          "one resync for gap");
    wire.incoming.push_back(R"(ERROR BAD_STATE "Snapshot unavailable")");
    wire.incoming.push_back(ex.at("repaint"));
    s.poll();
    check(s.match.tick == 3 && wire.outgoing.size() == before + 2 && wire.outgoing.back() == "SYNC",
          "retry sync after command error");
    auto earlier = neutral;
    earlier[3] = '2';
    wire.incoming.push_back(snapshot("MATCH_SNAPSHOT", 19, earlier));
    wire.incoming.push_back(ex.at("repaint"));
    s.poll();
    check(s.match.cells[3] == 1 && s.match.players[0].score == 6 && s.match.players[1].score == 4,
          "repaint after snapshot");
    wire.incoming.push_back(ex.at("draw"));
    wire.incoming.push_back("ROOM_LEFT 1");
    s.poll();
    check(s.phase == Phase::Result && s.match.winner == 0 && s.match.ranked,
          "draw remains visible after ROOM_LEFT");
    s.returnToLobby();
    wire.incoming.push_back(ex.at("lobby_input_error"));
    s.poll();
    check(s.phase == Phase::Lobby && s.error.find("BAD_STATE") == 0, "command error keeps session");
    s.requestScores();
    wire.incoming.push_back(R"(TOP_SCORES_RESULT 1 "Имя с пробелом" 12 1 "2026-01-01T10:00:00Z")");
    s.poll();
    check(s.scores.size() == 1 && s.scores[0].name == "Имя с пробелом" && !s.scoresPending,
          "top-scores with quoted name");
    wire.incoming.push_back("ROOM_LIST 1 2 3 broken");
    s.poll();
    check(s.phase == Phase::Offline && !s.error.empty(), "bad message leaves an actionable error");
}

// Replay не реализует защищённое подключение. Первый сценарий проверяет,
// что при такой ошибке пароль не попадёт в обычную очередь команд.
void bonusScenarios(const Examples& ex) {
    Replay wire;
    Session s(wire);
    const Endpoint endpoint{"localhost", 54000};
    s.authenticate(endpoint, "Guest", "demo-password", false);
    check(s.phase == Phase::Offline && wire.outgoing.empty(), "never send passwords on plain TCP");
    s.connect(endpoint, "Guest");
    wire.incoming.push_back("WELCOME 1 3");
    s.poll();
    s.post(R"(Hello "A")");
    check(wire.outgoing.back() == R"(CHAT 0 "Hello \"A\"")" && s.lobbyChat.empty(),
          "chat waits for server echo");
    wire.incoming.push_back(R"(CHAT 0 "A" "Hello")");
    wire.incoming.push_back(R"(CHAT 1 "B" "Private")");
    s.poll();
    check(s.lobbyChat.size() == 1 && s.lobbyChat[0] == "A: Hello", "chat scope");
    s.requestAwards();
    check(wire.outgoing.back() == "ACHIEVEMENTS", "request server awards");
    wire.incoming.push_back(R"(ACHIEVEMENTS_RESULT 1 "First win")");
    wire.incoming.push_back(R"(ACHIEVEMENT "20 cells")");
    wire.incoming.push_back(R"(ACHIEVEMENT "20 cells")");
    s.poll();
    check(!s.awardsPending && s.awards.size() == 2 && s.newAward == "20 cells", "server award once");
    // Сначала имитируем отказ сервера, затем успешный просмотр. Так проверяем,
    // что ошибка снимает блокировку запроса и зритель может попробовать снова.
    s.watch(1);
    wire.incoming.push_back(R"(ERROR UNKNOWN_TYPE "Unknown command")");
    s.poll();
    check(s.phase == Phase::Lobby && !s.roomPending && !s.error.empty(), "v1 server rejects watching");
    s.watch(1);
    check(wire.outgoing.back() == "WATCH 1", "watch active room");
    const auto board = std::string(cellCount, '0');
    wire.incoming.push_back(snapshot("MATCH_SNAPSHOT", 1, board));
    wire.incoming.push_back(ex.at("one_cell"));
    s.poll();
    check(s.phase == Phase::Match && s.spectator && s.match.cells[1] == 1, "spectator snapshot and delta");
    auto count = wire.outgoing.size();
    s.move("right");
    s.toggleReady();
    check(wire.outgoing.size() == count, "spectator cannot control players");
    s.leaveRoom();
    check(wire.outgoing.back() == "LEAVE_ROOM", "stop watching");
    wire.incoming.push_back("ROOM_LEFT 1");
    s.poll();
    check(!s.spectator && s.phase == Phase::Lobby, "spectator returns to lobby");
    s.joinRoom(2);
    wire.incoming.push_back(R"(ROOM_STATE 2 1 3 "Guest" 0)");
    s.poll();
    s.post("private");
    check(wire.outgoing.back() == R"(CHAT 2 "private")", "address chat to current room");
    wire.incoming.push_back(R"(CHAT 2 "Guest" "private")");
    wire.incoming.push_back(R"(CHAT 1 "A" "other room")");
    s.poll();
    check(s.roomChat.size() == 1 && s.roomChat[0] == "Guest: private", "private room history");
    s.disconnect();
    check(s.roomChat.empty() && s.lobbyChat.empty() && s.awards.empty(), "clear on logout");
}

// Здесь ответы формирует уже MockTransport. Подменяем только источник времени,
// чтобы проверить движение, завершение раунда и рейтинг без ожидания по таймеру.
void localRounds() {
    MockTransport::Clock::time_point now{};
    MockTransport mock([&] { return now; });
    Session s(mock);
    s.connect({"127.0.0.1", 54000}, R"(A "B"\C)");
    s.poll();
    check(s.rooms.size() == 2, "mock discovery");
    s.joinRoom(s.rooms[1].id);
    s.poll();
    check(s.phase == Phase::Lobby && !s.error.empty(), "cannot join active mock room as player");
    s.createRoom();
    s.poll();
    check(s.phase == Phase::Room && s.members.size() == 1 && s.members[0].name == R"(A "B"\C)",
          "create and quoted nickname");
    s.toggleReady();
    s.poll();
    check(s.members[0].ready, "ready before bot");
    s.toggleReady();
    s.poll();
    now += 2s;
    s.poll();
    check(s.members.size() == 2 && !s.members[0].ready && s.phase == Phase::Room, "unready prevents start");
    s.toggleReady();
    s.poll();
    check(s.phase == Phase::Match && s.match.players[0].id == s.playerId && s.match.remainingMs == 60000,
          "host starts");
    s.move("right");
    // Сдвиг времени на 300 мс моделирует три шага по 100 мс между двумя опросами.
    // Направление при этом было задано единственной командой.
    now += 300ms;
    s.poll();
    check(s.match.players[0].x == 3 && s.match.players[0].score == 3, "held input paints across ticks");
    s.move("stop");
    now += 100ms;
    s.poll();
    check(s.match.players[0].x == 3 && s.match.remainingMs == 59600, "stop and running timer");
    now += 60s;
    for (int i = 0; i < 12 && s.phase == Phase::Match; ++i)
        s.poll();
    check(s.phase == Phase::Result && s.match.reason == "timeout" && s.match.ranked &&
              s.match.winner != s.playerId,
          "round ends on mock clock without input");
    s.requestScores();
    s.poll();
    check(s.scores.size() == 2 && s.scores[0].points >= s.scores[1].points && s.scores[1].points == 3,
          "ranked finish");
    const auto rankedId = s.scores[0].matchId;
    s.returnToLobby();
    s.poll();
    s.joinRoom(s.rooms[0].id);
    s.poll();
    s.leaveRoom();
    s.poll();
    check(s.phase == Phase::Lobby, "leave before readiness");
    s.joinRoom(s.rooms[0].id);
    s.poll();
    s.toggleReady();
    s.poll();
    check(s.phase == Phase::Match && s.match.players[1].id == s.playerId, "guest is color two");
    s.move("up");
    now += 100ms;
    s.poll();
    check(s.match.players[1].y == 13 && s.match.cells[13 * boardWidth + 19] == 2,
          "second player paints its color");
    s.leaveRoom();
    s.poll();
    check(s.phase == Phase::Result && s.match.reason == "leave" && !s.match.ranked, "leave during round");
    s.disconnect();
    s.connect({"localhost", 54000}, "Снова");
    s.poll();
    s.requestScores();
    s.poll();
    check(s.scores.size() == 2 && s.scores[0].matchId == rankedId, "interrupted round leaves top unchanged");
    const int interruptedRoom = s.rooms[0].id;
    s.joinRoom(interruptedRoom);
    s.poll();
    s.toggleReady();
    s.poll();
    s.disconnect();
    s.connect({"localhost", 54000}, "Снова");
    s.poll();
    check(s.rooms.size() == 2 && s.rooms[0].id != interruptedRoom, "disconnect closes active mock room");
    s.joinRoom(s.rooms[0].id);
    s.poll();
    s.toggleReady();
    s.poll();
    s.move("left");
    now += 2s;
    s.poll();
    s.move("stop");
    now += 58s;
    for (int i = 0; i < 12 && s.phase == Phase::Match; ++i)
        s.poll();
    check(s.phase == Phase::Result && s.match.winner == s.playerId && s.match.players[1].score == 19,
          "guest can win a ranked match");
    s.returnToLobby();
    s.poll();
    for (int round = 0; round < 6; ++round) {
        s.createRoom();
        s.poll();
        s.toggleReady();
        s.poll();
        now += 2s;
        s.poll();
        now += 60s;
        for (int i = 0; i < 12 && s.phase == Phase::Match; ++i)
            s.poll();
        s.returnToLobby();
        s.poll();
    }
    s.requestScores();
    s.poll();
    check(s.scores.size() == 10 && s.scores.front().points >= s.scores.back().points, "top ten limit");
}

} // namespace

// Точка входа запускает группы проверок. Исключение из check превращается
// в сообщение об ошибке и ненулевой код завершения для CTest.
int main(int argc, char** argv) {
    try {
        check(argc == 2, "Pass exchange.txt as the first argument");
        const auto examples = loadExamples(argv[1]);
        replayExamples(examples);
        bonusScenarios(examples);
        localRounds();
        std::cout << "Client scenarios passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
