#pragma once

#include <charconv>
#include <climits>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>

namespace client {

// Одно неверное обязательное поле делает всё сообщение непригодным.
// Исключение поднимается до обработчика ошибок сеанса.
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

    // Оператор quoted разбирает экранирование внутри строк. Это позволяет
    // прочитать имя с пробелами как одно поле, сохранив границы соседних полей.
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

    // Вызывающий код задаёт смысл диапазона. Для координаты x это 0…19,
    // а для цвета клетки допустимы только 0, 1 и 2.
    int number(int low = 0, int high = INT_MAX) {
        const auto token = word();
        int n = 0;
        const char* end = token.data() + token.size();
        const auto parsed = std::from_chars(token.data(), end, n);
        requireField(token.front() >= '0' && token.front() <= '9' && parsed.ec == std::errc{} &&
                     parsed.ptr == end && n >= low && n <= high);
        return n;
    }

    // Номер матча нужен для сравнения на равенство. Храним цифры строкой,
    // чтобы большой идентификатор сервера не переполнил клиентский int.
    std::string matchId() {
        const auto id = word();
        requireField(id.size() <= 32 && id.find_first_not_of("0123456789") == std::string::npos);
        return id;
    }

    // После последнего поля разрешены только пробельные символы.
    void end() { requireField((input_ >> std::ws).eof()); }

private:
    std::istringstream input_;
};

} // namespace client
