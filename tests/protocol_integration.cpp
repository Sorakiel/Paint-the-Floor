#include "client/session.hpp"
#include "server/lobby.hpp"
#include <array>
#include <deque>
#include <iostream>
#include <stdexcept>

using namespace std;

void check(bool value, const char *message) {
    if (!value) throw runtime_error(message);
}

// Используются настоящие Session, Lobby и TCP-фрейминг; сокеты и окно здесь не нужны.
class TestTransport : public client::Transport {
    app::Lobby &server_;
    int id_;
    game::Clock::time_point &now_;
    bool connected_ = false;
    wire::Decoder to_server_, to_client_;
    deque<string> incoming_;

  public:
    TestTransport(app::Lobby &server, int id, game::Clock::time_point &now)
        : server_(server), id_(id), now_(now) {}
    void open(const client::Endpoint &) override {
        server_.connect(id_);
        connected_ = true;
    }
    void close() override {
        if (connected_) {
            connected_ = false;
            server_.disconnect(id_);
        }
        incoming_.clear();
    }
    void send(const string &body) override {
        check(connected_, "Sending through a closed connection");
        string frame = wire::frame(body), message;
        // Намеренно дробим кадры, чтобы команды не зависели от границ чтения TCP.
        for (size_t offset = 0; offset < frame.size(); offset += 3) {
            to_server_.append(frame.data() + offset, min<size_t>(3, frame.size() - offset));
            while (to_server_.next(message))
                server_.message(id_, message, now_);
        }
    }
    void deliver(const string &body) {
        if (!connected_) return;
        string frame = wire::frame(body), message;
        for (size_t offset = 0; offset < frame.size(); offset += 7) {
            to_client_.append(frame.data() + offset, min<size_t>(7, frame.size() - offset));
            while (to_client_.next(message))
                incoming_.push_back(message);
        }
    }
    optional<string> poll() override {
        if (incoming_.empty()) return {};
        string body = incoming_.front();
        incoming_.pop_front();
        return body;
    }
};

void run(const string &scores_file) {
    storage::Scores scores(scores_file);
    auto now = game::Clock::now();
    array<TestTransport *, 4> links{};
    app::Lobby server(
        scores,
        [&](int id, const string &body) {
            if (id >= 1 && id <= 4 && links[id - 1]) links[id - 1]->deliver(body);
        },
        1000);
    TestTransport first(server, 1, now), second(server, 2, now);
    TestTransport third(server, 3, now), fourth(server, 4, now);
    links = {&first, &second, &third, &fourth};
    client::Session a(first), b(second), c(third), d(fourth);
    array<client::Session *, 4> clients{&a, &b, &c, &d};
    auto poll = [&] {
        for (auto *session : clients)
            session->poll();
    };
    // Переводим часы сервера вручную. За один вызов могут пройти несколько
    // тиков, после которых все клиенты разбирают накопившиеся сообщения.
    auto advance = [&](int milliseconds) {
        now += chrono::milliseconds(milliseconds);
        server.tick(now);
        poll();
    };

    a.connect({"localhost", 54000}, "A \"B\"");
    b.connect({"localhost", 54000}, "C\\D");
    c.connect({"localhost", 54000}, "Third");
    d.connect({"localhost", 54000}, "Fourth");
    poll();
    for (auto *session : clients)
        check(session->phase == client::Phase::Lobby && session->error.empty(), "HELLO/WELCOME");

    a.createRoom();
    poll();
    b.joinRoom(a.roomId);
    poll();
    c.createRoom();
    poll();
    d.joinRoom(c.roomId);
    poll();
    check(a.roomId != c.roomId && a.members.size() == 2 && c.members.size() == 2, "Two rooms");
    a.toggleReady();
    b.toggleReady();
    c.toggleReady();
    d.toggleReady();
    poll();
    for (auto *session : clients)
        check(session->phase == client::Phase::Match, "Ready starts match");
    check(a.match.id != c.match.id && a.match.cells == b.match.cells, "Separate match IDs");
    check(a.match.players[0].name == "A \"B\"" && a.match.players[1].name == "C\\D",
          "Quoted names");

    a.move("right");
    b.move("left");
    advance(200);
    check(a.match.tick == 2 && a.match.cells == b.match.cells, "Clients apply the same deltas");
    check(a.match.players[0].score == 2 && a.match.players[1].score == 2, "Server scores");
    check(c.match.players[0].score == 0 && c.match.players[1].score == 0, "Room isolation");
    first.send("SYNC");
    poll();
    check(a.match.tick == 2 && a.match.cells == b.match.cells, "SYNC snapshot");

    d.disconnect();
    poll();
    check(c.phase == client::Phase::Result && c.match.reason == "disconnect" && !c.match.ranked,
          "Disconnected match is not ranked");
    check(a.phase == client::Phase::Match && b.phase == client::Phase::Match,
          "Other match continues");
    // Раунд длится секунду. При шаге 100 мс последний ход приходится на 900 мс,
    // поэтому к финалу у каждого игрока первой комнаты по девять очков.
    advance(800);
    check(a.phase == client::Phase::Result && b.phase == client::Phase::Result, "Timeout result");
    check(a.match.ranked && a.match.winner == 0 && a.match.cells == b.match.cells, "Ranked draw");
    a.requestScores();
    poll();
    check(a.scores.size() == 2 && a.scores[0].points == 9 && a.scores[1].points == 9,
          "Only completed round enters Top-Scores");
    storage::Scores reloaded(scores_file);
    check(reloaded.top().size() == 2 && reloaded.top()[0].name == "A \"B\"", "File persistence");

    a.returnToLobby();
    b.returnToLobby();
    c.returnToLobby();
    poll();
    a.createRoom();
    poll();
    b.joinRoom(a.roomId);
    poll();
    a.toggleReady();
    poll();
    b.leaveRoom();
    poll();
    check(b.phase == client::Phase::Lobby && a.members.size() == 1 && !a.members[0].ready,
          "Leaving a waiting room resets readiness");
    a.leaveRoom();
    poll();
    a.refreshRooms();
    poll();
    check(a.phase == client::Phase::Lobby && a.rooms.empty(), "Empty rooms removed");
    for (auto *session : clients)
        check(session->error.empty(), "No client protocol errors");
    for (auto *session : clients)
        session->disconnect();
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    try {
        run(argv[1]);
        cout << "Client/server protocol integration passed\n";
    } catch (const exception &error) {
        cerr << error.what() << '\n';
        return 1;
    }
}
