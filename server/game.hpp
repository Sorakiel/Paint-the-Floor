#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace game {

using namespace std;

using Clock = chrono::steady_clock;
// Изменённая клетка для дельты карты.
struct Cell {
    int x, y, color;
};

// Направление удерживается до следующего INPUT; seq отсекает повторный ввод.
struct Player {
    int id;
    string name;
    int x, y, score = 0;
    string direction = "stop";
    int seq = -1;
    int repaints = 0;
};

class Match {
  public:
    static constexpr int width = 20, height = 15, tick_ms = 100;
    string id;
    array<Player, 2> players;
    // Клетка (x, y) имеет индекс y * width + x. 0 — нейтральная, 1 и 2 — цвета игроков.
    array<int, width * height> board{};
    int tick = 0;
    int duration_ms;
    Clock::time_point started, next_tick;

    Match(const string &match_id, int first_player_id, const string &first_player_name,
          int second_player_id, const string &second_player_name, Clock::time_point now,
          int duration = 60000)
        : id(match_id), players{{{first_player_id, first_player_name, 0, 0},
                                 {second_player_id, second_player_name, width - 1, height - 1}}},
          duration_ms(duration), started(now), next_tick(now + chrono::milliseconds(tick_ms)) {}

    bool ended(Clock::time_point now) const {
        return now >= started + chrono::milliseconds(duration_ms);
    }
    int remaining(Clock::time_point now) const {
        const auto elapsed = chrono::duration_cast<chrono::milliseconds>(now - started).count();
        return static_cast<int>(max<int64_t>(0, duration_ms - elapsed));
    }
    // Порядок полей игрока одинаков во всех сообщениях о матче.
    void write_players(ostream &out) const {
        for (int i = 0; i < 2; ++i) {
            const auto &player = players[i];
            out << ' ' << player.id << ' ' << quoted(player.name) << ' ' << i + 1 << ' ' << player.x
                << ' ' << player.y << ' ' << player.score;
        }
    }
    // При старте и повторной синхронизации передаём поле целиком.
    // Цвет занимает одну цифру, поэтому между клетками нет разделителей.
    string snapshot(int room, const char *type, Clock::time_point now) const {
        ostringstream out;
        out << type << ' ' << room << ' ' << id << ' ' << tick << ' ' << remaining(now) << ' '
            << width << ' ' << height << ' ' << tick_ms << ' ';
        for (int color : board)
            out << color;
        write_players(out);
        return out.str();
    }
    void input(int player_id, int seq, const string &direction) {
        for (auto &player : players)
            if (player.id == player_id && seq > player.seq) {
                player.seq = seq;
                player.direction = direction;
            }
    }
    // Один общий тик: сначала намерения обоих игроков, затем столкновения и перекраска.
    vector<Cell> step() {
        array<pair<int, int>, 2> target;
        for (int i = 0; i < 2; ++i) {
            auto &player = players[i];
            int x = player.x, y = player.y;
            if (player.direction == "up") --y;
            if (player.direction == "down") ++y;
            if (player.direction == "left") --x;
            if (player.direction == "right") ++x;
            // Если шаг выводит игрока за границу, его целью остаётся текущая клетка.
            if (x < 0 || x >= width || y < 0 || y >= height) {
                x = player.x;
                y = player.y;
            }
            target[i] = {x, y};
        }
        // Проверяем занятость до перемещения: нельзя обменяться местами или войти
        // в клетку соперника, даже если он собирается её покинуть.
        array<bool, 2> blocked{};
        for (int i = 0; i < 2; ++i) {
            const auto &opponent = players[1 - i];
            blocked[i] = target[0] == target[1] || target[i] == make_pair(opponent.x, opponent.y);
        }
        vector<Cell> cells;
        for (int i = 0; i < 2; ++i) {
            auto &player = players[i];
            if (blocked[i] || target[i] == make_pair(player.x, player.y)) continue;
            player.x = target[i].first;
            player.y = target[i].second;
            int &color = board[player.y * width + player.x];
            if (color == i + 1) continue;
            // При захвате чужой клетки переносим одно очко от прежнего владельца.
            if (color != 0) {
                --players[color - 1].score;
                ++player.repaints;
            }
            color = i + 1;
            ++player.score;
            cells.push_back({player.x, player.y, color});
        }
        ++tick;
        // Прибавляем интервал к запланированному времени тика. Если сервер
        // задержался, он сможет выполнить несколько шагов подряд без сдвига таймера.
        next_tick += chrono::milliseconds(tick_ms);
        return cells;
    }
    string delta(int room, const vector<Cell> &cells) const {
        ostringstream out;
        // После step значение next_tick уже указывает на следующий шаг.
        // Остаток времени в дельте относится к только что выполненному шагу.
        auto at = next_tick - chrono::milliseconds(tick_ms);
        out << "MATCH_DELTA " << room << ' ' << id << ' ' << tick << ' ' << remaining(at) << ' '
            << cells.size();
        for (const auto &cell : cells)
            out << ' ' << cell.x << ' ' << cell.y << ' ' << cell.color;
        // Даже при пустом списке клеток игрок мог пройти по своему цвету.
        // Координаты обоих игроков передаём на каждом тике.
        write_players(out);
        return out.str();
    }
    // Победитель определяется только в завершённом по таймеру матче.
    string result(int room, const string &reason) const {
        int winner = 0;
        if (reason == "timeout" && players[0].score != players[1].score)
            winner = players[players[0].score > players[1].score ? 0 : 1].id;
        ostringstream out;
        out << "MATCH_RESULT " << room << ' ' << id << ' ' << tick << ' ' << reason << ' ' << winner
            << ' ' << (reason == "timeout");
        write_players(out);
        return out.str();
    }
};
} // namespace game
