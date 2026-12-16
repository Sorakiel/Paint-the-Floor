#include "mock_transport.hpp"
#include "message_reader.hpp"

#include <algorithm>
#include <ctime>
#include <utility>

namespace client {
namespace {

constexpr int guestId = 1, botId = 2, watchRoom = 2, roundMs = 60000, tickMs = 100;
constexpr char botName[] = "Лиса";
using Point = std::pair<int, int>;

// Сначала вычисляем желаемую позицию. Проверка столкновений выполняется позже,
// когда известны намерения обоих игроков.
Point target(const Player& p, const std::string& direction) {
    Point next{p.x, p.y};
    if (direction == "up")
        --next.second;
    if (direction == "down")
        ++next.second;
    if (direction == "left")
        --next.first;
    if (direction == "right")
        ++next.first;
    if (next.first < 0 || next.first >= boardWidth || next.second < 0 || next.second >= boardHeight)
        return {p.x, p.y};
    return next;
}

std::string utcNow() {
    const auto t = std::time(nullptr);
    std::ostringstream out;
    out << std::put_time(std::gmtime(&t), "%Y-%m-%dT%H:%M:%SZ");
    return out.str();
}

} // namespace

MockTransport::MockTransport(Now now) : now_(std::move(now)) {}

void MockTransport::open(const Endpoint&) {
    close();
    connected_ = true;
}

void MockTransport::close() {
    if (room_ == waitingRoom_ && !game_.id.empty())
        waitingRoom_ = nextRoom_++;
    connected_ = false;
    nickname_.clear();
    room_ = 0;
    game_ = {};
    replies_.clear();
}

// Даже при отсутствии нажатий игровое время идёт. Опрос позволяет боту войти
// в комнату, а матчу закончиться без дополнительной команды пользователя.
std::optional<std::string> MockTransport::poll() {
    if (!connected_)
        return std::nullopt;
    if (replies_.empty())
        advance(now_());
    if (replies_.empty())
        return std::nullopt;
    auto reply = std::move(replies_.front());
    replies_.pop_front();
    return reply;
}

// Разбираем текст команды так же, как при обмене по сети. Ответы придут через
// poll(), поэтому вызывающий код не получает особого доступа к состоянию бота.
void MockTransport::send(const std::string& body) {
    if (!connected_)
        throw std::runtime_error("Соединение закрыто.");
    auto now = now_();
    advance(now);
    try {
        MessageReader in(body);
        const auto type = in.word();
        if (type == "HELLO") {
            const int version = in.number();
            auto name = in.text();
            in.end();
            makeHello(name); // Та же длина в байтах UTF-8, что и у исходящей команды.
            if (!nickname_.empty())
                replies_.push_back(R"(ERROR BAD_STATE "HELLO already received")");
            else if (version != 1)
                replies_.push_back(R"(ERROR VERSION "Expected version 1")");
            else {
                nickname_ = std::move(name);
                replies_.push_back("WELCOME 1 1");
            }
        } else if (nickname_.empty()) {
            replies_.push_back(R"(ERROR BAD_STATE "Send HELLO first")");
        } else if (type == "CHAT") {
            const int room = in.number();
            auto message = in.text();
            in.end();
            requireField(room == room_);
            std::ostringstream echo;
            echo << "CHAT " << room << ' ' << std::quoted(nickname_) << ' ' << std::quoted(message);
            replies_.push_back(echo.str());
        } else if (type == "ACHIEVEMENTS") {
            replies_.push_back("ACHIEVEMENTS_RESULT 0");
        // Для демонстрации наблюдения создаём отдельный матч и сразу передаём снимок.
        // Вход зрителя в реальный матч обрабатывает серверный Lobby.
        } else if (type == "WATCH") {
            requireField(in.number() == watchRoom && !room_);
            in.end();
            room_ = watchRoom;
            botPresent_ = true;
            hosting_ = true;
            game_ = {};
            game_.id = std::to_string(nextMatch_++);
            game_.roomId = room_;
            game_.remainingMs = roundMs;
            game_.players = {Player{3, "Ира"}, Player{4, "Марк", 19, 14}};
            start_ = now;
            snapshot("MATCH_SNAPSHOT");
        } else if (type == "LIST_ROOMS") {
            in.end();
            std::ostringstream out;
            out << "ROOM_LIST " << (room_ && room_ != waitingRoom_ ? 3 : 2);
            out << ' ' << waitingRoom_ << ' ' << (room_ == waitingRoom_ ? 2 : 1)
                << (room_ == waitingRoom_ && !game_.id.empty() ? " playing" : " waiting");
            out << ' ' << watchRoom << " 2 playing";
            if (room_ && room_ != waitingRoom_)
                out << ' ' << room_ << ' ' << (botPresent_ ? 2 : 1)
                    << (game_.id.empty() ? " waiting" : " playing");
            replies_.push_back(out.str());
        } else if (type == "CREATE_ROOM" || type == "JOIN_ROOM") {
            const bool host = type == "CREATE_ROOM";
            int id = host ? nextRoom_ : in.number(1);
            in.end();
            if (room_)
                replies_.push_back(R"(ERROR BAD_STATE "Leave current room first")");
            else if (id == watchRoom)
                replies_.push_back(R"(ERROR ROOM_PLAYING "Match already started")");
            else if (!host && id != waitingRoom_)
                replies_.push_back(R"(ERROR ROOM_NOT_FOUND "Unknown room")");
            else {
                if (host)
                    ++nextRoom_;
                enter(id, host, now);
            }
        } else if (type == "READY") {
            bool ready = in.number(0, 1) != 0;
            in.end();
            if (!room_ || !game_.id.empty())
                replies_.push_back(R"(ERROR BAD_STATE "Not in a waiting room")");
            else {
                guestReady_ = ready;
                publishRoom();
                if (guestReady_ && botPresent_)
                    startMatch(now);
            }
        } else if (type == "LEAVE_ROOM") {
            in.end();
            if (!room_)
                replies_.push_back(R"(ERROR BAD_STATE "Not in a room")");
            else {
                const int oldRoom = room_;
                if (room_ == watchRoom)
                    game_ = {};
                else if (!game_.id.empty())
                    finish(false);
                room_ = 0;
                replies_.push_back("ROOM_LEFT " + std::to_string(oldRoom));
            }
        } else if (type == "TOP_SCORES") {
            in.end();
            publishScores();
        } else if (type == "INPUT" || type == "SYNC") {
            if (game_.id.empty())
                replies_.push_back(R"(ERROR BAD_STATE "INPUT/SYNC requires an active match")");
            else if (type == "SYNC") {
                in.end();
                snapshot("MATCH_SNAPSHOT");
            } else {
                int seq = in.number();
                auto dir = in.word();
                in.end();
                requireField(dir == "up" || dir == "down" || dir == "left" || dir == "right" ||
                             dir == "stop");
                if (seq > lastInput_) {
                    lastInput_ = seq;
                    direction_ = std::move(dir);
                }
            }
        } else
            replies_.push_back(R"(ERROR UNKNOWN_TYPE "Unknown message type")");
    } catch (const std::invalid_argument&) {
        replies_.push_back(R"(ERROR BAD_REQUEST "Invalid command fields")");
    }
}

// При создании комнаты имитируем ожидание соперника. При присоединении
// к существующей комнате бот уже находится внутри.
void MockTransport::enter(int room, bool host, Clock::time_point now) {
    room_ = room;
    hosting_ = host;
    guestReady_ = false;
    botPresent_ = !host;
    botArrival_ = now + std::chrono::milliseconds(1200);
    publishRoom();
}

void MockTransport::publishRoom() {
    std::ostringstream out;
    out << "ROOM_STATE " << room_ << ' ' << (botPresent_ ? 2 : 1);
    auto guest = [&] { out << ' ' << guestId << ' ' << std::quoted(nickname_) << ' ' << int(guestReady_); };
    auto bot = [&] { out << ' ' << botId << ' ' << std::quoted(botName) << " 1"; };
    if (!hosting_)
        bot();
    guest();
    if (hosting_ && botPresent_)
        bot();
    replies_.push_back(out.str());
}

// Порядок участников задаёт цвета и стартовые углы. Он зависит от того,
// создал пользователь комнату или вошёл к боту.
void MockTransport::startMatch(Clock::time_point now) {
    game_ = {};
    game_.roomId = room_;
    game_.id = std::to_string(nextMatch_++);
    game_.remainingMs = roundMs;
    game_.players[hosting_ ? 0 : 1] = {guestId, nickname_};
    game_.players[hosting_ ? 1 : 0] = {botId, botName};
    game_.players[1].x = boardWidth - 1;
    game_.players[1].y = boardHeight - 1;
    start_ = now;
    direction_ = "stop";
    lastInput_ = -1;
    snapshot("MATCH_START");
}

void MockTransport::writePlayers(std::ostream& out) const {
    for (int i = 0; i < 2; ++i) {
        const auto& p = game_.players[i];
        out << ' ' << p.id << ' ' << std::quoted(p.name) << ' ' << i + 1 << ' ' << p.x << ' ' << p.y << ' '
            << p.score;
    }
}

// Старт и восстановление используют одну раскладку полей. Кодируем карту
// последовательностью цифр в том же порядке, в котором её читает Session.
void MockTransport::snapshot(const char* type) {
    std::ostringstream out;
    out << type << ' ' << room_ << ' ' << game_.id << ' ' << game_.tick << ' ' << game_.remainingMs << ' '
        << boardWidth << ' ' << boardHeight << ' ' << tickMs << ' ';
    for (int owner : game_.cells)
        out << owner;
    writePlayers(out);
    replies_.push_back(out.str());
}

// Вызывающий код может пропустить несколько интервалов между опросами.
// Выполняем каждый прошедший игровой шаг до границы раунда.
void MockTransport::advance(Clock::time_point now) {
    if (!room_)
        return;
    if (!botPresent_ && now >= botArrival_) {
        botPresent_ = true;
        publishRoom();
        if (guestReady_)
            startMatch(botArrival_);
    }
    if (game_.id.empty())
        return;
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_).count();
    while ((game_.tick + 1) * tickMs <= elapsed && (game_.tick + 1) * tickMs < roundMs)
        step();
    if (elapsed >= roundMs)
        finish(true);
}

