#include "connection.hpp"

#include <algorithm>
#include <charconv>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace client {
namespace {

bool validNickname(const std::string& name) {
    return !name.empty() && name.size() <= 24 &&
           std::none_of(name.begin(), name.end(), [](unsigned char ch) {
               return ch < 32 || ch == 127;
           });
}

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

std::string makeHello(const std::string& nickname) {
    if (!validNickname(nickname))
        throw std::invalid_argument("Ник должен занимать от 1 до 24 байт UTF-8.");
    std::ostringstream message;
    message << "HELLO 1 " << std::quoted(nickname);
    return message.str();
}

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

void MockTransport::open(const Endpoint&) {
    close();
    connected_ = true;
}

void MockTransport::send(const std::string& body) {
    if (!connected_) throw std::runtime_error("Соединение закрыто.");
    if (reply_) throw std::logic_error("Previous mock reply is still pending");

    std::istringstream input(body);
    std::string type, version, nickname;
    if (!(input >> type >> version >> std::quoted(nickname)) || !(input >> std::ws).eof() ||
        type != "HELLO" || !validNickname(nickname))
        reply_ = R"(ERROR BAD_REQUEST "Expected HELLO 1 name")";
    else if (greeted_)
        reply_ = R"(ERROR BAD_STATE "HELLO already received")";
    else if (version != "1")
        reply_ = R"(ERROR VERSION "Expected version 1")";
    else {
        greeted_ = true;
        reply_ = "WELCOME 1 1";
    }
}

std::optional<std::string> MockTransport::poll() {
    return std::exchange(reply_, std::nullopt);
}

void MockTransport::close() {
    connected_ = false;
    greeted_ = false;
    reply_.reset();
}

} // namespace client
