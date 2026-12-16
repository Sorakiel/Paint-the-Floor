#pragma once
#include "protocol.hpp"
#include "scores.hpp"
#include <algorithm>
#include <functional>
#include <iomanip>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace app {

using namespace std;

struct RequestError : runtime_error {
    string code;
    RequestError(const string &error_code, const string &message)
        : runtime_error(message), code(error_code) {}
};
inline void require(bool condition, const char *code, const char *message) {
    if (!condition) throw RequestError(code, message);
}
// Для чисел разрешены только десятичные цифры без знака и дробной части.
inline int number(istream &in) {
    string token;
    require(bool(in >> token) && !token.empty() &&
                token.find_first_not_of("0123456789") == string::npos,
            "BAD_REQUEST", "Expected nonnegative integer");
    try {
        return stoi(token);
    } catch (const exception &) {
        throw RequestError("BAD_REQUEST", "Integer out of range");
    }
}
inline void end_message(istream &in) {
    require((in >> ws).eof(), "BAD_REQUEST", "Unexpected fields");
}
// Комната 0 означает общее лобби; готовность относится только к текущей комнате.
struct Session {
    string name;
    int room = 0;
    bool ready = false;
    bool watching = false;
};
struct Room {
    vector<int> players, viewers;
    unique_ptr<game::Match> match;
};
class Lobby {
    storage::Scores &scores_;
    function<void(int, const string &)> send_;
    map<int, Session> sessions_;
    map<int, Room> rooms_;
    int next_room_ = 1;
    int duration_;
    function<bool(const string &, const string &, bool)> authenticate_;
    map<int, bool> secure_;
    function<bool(const string &)> registered_;
    void broadcast(const Room &room, const string &message) {
        for (int id : room.players)
            send_(id, message);
        for (int id : room.viewers)
            send_(id, message);
    }
    void award(int id, const string &name) {
        if (scores_.award(sessions_.at(id).name, name)) {
            ostringstream out;
            out << "ACHIEVEMENT " << quoted(name);
            send_(id, out.str());
        }
    }
    void room_state(int id) {
        const auto &room = rooms_.at(id);
        ostringstream out;
        out << "ROOM_STATE " << id << ' ' << room.players.size();
        for (int player_id : room.players) {
            const auto &session = sessions_.at(player_id);
            out << ' ' << player_id << ' ' << quoted(session.name) << ' ' << session.ready;
        }
        broadcast(room, out.str());
    }
    // Прерванные матчи не попадают в рейтинг. После финала комната удаляется.
    void finish(int id, const string &reason) {
        auto &room = rooms_.at(id);
        if (reason == "timeout") {
            scores_.save(*room.match);
            for (const auto &player : room.match->players) {
                int other = room.match->players[0].id == player.id ? 1 : 0;
                if (player.score > room.match->players[other].score)
                    award(player.id, "Первая победа");
                if (player.score >= 20) award(player.id, "20 клеток");
                if (player.repaints >= 10) award(player.id, "10 перекрасок");
            }
        }
        broadcast(room, room.match->result(id, reason));
        for (int player_id : room.players) {
            sessions_.at(player_id).room = 0;
            sessions_.at(player_id).ready = false;
        }
        for (int viewer : room.viewers) {
            sessions_.at(viewer).room = 0;
            sessions_.at(viewer).watching = false;
        }
        rooms_.erase(id);
    }
    void leave(int player_id, const string &reason) {
        auto &session = sessions_.at(player_id);
        if (!session.room) return;
        int id = session.room;
        auto &room = rooms_.at(id);
        // Выход зрителя меняет только список рассылки. Матч продолжается,
        // пока в нём остаются оба игрока.
        if (session.watching) {
            auto &viewers = room.viewers;
            viewers.erase(remove(viewers.begin(), viewers.end(), player_id), viewers.end());
            session.room = 0;
            session.watching = false;
            return;
        }
        if (room.match) {
            finish(id, reason);
            return;
        }
        auto &members = room.players;
        members.erase(remove(members.begin(), members.end(), player_id), members.end());
        session.room = 0;
        session.ready = false;
        if (members.empty())
            rooms_.erase(id);
        else {
            // После выхода участника оставшийся игрок подтверждает готовность заново.
            for (int other : members)
                sessions_.at(other).ready = false;
            room_state(id);
        }
    }
    // Сервер определяет игрока по соединению и проверяет допустимость каждой команды.
    void execute(int player_id, const string &text, game::Clock::time_point now) {
        auto &session = sessions_.at(player_id);
        for (unsigned char c : text)
            require(c >= 32 || c == '\t', "BAD_REQUEST", "Control character in message");
        istringstream in(text);
        string type;
        require(bool(in >> type), "BAD_REQUEST", "Empty command");
        // Признак защищённого соединения задаёт сервер при подключении.
        // Проверяем его до разбора логина и пароля.
        if (type == "REGISTER" || type == "LOGIN") {
            require(session.name.empty() && secure_[player_id] && bool(authenticate_), "BAD_STATE",
                    "TLS required");
            int version = number(in);
            string name, password;
            require(bool(in >> quoted(name) >> quoted(password)), "BAD_REQUEST",
                    "Expected credentials");
            end_message(in);
            require(version == 1, "VERSION", "Expected version 1");
            for (const auto &[id, other] : sessions_)
                require(other.name != name, "AUTH", "Account already connected");
            bool accepted = authenticate_(name, password, type == "REGISTER");
            fill(password.begin(), password.end(), '\0');
            require(accepted, "AUTH", "Invalid credentials or account exists");
            session.name = name;
            send_(player_id, "WELCOME 1 " + to_string(player_id));
            return;
        }
        // Гость входит по имени без пароля. Если имя уже закреплено за аккаунтом,
        // войти под ним можно только через LOGIN.
        if (type == "HELLO") {
            require(session.name.empty(), "BAD_STATE", "HELLO already received");
            int version = number(in);
            string name;
            require(bool(in >> quoted(name)), "BAD_REQUEST", "Expected name");
            end_message(in);
            require(version == 1, "VERSION", "Expected version 1");
            require(!name.empty() && name.size() <= 24, "BAD_REQUEST",
                    "Name must have 1..24 UTF-8 bytes");
            for (unsigned char c : name)
                require(c >= 32 && c != 127, "BAD_REQUEST", "Control character in name");
            require(!registered_ || !registered_(name), "AUTH", "Use TLS login for this account");
            session.name = name;
            send_(player_id, "WELCOME 1 " + to_string(player_id));
            return;
        }
        require(!session.name.empty(), "BAD_STATE", "Send HELLO first");
        // Номер комнаты в сообщении сверяем с текущей комнатой отправителя.
        // В общий чат попадают только сообщения тех, кто сейчас в лобби.
        if (type == "CHAT") {
            int room = number(in);
            string text;
            require(bool(in >> quoted(text)), "BAD_REQUEST", "Expected message");
            end_message(in);
            require(room == session.room && !text.empty() && text.size() <= 640, "BAD_REQUEST",
                    "Invalid chat scope or length");
            ostringstream out;
            out << "CHAT " << room << ' ' << quoted(session.name) << ' ' << quoted(text);
            if (room)
                broadcast(rooms_.at(room), out.str());
            else
                for (const auto &[id, other] : sessions_)
                    if (!other.name.empty() && other.room == 0) send_(id, out.str());
        } else if (type == "WATCH") {
            int id = number(in);
            end_message(in);
            require(!session.room, "BAD_STATE", "Leave current room first");
            require(rooms_.count(id) && rooms_.at(id).match, "ROOM_NOT_FOUND", "No active match");
            session.room = id;
            session.watching = true;
            // Зритель пропустил начало игры. Отправляем ему всё поле на текущем тике,
            // чтобы дальше он мог применять те же изменения, что и игроки.
            rooms_.at(id).viewers.push_back(player_id);
            send_(player_id, rooms_.at(id).match->snapshot(id, "MATCH_SNAPSHOT", now));
        } else if (type == "ACHIEVEMENTS") {
            end_message(in);
            auto awards = scores_.awards(session.name);
            ostringstream out;
            out << "ACHIEVEMENTS_RESULT " << awards.size();
            for (const auto &name : awards)
                out << ' ' << quoted(name);
            send_(player_id, out.str());
        } else if (type == "LIST_ROOMS") {
            end_message(in);
            ostringstream out;
            out << "ROOM_LIST " << rooms_.size();
            for (const auto &[id, room] : rooms_)
                out << ' ' << id << ' ' << room.players.size() << ' '
                    << (room.match ? "playing" : "waiting");
            send_(player_id, out.str());
        } else if (type == "CREATE_ROOM") {
            end_message(in);
            require(session.room == 0, "BAD_STATE", "Leave current room first");
            int id = next_room_++;
            rooms_[id].players.push_back(player_id);
            session.room = id;
            room_state(id);
        } else if (type == "JOIN_ROOM") {
            require(session.room == 0, "BAD_STATE", "Leave current room first");
            int id = number(in);
            end_message(in);
            require(rooms_.count(id) != 0, "ROOM_NOT_FOUND", "Unknown room");
            auto &room = rooms_.at(id);
            require(!room.match, "ROOM_PLAYING", "Match already started");
            require(room.players.size() < 2, "ROOM_FULL", "Room has two players");
            room.players.push_back(player_id);
            session.room = id;
            session.ready = false;
            room_state(id);
        } else if (type == "READY") {
            require(session.room != 0 && !rooms_.at(session.room).match, "BAD_STATE",
                    "READY requires waiting room");
            int ready = number(in);
            end_message(in);
            require(ready <= 1, "BAD_REQUEST", "READY must be 0 or 1");
            session.ready = ready == 1;
            int id = session.room;
            auto &room = rooms_.at(id);
            room_state(id);
            // Один игрок может нажать «Готов» ещё до прихода второго.
            // Запускаем таймер, когда готовность подтвердили оба.
            if (room.players.size() == 2 && sessions_.at(room.players[0]).ready &&
                sessions_.at(room.players[1]).ready) {
                int first_player_id = room.players[0], second_player_id = room.players[1];
                room.match = make_unique<game::Match>(
                    scores_.allocate_match(), first_player_id, sessions_.at(first_player_id).name,
                    second_player_id, sessions_.at(second_player_id).name, now, duration_);
                broadcast(room, room.match->snapshot(id, "MATCH_START", now));
            }
        } else if (type == "LEAVE_ROOM") {
            end_message(in);
            require(session.room != 0, "BAD_STATE", "Not in a room");
            int id = session.room;
            leave(player_id, "leave");
            send_(player_id, "ROOM_LEFT " + to_string(id));
        } else if (type == "INPUT" || type == "SYNC") {
            require(session.room != 0 && rooms_.at(session.room).match != nullptr, "BAD_STATE",
                    "INPUT/SYNC requires an active match");
            auto &match = *rooms_.at(session.room).match;
            // Запросить поле заново может и зритель. Право управлять персонажем
            // проверяем отдельно при обработке INPUT.
            if (type == "SYNC") {
                end_message(in);
                send_(player_id, match.snapshot(session.room, "MATCH_SNAPSHOT", now));
            } else {
                require(!session.watching, "BAD_STATE", "Spectators cannot move");
                int seq = number(in);
                string direction;
                require(bool(in >> direction), "BAD_REQUEST", "Expected direction");
                end_message(in);
                require(direction == "stop" || direction == "up" || direction == "down" ||
                            direction == "left" || direction == "right",
                        "BAD_REQUEST", "Invalid direction");
                match.input(player_id, seq, direction);
            }
        } else if (type == "TOP_SCORES") {
            end_message(in);
            auto scores = scores_.top();
            ostringstream out;
            out << "TOP_SCORES_RESULT " << scores.size();
            for (const auto &score : scores)
                out << ' ' << quoted(score.name) << ' ' << score.score << ' ' << score.match_id
                    << ' ' << quoted(score.achieved_at);
            send_(player_id, out.str());
        } else
            throw RequestError("UNKNOWN_TYPE", "Unknown message type");
    }