// Обе цели считаются по состоянию в начале тика. Иначе результат столкновения
// зависел бы от того, чей ход обработан первым.
void MockTransport::step() {
    const auto old = game_.players;
    std::array<Point, 2> next;
    // Бот ходит по нижнему или верхнему краю в зависимости от своего старта.
    const bool left = ((game_.tick / 12) % 2 == 0) == hosting_;
    for (int i = 0; i < 2; ++i) {
        const bool toLeft = room_ == watchRoom && i == 0 ? !left : left;
        next[i] = target(old[i], old[i].id == guestId ? direction_ : (toLeft ? "left" : "right"));
    }

    int changed = 0;
    std::ostringstream cells;
    for (int i = 0; i < 2; ++i) {
        auto [x, y] = next[i];
        if (next[0] == next[1] || (x == old[1 - i].x && y == old[1 - i].y) ||
            (x == old[i].x && y == old[i].y))
            continue;
        auto& p = game_.players[i];
        p.x = x;
        p.y = y;
        // Цвет хранится как 1 или 2, а индексы игроков начинаются с нуля.
        // При перекраске снимаем очко с прошлого владельца и начисляем новому.
        auto& owner = game_.cells[y * boardWidth + x];
        if (owner == i + 1)
            continue;
        if (owner != 0)
            --game_.players[owner - 1].score;
        ++p.score;
        owner = i + 1;
        ++changed;
        cells << ' ' << x << ' ' << y << ' ' << owner;
    }
    ++game_.tick;
    game_.remainingMs = roundMs - game_.tick * tickMs;
    std::ostringstream out;
    out << "MATCH_DELTA " << room_ << ' ' << game_.id << ' ' << game_.tick << ' ' << game_.remainingMs << ' '
        << changed << cells.str();
    writePlayers(out);
    replies_.push_back(out.str());
}

