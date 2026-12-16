#include "server/lobby.hpp"
#include <cstdio>
#include <iostream>
#include <stdexcept>

using namespace std;

void check(bool value, const char *message) {
    if (!value)
        throw runtime_error(message);
}
using game::Clock;
game::Match match() {
    return game::Match("1", 1, "A", 2, "B", Clock::now());
}
// Кадр должен собираться при любом разбиении TCP-потока; очереди имеют предел.
void framing() {
    string sample = u8"HELLO 1 \"Никита\"";
    auto bytes = wire::frame(sample);
    for (size_t split = 0; split < bytes.size(); ++split) {
        wire::Decoder d;
        string out;
        d.append(bytes.data(), split);
        check(!d.next(out), "Premature frame");
        // Вместе с концом первого кадра отдаём сразу весь второй.
        // Декодер должен вернуть их по очереди без дополнительного чтения.
        auto rest = bytes.substr(split) + bytes;
        d.append(rest.data(), rest.size());
        check(d.next(out) && out == sample, "Fragment decode");
        check(d.next(out) && out == sample, "Coalesced decode");
        check(!d.next(out), "Unexpected frame");
    }
    for (string invalid : {string(4, '\0'), string("\0\1\0\1", 4)}) {
        wire::Decoder d;
        d.append(invalid.data(), invalid.size());
        bool threw = false;
        try {
            string out;
            d.next(out);
        } catch (...) {
            threw = true;
        }
        check(threw, "Invalid frame accepted");
    }
    wire::Outbox box;
    check(box.push(sample), "Queue push");
    box.consume(1);
    check(string(box.data(), box.size()) == bytes.substr(1), "Partial send offset");
    box.consume(bytes.size() - 1);
    check(box.empty(), "Queue drained");
    string big(60000, 'a');
    int n = 0;
    while (box.push(big))
        ++n;
    check(n == 4, "Output not bounded");
}
// Проверяем правила на маленьких известных состояниях поля без сетевых задержек.
void rules() {
    auto m = match();
    check(m.players[0].score == 0 && m.board[0] == 0, "Neutral start");
    m.input(1, 1, "right");
    auto d = m.step();
    check(m.players[0].x == 1 && m.players[0].score == 1 && d.size() == 1, "Capture");
    // Меняем направление, но повторяем старый номер команды.
    // Если сервер отбросил повтор, игрок продолжит идти вправо.
    m.input(1, 1, "left");
    m.step();
    check(m.players[0].x == 2, "Duplicate sequence");
    m.input(1, 2, "left");
    m.step();
    check(m.players[0].score == 2, "Own cell");
    m.input(1, 3, "stop");
    d = m.step();
    check(d.empty(), "Stop paints");
    m.players[0].x = 0;
    m.input(1, 4, "left");
    m.step();
    check(m.players[0].x == 0, "Bounds");
    m = match();
    m.players[1].x = 2;
    m.players[1].y = 0;
    m.input(1, 0, "right");
    m.input(2, 0, "left");
    d = m.step();
    check(m.players[0].x == 0 && m.players[1].x == 2 && d.empty(), "Same target");
    m.players[1].x = 1;
    m.step();
    check(m.players[0].x == 0 && m.players[1].x == 1, "Swap");
    m.input(2, 1, "right");
    m.step();
    check(m.players[0].x == 0 && m.players[1].x == 2, "Occupied at start");
    m = match();
    m.board[1] = 2;
    m.players[1].score = 1;
    m.input(1, 0, "right");
    m.step();
    check(m.players[0].score == 1 && m.players[1].score == 0, "Repaint score transfer");
    check(m.result(1, "timeout").find(" timeout 1 1 ") != string::npos, "Winner");
    check(m.result(1, "disconnect").find(" disconnect 0 0 ") != string::npos, "Aborted winner");
    m = match();
    check(m.result(1, "timeout").find(" timeout 0 1 ") != string::npos, "Draw");
    // Проверяем последнюю миллисекунду игры и сам момент окончания раунда.
    check(!m.ended(m.started + chrono::milliseconds(59999)) &&
              m.ended(m.started + chrono::milliseconds(60000)),
          "Deadline");
    m.input(1, 0, "right");
    m.input(2, 0, "left");
    d = m.step();
    check(d.size() == 2, "Two captures");
}
// Повторный финал не дублирует строки; рейтинг переживает повторное чтение файла.
void scores(const string &path) {
    string id;
    vector<storage::Score> expected;
    {
        storage::Scores table(path);
        id = table.allocate_match();
        auto m = match();
        m.id = id;
        m.players[0].name = u8"Имя с пробелами и \"кавычками\"";
        m.players[0].score = 9;
        table.save(m);
        table.save(m);
        auto top = table.top();
        check(top.size() == 2 && top[0].score == 9 && top[0].name == m.players[0].name,
              "Scores/idempotence/escaped names");
        for (int i = 0; i < 6; ++i) {
            m.id = table.allocate_match();
            table.save(m);
        }
        check(table.top().size() == 10, "Top ten");
        expected = table.top();
    }
    storage::Scores table(path);
    auto actual = table.top();
    check(actual.size() == expected.size(), "Score count after restart");
    for (size_t i = 0; i < actual.size(); ++i)
        check(actual[i].name == expected[i].name && actual[i].score == expected[i].score &&
                  actual[i].match_id == expected[i].match_id &&
                  actual[i].achieved_at == expected[i].achieved_at,
              "Exact results and names after restart");
    auto repeated = match();
    repeated.id = id;
    repeated.players[0].score = 100;
    table.save(repeated);
    check(table.top()[0].score == 9, "Duplicate after restart");
    check(table.top().size() == 10 && table.allocate_match() != id,
          "Restart persistence/unique match ID");
    check(table.top()[0].match_id == id, "Stable ranking of equal scores");
    storage::Scores bad_path(path + ".missing/scores.txt");
    bool failed = false;
    try {
        bad_path.save(match());
    } catch (const exception &) {
        failed = true;
    }
    check(failed && bad_path.top().empty(), "Failed write is not reported as saved");
}
// Готовность запускает матч, таймер завершает его без ввода, разрыв исключает из рейтинга.
void lobby(const string &path) {
    storage::Scores table(path + ".lobby");
    vector<pair<int, string>> output;
    app::Lobby lobby(table, [&](int p, const string &j) { output.emplace_back(p, j); }, 1000);
    auto now = Clock::now();
    for (int i = 1; i <= 3; ++i) {
        lobby.connect(i);
        lobby.message(i, "HELLO 1 Player", now);
    }
    lobby.message(1, "CREATE_ROOM extra", now);
    check(output.back().second.find("ERROR BAD_REQUEST ") == 0, "Reject extra fields");
    lobby.message(1, "CREATE_ROOM", now);
    lobby.message(2, "JOIN_ROOM 1", now);
    lobby.message(3, "JOIN_ROOM 1", now);
    check(output.back().second.find("ERROR ROOM_FULL ") == 0, "Room capacity");
    lobby.message(1, "READY 2", now);
    check(output.back().second.find("ERROR BAD_REQUEST ") == 0, "Reject invalid boolean");
    lobby.message(1, "READY 1", now);
    lobby.message(2, "READY 1", now);
    check(output.back().second.find("MATCH_START ") == 0, "Ready starts");
    lobby.tick(now + chrono::milliseconds(1000));
    check(output.back().second.find("MATCH_RESULT 1 1 9 timeout 0 1 ") == 0, "Timer without input");
    check(table.top().size() == 2, "Timeout ranked");
    lobby.message(1, "CREATE_ROOM", now);
    lobby.message(2, "JOIN_ROOM 2", now);
    lobby.message(1, "READY 1", now);
    lobby.message(2, "READY 1", now);
    lobby.disconnect(1);
    check(output.back().second.find(" disconnect 0 0 ") != string::npos, "Disconnect abort");
    check(table.top().size() == 2, "Abort excluded");
}
int main(int argc, char **argv) {
    if (argc != 2)
        return 2;
    try {
        framing();
        rules();
        scores(argv[1]);
        lobby(argv[1]);
        cout << "All core checks passed\n";
    } catch (const exception &e) {
        cerr << e.what() << '\n';
        return 1;
    }
}
