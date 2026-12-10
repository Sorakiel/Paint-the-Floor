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
    if (!condition)
        throw RequestError(code, message);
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
};
struct Room {
    vector<int> players;
    unique_ptr<game::Match> match;
};
class Lobby {
    storage::Scores &scores_;
    function<void(int, const string &)> send_;
    map<int, Session> sessions_;
    map<int, Room> rooms_;
    int next_room_ = 1;
    int duration_;
    void broadcast(const Room &room, const string &message) {
        for (int id : room.players)
            send_(id, message);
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
        if (reason == "timeout")
            scores_.save(*room.match);
        broadcast(room, room.match->result(id, reason));
        for (int player_id : room.players) {
            sessions_.at(player_id).room = 0;
            sessions_.at(player_id).ready = false;
        }
        rooms_.erase(id);
    }
    void leave(int player_id, const string &reason) {
        auto &session = sessions_.at(player_id);
        if (!session.room)
            return;
        int id = session.room;
        auto &room = rooms_.at(id);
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
            session.name = name;
            send_(player_id, "WELCOME 1 " + to_string(player_id));
            return;
        }
        require(!session.name.empty(), "BAD_STATE", "Send HELLO first");
        if (type == "LIST_ROOMS") {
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
            if (type == "SYNC") {
                end_message(in);
                send_(player_id, match.snapshot(session.room, "MATCH_SNAPSHOT", now));
            } else {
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
    Lobby(storage::Scores &scores, function<void(int, const string &)> send, int duration)
        : scores_(scores), send_(std::move(send)), duration_(duration) {}
    void connect(int player_id) {
        sessions_.emplace(player_id, Session{});
    }
    bool greeted(int player_id) const {
        return !sessions_.at(player_id).name.empty();
    }
    void disconnect(int player_id) {
        leave(player_id, "disconnect");
        sessions_.erase(player_id);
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
            if (!room.match)
                continue;
            auto &match = *room.match;
            // На границе времени раунд уже завершён: новый шаг не выполняется.
            while (match.next_tick <= now && !match.ended(match.next_tick)) {
                auto cells = match.step();
                broadcast(room, match.delta(entry.first, cells));
            }
            if (match.ended(now))
                finished.push_back(entry.first);
        }
        for (int id : finished)
            finish(id, "timeout");
    }
};
}