// Прерванный раунд и демонстрация зрителя не попадают в локальный рейтинг.
// Результаты заглушки существуют только в памяти этого экземпляра.
void MockTransport::finish(bool timeout) {
    const auto& a = game_.players[0];
    const auto& b = game_.players[1];
    const int winner = timeout && a.score != b.score ? (a.score > b.score ? a.id : b.id) : 0;
    std::ostringstream out;
    out << "MATCH_RESULT " << room_ << ' ' << game_.id << ' ' << game_.tick
        << (timeout ? " timeout " : " leave ") << winner << ' ' << int(timeout && room_ != watchRoom);
    writePlayers(out);
    replies_.push_back(out.str());
    if (timeout && room_ != watchRoom) {
        const auto when = utcNow();
        for (const auto& p : game_.players)
            scores_.push_back({p.name, p.score, game_.id, when});
        std::stable_sort(scores_.begin(), scores_.end(), [](const Score& a, const Score& b) {
            if (a.points != b.points)
                return a.points > b.points;
            return a.achievedAt < b.achievedAt;
        });
        if (scores_.size() > 10)
            scores_.resize(10);
    }
    if (room_ == waitingRoom_)
        waitingRoom_ = nextRoom_++;
    room_ = 0;
    game_ = {};
}

void MockTransport::publishScores() {
    std::ostringstream out;
    out << "TOP_SCORES_RESULT " << scores_.size();
    for (const auto& s : scores_)
        out << ' ' << std::quoted(s.name) << ' ' << s.points << ' ' << s.matchId << ' '
            << std::quoted(s.achievedAt);
    replies_.push_back(out.str());
}

} // namespace client
