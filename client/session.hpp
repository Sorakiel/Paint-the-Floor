#pragma once

#include "connection.hpp"
#include <array>
#include <string>
#include <vector>

namespace client {

constexpr int boardWidth = 20, boardHeight = 15, cellCount = boardWidth * boardHeight;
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

class Session {
public:
    explicit Session(Transport& transport) : transport_(transport) {}

    Phase phase = Phase::Offline;
    int playerId = 0, roomId = 0;
    bool roomPending = false, scoresPending = false;
    std::string error;
    std::vector<RoomInfo> rooms;
    std::vector<Member> members;
    Match match;
    std::vector<Score> scores;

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
    bool syncing_ = false;
    int sequence_ = 0;
    std::string direction_ = "stop";

    void receive(const std::string& body);
    void roomCommand(const std::string& body);
    void send(const std::string& body);
    void lobby();
};

} // namespace client
