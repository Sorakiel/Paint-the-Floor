#pragma once
#include "game.hpp"
#include <algorithm>
#include <array>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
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

  public:
    explicit Scores(const string &path) : path_(path) {
        if (!filesystem::exists(path_))
            return;
        ifstream input(path_);
        if (!input)
            throw runtime_error("Cannot read scores file: " + path_);
        string line;
        while (getline(input, line)) {
            istringstream row(line);
            Result result;
            row >> result.id >> quoted(result.time) >> quoted(result.names[0]) >>
                result.points[0] >> quoted(result.names[1]) >> result.points[1];
            if (!row)
                throw runtime_error("Invalid scores file: " + path_);

            row >> ws;
            if (!row.eof())
                throw runtime_error("Invalid scores file: " + path_);
            size_t end = 0;
            int id = stoi(result.id, &end);
            if (end != result.id.size() || id < 1 || id == 2147483647)
                throw runtime_error("Invalid match ID in scores file");
            next_id_ = max(next_id_, id + 1);
            matches_.push_back(result);
        }
        if (!input.eof())
            throw runtime_error("Error reading scores file: " + path_);
    }

    string allocate_match() {
        return to_string(next_id_++);
    }

    void save(const game::Match &match) {
        // Повторная обработка финала не добавляет тот же матч ещё раз.
        for (const auto &saved : matches_)
            if (saved.id == match.id)
                return;
        time_t now = time(nullptr);
        ostringstream timestamp;
        timestamp << put_time(gmtime(&now), "%Y-%match-%dT%H:%M:%SZ");
        Result result{match.id,
                      timestamp.str(),
                      {match.players[0].name, match.players[1].name},
                      {match.players[0].score, match.players[1].score}};
        ofstream output(path_, ios::app);
        output << result.id << ' ' << quoted(result.time);
        for (int i = 0; i < 2; ++i)
            output << ' ' << quoted(result.names[i]) << ' ' << result.points[i];
        output << '\n';
        output.close();
        if (!output)
            throw runtime_error("Cannot write scores file: " + path_);
        matches_.push_back(result);
    }

    vector<Score> top() const {
        vector<Score> scores;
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
        if (scores.size() > 10)
            scores.resize(10);
        return scores;
    }
};
}
