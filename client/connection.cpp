#include "connection.hpp"

#include <algorithm>
#include <charconv>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace client {
namespace {

// Лимит протокола задан в байтах UTF-8. Кириллическая буква может занимать
// несколько байтов, поэтому длина строки здесь отличается от длины в поле SFML.
bool validNickname(const std::string& name) {
    return !name.empty() && name.size() <= 24 &&
           std::none_of(name.begin(), name.end(), [](unsigned char ch) {
               return ch < 32 || ch == 127;
           });
}

// Проверяем и код ошибки, и позицию конца разбора. Например, у «54000abc»
// числовое начало корректно, но целиком такая строка портом быть не может.
bool decimal(const std::string& text, int& value) {
    if (text.empty() || text.front() < '0' || text.front() > '9') return false;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

} // namespace

Endpoint parseEndpoint(const std::string& host, const std::string& port) {
    if (host.empty() || host.size() > 253 ||
        std::any_of(host.begin(), host.end(), [](unsigned char ch) { return ch <= 32 || ch == 127; }))
        throw std::invalid_argument("Введите адрес сервера без пробелов.");
    int number = 0;
    if (!decimal(port, number) || number < 1 || number > 65535)
        throw std::invalid_argument("Порт должен быть числом от 1 до 65535.");
    return {host, static_cast<std::uint16_t>(number)};
}

// quoted сохраняет пробелы в нике и экранирует кавычки и обратные косые черты.
// Единица после HELLO обозначает версию протокола.
std::string makeHello(const std::string& nickname) {
    if (!validNickname(nickname))
        throw std::invalid_argument("Ник должен занимать от 1 до 24 байт UTF-8.");
    std::ostringstream message;
    message << "HELLO 1 " << std::quoted(nickname);
    return message.str();
}

// Первый ответ определяет исход подключения. Сохранять ID игрока можно только
// после проверки версии, формата ID и отсутствия лишних полей.
int readWelcome(const std::string& body) {
    std::istringstream input(body);
    std::string type, version, playerId;
    input >> type;
    if (type == "ERROR") {
        std::string code, explanation;
        if (input >> code >> std::quoted(explanation))
            throw std::runtime_error(code + ": " + explanation);
    }
    int id = 0;
    if (type != "WELCOME" || !(input >> version >> playerId) || !(input >> std::ws).eof() ||
        version != "1" || !decimal(playerId, id) || id == 0)
        throw std::runtime_error("Некорректный ответ на подключение.");
    return id;
}

} // namespace client