  public:
    Lobby(storage::Scores &scores, function<void(int, const string &)> send, int duration,
          function<bool(const string &, const string &, bool)> authenticate = {},
          function<bool(const string &)> registered = {})
        : scores_(scores), send_(std::move(send)), duration_(duration),
          authenticate_(std::move(authenticate)), registered_(std::move(registered)) {}
    void connect(int player_id, bool secure = false) {
        secure_[player_id] = secure;
        sessions_.emplace(player_id, Session{});
    }
    bool greeted(int player_id) const { return !sessions_.at(player_id).name.empty(); }
    void disconnect(int player_id) {
        leave(player_id, "disconnect");
        sessions_.erase(player_id);
        secure_.erase(player_id);
    }
    void message(int player_id, const string &text, game::Clock::time_point now) {
        try {
            execute(player_id, text, now);
        } catch (const RequestError &e) {
            ostringstream out;
            out << "ERROR " << e.code << ' ' << quoted(string(e.what()));
            send_(player_id, out.str());
        }
    }
    void tick(game::Clock::time_point now) {
        vector<int> finished;
        for (auto &entry : rooms_) {
            auto &room = entry.second;
            if (!room.match) continue;
            auto &match = *room.match;
            // На границе времени раунд уже завершён: новый шаг не выполняется.
            while (match.next_tick <= now && !match.ended(match.next_tick)) {
                auto cells = match.step();
                broadcast(room, match.delta(entry.first, cells));
            }
            if (match.ended(now)) finished.push_back(entry.first);
        }
        // finish удаляет комнату из rooms_. Сначала завершаем обход, чтобы
        // не удалить элемент, на который указывает текущий итератор.
        for (int id : finished)
            finish(id, "timeout");
    }
};
} // namespace app
