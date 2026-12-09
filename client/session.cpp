#include "session.hpp"
#include "message_reader.hpp"

#include <algorithm>
#include <utility>

namespace client {
namespace {

std::array<Player, 2> readPlayers(MessageReader& in) {
    std::array<Player, 2> players;
    for (int color = 1; color <= 2; ++color) {
        auto& p = players[color - 1];
        p.id = in.number(1);
        p.name = in.text();
        in.number(color, color);
        p.x = in.number(0, boardWidth - 1);
        p.y = in.number(0, boardHeight - 1);
        p.score = in.number(0, cellCount);
    }
    requireField(players[0].id != players[1].id);
    return players;
}

} // namespace

void Session::disconnect() {
    transport_.close();
    phase = Phase::Offline;
    playerId = roomId = sequence_ = 0;
    roomPending = scoresPending = syncing_ = false;
    rooms.clear();
    members.clear();
    scores.clear();
    match = {};
    direction_ = "stop";
    error.clear();
}

void Session::connect(const Endpoint& endpoint, const std::string& nickname) {
    disconnect();
    const auto hello = makeHello(nickname);
    try {
        transport_.open(endpoint);
        phase = Phase::Connecting;
        send(hello);
    } catch (const std::exception& e) {
        disconnect();
        error = e.what();
    }
}

void Session::send(const std::string& body) {
    try {
        transport_.send(body);
    } catch (const std::exception& e) {
        disconnect();
        error = e.what();
    }
}

void Session::poll() {
    if (phase == Phase::Offline)
        return;
    try {
        for (int i = 0; i < 64 && phase != Phase::Offline; ++i) {
            auto msg = transport_.poll();
            if (!msg)
                break;
            receive(*msg);
        }
    } catch (const std::exception& e) {
        disconnect();
        error = e.what();
    }
}

void Session::lobby() {
    phase = Phase::Lobby;
    roomId = 0;
    members.clear();
    roomPending = syncing_ = false;
    direction_ = "stop";
    refreshRooms();
}

void Session::refreshRooms() {
    if (phase == Phase::Lobby)
        send("LIST_ROOMS");
}

void Session::roomCommand(const std::string& body) {
    if (roomPending)
        return;
    error.clear();
    roomPending = true;
    send(body);
}

void Session::createRoom() {
    if (phase == Phase::Lobby)
        roomCommand("CREATE_ROOM");
}
void Session::joinRoom(int id) {
    if (phase == Phase::Lobby && id > 0)
        roomCommand("JOIN_ROOM " + std::to_string(id));
}

void Session::toggleReady() {
    if (phase != Phase::Room)
        return;
    for (const auto& member : members) {
        if (member.id == playerId) {
            roomCommand(member.ready ? "READY 0" : "READY 1");
            return;
        }
    }
}

void Session::leaveRoom() {
    if (phase == Phase::Room || phase == Phase::Match)
        roomCommand("LEAVE_ROOM");
}

void Session::returnToLobby() {
    if (phase == Phase::Result)
        lobby();
}

void Session::requestScores() {
    if (phase != Phase::Lobby && phase != Phase::Result)
        return;
    scoresPending = true;
    send("TOP_SCORES");
}

void Session::move(const std::string& direction) {
    if (phase != Phase::Match || roomPending || direction_ == direction)
        return;
    direction_ = direction;
    send("INPUT " + std::to_string(++sequence_) + " " + direction);
}

void Session::receive(const std::string& body) {
    MessageReader in(body);
    const auto type = in.word();
    if (type == "ERROR") {
        const auto code = in.word();
        const auto detail = in.text();
        in.end();
        if (phase == Phase::Connecting)
            disconnect();
        roomPending = scoresPending = syncing_ = false;
        error = code + ": " + detail;
        return;
    }
    if (phase == Phase::Connecting) {
        playerId = readWelcome(body);
        lobby();
        return;
    }
    if (type == "ROOM_LIST") {
        const int count = in.number(0, 63);
        std::vector<RoomInfo> list;
        for (int i = 0; i < count; ++i) {
            const int id = in.number(1), n = in.number(0, 2);
            const auto status = in.word();
            requireField(status == "playing" || status == "waiting");
            list.push_back({id, n, status == "playing"});
        }
        in.end();
        rooms = std::move(list);
        return;
    }
    if (type == "ROOM_STATE") {
        const int room = in.number(1), n = in.number(1, 2);
        std::vector<Member> list;
        for (int i = 0; i < n; ++i)
            list.push_back({in.number(1), in.text(), in.number(0, 1) != 0});
        in.end();
        if (phase != Phase::Lobby && !(phase == Phase::Room && room == roomId))
            return;
        requireField(
            std::any_of(list.begin(), list.end(), [&](const Member& m) { return m.id == playerId; }));
        members = std::move(list);
        roomId = room;
        phase = Phase::Room;
        roomPending = false;
        return;
    }
    if (type == "ROOM_LEFT") {
        const int room = in.number(1);
        in.end();
        if (phase == Phase::Room && room == roomId)
            lobby();
        return; // При выходе из матча MATCH_RESULT уже открыл экран итога.
    }
    if (type == "TOP_SCORES_RESULT") {
        const int count = in.number(0, 10);
        std::vector<Score> list;
        for (int i = 0; i < count; ++i)
            list.push_back({in.text(), in.number(0, cellCount), in.matchId(), in.text()});
        in.end();
        scores = std::move(list);
        scoresPending = false;
        return;
    }

    if (type != "MATCH_START" && type != "MATCH_SNAPSHOT" && type != "MATCH_DELTA" && type != "MATCH_RESULT")
        return;

    const int room = in.number(1);
    const auto id = in.matchId();
    const int tick = in.number();
    if (room != roomId)
        return;
    if (type == "MATCH_START") {
        if (phase != Phase::Room)
            return;
    } else if (phase != Phase::Match || id != match.id || tick < match.tick)
        return;

    if (type == "MATCH_START" || type == "MATCH_SNAPSHOT") {
        Match next;
        next.roomId = room;
        next.id = id;
        next.tick = tick;
        next.remainingMs = in.number();
        in.number(boardWidth, boardWidth);
        in.number(boardHeight, boardHeight);
        in.number(1); // Длительность серверного тика в миллисекундах.
        const auto cells = in.word();
        requireField(cells.size() == cellCount);
        for (int i = 0; i < cellCount; ++i) {
            requireField(cells[i] >= '0' && cells[i] <= '2');
            next.cells[i] = cells[i] - '0';
        }
        next.players = readPlayers(in);
        in.end();
        match = std::move(next);
        if (type == "MATCH_START") {
            sequence_ = 0;
            direction_ = "stop";
            roomPending = false;
        }
        syncing_ = false;
        phase = Phase::Match;
        return;
    }
    if (type == "MATCH_DELTA") {
        if (tick == match.tick || syncing_)
            return;
        if (tick - match.tick != 1) {
            syncing_ = true;
            send("SYNC");
            return;
        }
        const int remaining = in.number(), count = in.number(0, cellCount);
        std::vector<std::pair<int, int>> changes;
        for (int i = 0; i < count; ++i) {
            const int x = in.number(0, boardWidth - 1), y = in.number(0, boardHeight - 1);
            changes.emplace_back(y * boardWidth + x, in.number(0, 2));
        }
        auto players = readPlayers(in);
        in.end();
        for (const auto& cell : changes)
            match.cells[cell.first] = cell.second;
        match.players = std::move(players);
        match.tick = tick;
        match.remainingMs = remaining;
        return;
    }

    const auto reason = in.word();
    requireField(reason == "timeout" || reason == "disconnect" || reason == "leave");
    const int winner = in.number();
    const bool ranked = in.number(0, 1) != 0;
    auto players = readPlayers(in);
    in.end();
    requireField(winner == 0 || winner == players[0].id || winner == players[1].id);
    match.players = std::move(players);
    match.tick = tick;
    match.reason = reason;
    match.winner = winner;
    match.ranked = ranked;
    if (reason == "timeout")
        match.remainingMs = 0;
    phase = Phase::Result;
    roomId = 0;
    members.clear();
    roomPending = syncing_ = false;
}

} // namespace client
