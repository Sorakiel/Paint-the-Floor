#pragma once
#include "game.hpp"
#include <algorithm>
#include <array>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace storage {
using namespace std;

struct Score {
    string name;
    int score;
    string match_id, achieved_at;
};

// Одна строка файла содержит ID, время и результаты обоих игроков.
class Scores {
    struct Result {
        string id, time;
        array<string, 2> names;
        array<int, 2> points;
    };
    string path_;
    vector<Result> matches_;
    int next_id_ = 1;
    map<string, set<string>> awards_;
    function<string()> read_;
    function<void(const string &)> write_;
    void append(const string &text) {
        // Для зашифрованной базы дописываем строку к содержимому в памяти
        // и сохраняем новый снимок целиком.
        if (write_) {
            write_(read_() + text);
            return;
        }
        ofstream output(path_, ios::app);
        output << text;
        output.close();
        if (!output) throw runtime_error("Cannot write scores file");
    }

  public:
    explicit Scores(const string &path, function<string()> read = {},
                    function<void(const string &)> write = {})
        : path_(path), read_(std::move(read)), write_(std::move(write)) {
        if (!read_ && !filesystem::exists(path_)) return;
        ifstream file;
        string data;
        if (read_)
            data = read_();
        else {
            file.open(path_);
            if (!file) throw runtime_error("Cannot open scores file");
            data.assign(istreambuf_iterator<char>(file), {});
        }
        istringstream input(data);
        if (!input) throw runtime_error("Cannot read scores file: " + path_);
        string line;
        while (getline(input, line)) {
            istringstream row(line);
            Result result;
            // Достижения и результаты хранятся вместе. Строки AWARD разбираем
            // отдельно, чтобы они не попадали в таблицу очков.
            if (line.rfind("AWARD ", 0) == 0) {
                string type, player, name;
                row >> type >> quoted(player) >> quoted(name) >> ws;
                if (!row.eof() || player.empty() || name.empty())
                    throw runtime_error("Invalid award");
                awards_[player].insert(name);
                continue;
            }
            row >> result.id >> quoted(result.time) >> quoted(result.names[0]) >>
                result.points[0] >> quoted(result.names[1]) >> result.points[1];
            if (!row) throw runtime_error("Invalid scores file: " + path_);

            row >> ws;
            if (!row.eof()) throw runtime_error("Invalid scores file: " + path_);
            size_t end = 0;
            int id = stoi(result.id, &end);
            if (end != result.id.size() || id < 1 || id == 2147483647)
                throw runtime_error("Invalid match ID in scores file");
            // Матчи могут завершиться в другом порядке, чем начались. После запуска
            // продолжаем нумерацию с числа, следующего за наибольшим сохранённым ID.
            next_id_ = max(next_id_, id + 1);
            matches_.push_back(result);
        }
        if (!input.eof()) throw runtime_error("Error reading scores file: " + path_);
    }

    vector<string> awards(const string &player) const {
        auto it = awards_.find(player);
        if (it == awards_.end()) return {};
        return {it->second.begin(), it->second.end()};
    }
    bool award(const string &player, const string &name) {
        if (awards_[player].count(name)) return false;
        ostringstream out;
        out << "AWARD " << quoted(player) << ' ' << quoted(name) << '\n';
        append(out.str());
        awards_[player].insert(name);
        return true;
    }
    string allocate_match() { return to_string(next_id_++); }

    void save(const game::Match &match) {
        // Повторная обработка финала не добавляет тот же матч ещё раз.
        for (const auto &saved : matches_)
            if (saved.id == match.id) return;
        time_t now = time(nullptr);
        ostringstream timestamp;
        timestamp << put_time(gmtime(&now), "%Y-%m-%dT%H:%M:%SZ");
        Result result{match.id,
                      timestamp.str(),
                      {match.players[0].name, match.players[1].name},
                      {match.players[0].score, match.players[1].score}};
        ostringstream output;
        output << result.id << ' ' << quoted(result.time);
        for (int i = 0; i < 2; ++i)
            output << ' ' << quoted(result.names[i]) << ' ' << result.points[i];
        output << '\n';
        append(output.str());
        matches_.push_back(result);
    }

    vector<Score> top() const {
        vector<Score> scores;
        // В рейтинг попадают результаты обоих участников каждого матча.
        // Один игрок может занять несколько мест в первой десятке.
        for (const auto &match : matches_)
            for (int i = 0; i < 2; ++i)
                scores.push_back({match.names[i], match.points[i], match.id, match.time});
        // При равном счёте раньше достигнутый результат идёт выше.
        stable_sort(scores.begin(), scores.end(),
                    [](const Score &first_score, const Score &second_score) {
                        if (first_score.score != second_score.score)
                            return first_score.score > second_score.score;
                        return first_score.achieved_at < second_score.achieved_at;
                    });
        if (scores.size() > 10) scores.resize(10);
        return scores;
    }
};
} // namespace storage
