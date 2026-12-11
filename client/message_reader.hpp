#pragma once

#include <charconv>
#include <climits>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>

namespace client {

inline void requireField(bool valid) {
    if (!valid)
        throw std::invalid_argument("Некорректное сообщение протокола v1.");
}

// Поля извлекаются по одному. end() отклоняет лишний хвост кадра.
class MessageReader {
public:
    explicit MessageReader(const std::string& body) : input_(body) {}

    std::string word() {
        std::string token;
        requireField(bool(input_ >> token));
        return token;
    }

    std::string text() {
        std::string value;
        requireField(bool(input_ >> std::quoted(value)));
        return value;
    }

    std::string name() {
        auto value = text();
        requireField(!value.empty() && value.size() <= 24);
        return value;
    }

    int number(int low = 0, int high = INT_MAX) {
        const auto token = word();
        int n = 0;
        const char* end = token.data() + token.size();
        const auto parsed = std::from_chars(token.data(), end, n);
        requireField(token.front() >= '0' && token.front() <= '9' && parsed.ec == std::errc{} &&
                     parsed.ptr == end && n >= low && n <= high);
        return n;
    }

    std::string matchId() {
        const auto id = word();
        requireField(id.size() <= 32 && id.find_first_not_of("0123456789") == std::string::npos);
        return id;
    }

    void end() { requireField((input_ >> std::ws).eof()); }

private:
    std::istringstream input_;
};

} // namespace client
