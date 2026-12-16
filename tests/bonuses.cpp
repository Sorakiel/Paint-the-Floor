#include "server/database.hpp"
#include "server/lobby.hpp"
#include <iostream>
using namespace std;
void check(bool value, const char *why) {
    if (!value) throw runtime_error(why);
}
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    try {
        string path = argv[1], keyfile = path + ".key";
        array<unsigned char, 32> key{};
        randombytes_buf(key.data(), key.size());
        ofstream keyout(keyfile, ios::binary);
        keyout.write(reinterpret_cast<const char *>(key.data()), key.size());
        keyout.close();
        storage::Database db(keyfile);
        storage::Accounts accounts(db, path + ".accounts");
        check(accounts.authenticate("Alice", "password123", true), "register");
        check(!accounts.authenticate("Alice", "password123", true), "duplicate register");
        check(!accounts.authenticate("Alice", "incorrect", false), "wrong password");
        // Заново читаем аккаунты с диска, чтобы проверить вход после перезапуска.
        storage::Accounts restart(db, path + ".accounts");
        check(restart.authenticate("Alice", "password123", false), "login after restart");
        auto plain = db.read(path + ".accounts");
        check(plain.find("$argon2id$") != string::npos && plain.find("password123") == string::npos,
              "Argon2id");
        storage::Scores scores(
            path, [&] { return db.read(path); }, [&](const string &s) { db.write(path, s); });
        map<int, vector<string>> messages;
        auto now = game::Clock::now();
        app::Lobby lobby(
            scores, [&](int id, const string &s) { messages[id].push_back(s); }, 1000,
            [&](const string &n, const string &p, bool signup) {
                return restart.authenticate(n, p, signup);
            });
        auto send = [&](int id, const string &s) { lobby.message(id, s, now); };
        // Только первое соединение помечаем как защищённое. Здесь проверяем
        // правила входа в Lobby, а само TLS-соединение проверяет network_bonuses.py.
        for (int id = 1; id <= 4; ++id)
            lobby.connect(id, id == 1);
        send(1, "LOGIN 1 Alice password123");
        check(messages[1].back().rfind("WELCOME", 0) == 0, "TLS login");
        send(2, "LOGIN 1 Alice password123");
        check(messages[2].back().rfind("ERROR", 0) == 0, "reject plaintext login");
        send(2, "HELLO 1 Bob");
        send(3, "HELLO 1 Viewer");
        send(4, "HELLO 1 Outside");
        send(1, "CREATE_ROOM");
        send(2, "JOIN_ROOM 1");
        // Четвёртый клиент остаётся в лобби. По размеру его очереди проверяем,
        // что сообщение из комнаты ему не пришло.
        auto outside = messages[4].size();
        send(1, "CHAT 1 hello");
        check(messages[2].back() == "CHAT 1 \"Alice\" \"hello\"", "room chat");
        check(messages[4].size() == outside, "chat isolation");
        send(4, "CHAT 1 forbidden");
        check(messages[4].back().rfind("ERROR", 0) == 0, "chat scope");
        send(1, "READY 1");
        send(2, "READY 1");
        send(3, "WATCH 1");
        check(messages[3].back().rfind("MATCH_SNAPSHOT", 0) == 0, "spectator snapshot");
        send(3, "INPUT 1 right");
        check(messages[3].back().rfind("ERROR", 0) == 0, "spectator input");
        send(1, "INPUT 1 right");
        now += chrono::milliseconds(200);
        lobby.tick(now);
        check(messages[3].back().rfind("MATCH_DELTA", 0) == 0, "spectator delta");
        send(3, "LEAVE_ROOM");
        now += chrono::milliseconds(800);
        lobby.tick(now);
        send(1, "ACHIEVEMENTS");
        check(messages[1].back().find("Первая победа") != string::npos, "winner achievement");
        check(!scores.award("Alice", "Первая победа"), "award once");
        storage::Scores loaded(
            path, [&] { return db.read(path); }, [&](const string &s) { db.write(path, s); });
        check(loaded.top().size() == 2 && loaded.awards("Alice").size() == 1,
              "encrypted persistence");
        // Неверный ключ и изменение шифротекста должны отклоняться.
        key[0] ^= 1;
        ofstream badkey(keyfile, ios::binary);
        badkey.write(reinterpret_cast<const char *>(key.data()), key.size());
        badkey.close();
        bool rejected = false;
        try {
            storage::Database bad(keyfile);
            bad.read(path);
        } catch (const exception &) {
            rejected = true;
        }
        check(rejected, "wrong key");
        fstream damaged(path, ios::binary | ios::in | ios::out);
        damaged.seekg(25);
        char byte;
        damaged.get(byte);
        damaged.seekp(25);
        damaged.put(byte ^ 1);
        damaged.close();
        rejected = false;
        try {
            db.read(path);
        } catch (const exception &) {
            rejected = true;
        }
        check(rejected, "tampered ciphertext");
        cout << "Bonus scenarios passed\n";
    } catch (const exception &e) {
        cerr << e.what() << '\n';
        return 1;
    }
}
