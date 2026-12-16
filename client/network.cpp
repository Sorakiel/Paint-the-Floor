#include "network.hpp"
#include "tls.hpp"
#include "datagrams.hpp"
#include "../server/protocol.hpp"

#include <chrono>
#include <future>
#include <thread>

namespace client {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

void release(SOCKET& s) {
    if (s != INVALID_SOCKET)
        closesocket(s);
    s = INVALID_SOCKET;
}

// DNS может ждать сетевого ответа. Функция получает копию адреса и возвращает
// готовую структуру IPv4 по значению, поэтому не зависит от времени жизни окна.
sockaddr_in resolve(Endpoint endpoint) {
    net::Runtime runtime;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    if (getaddrinfo(endpoint.host.c_str(), std::to_string(endpoint.port).c_str(), &hints, &addresses))
        throw std::runtime_error("Не удалось определить адрес сервера.");
    auto addr = *reinterpret_cast<sockaddr_in*>(addresses->ai_addr);
    freeaddrinfo(addresses);
    return addr;
}

// Неблокирующий сокет может временно не принять данные. Возвращаем 0 для повтора
// на следующем опросе. Нулевой результат самого recv означает закрытие соединения.
int checked(int result) {
    if (result > 0)
        return result;
    if (result < 0) {
        const int error = WSAGetLastError();
        if (error == WSAEWOULDBLOCK || error == WSAEINTR)
            return 0;
    }
    throw std::runtime_error("Соединение с сервером потеряно.");
}
} // namespace

// connected означает завершение TCP connect, ready учитывает также TLS,
// а greeted отмечает получение первого кадра. Смысл ответа проверяет Session.
struct Network::Link {
    net::Runtime runtime;
    SOCKET tcp = INVALID_SOCKET;
    sockaddr_in peer{};
    std::future<sockaddr_in> address;
    std::unique_ptr<Tls> tls;
    bool connected = false, ready = false, greeted = false;
    Datagrams udp;
    wire::Decoder input;
    wire::Outbox output;
    Clock::time_point deadline = Clock::now() + 10s, frameDeadline{};

    explicit Link(const Endpoint& endpoint, bool secure) {
        if (secure) {
            tls = std::make_unique<Tls>();
            tls->setup(tcp, endpoint.host);
        }
        // Отмена и повторное подключение не ждут системного DNS.
        // Фоновая задача передаёт адрес или исключение через future. При отмене входа
        // можно уничтожить Link, поскольку поток не обращается к его полям.
        std::packaged_task<sockaddr_in(Endpoint)> lookup(resolve);
        address = lookup.get_future();
        std::thread(std::move(lookup), endpoint).detach();
    }

    ~Link() { release(tcp); }

    // Каждый вызов делает доступную сейчас часть работы. Сначала ждём DNS,
    // затем запускаем connect один раз и проверяем его завершение без ожидания.
    bool connectStep() {
        if (tcp == INVALID_SOCKET) {
            if (address.wait_for(0s) != std::future_status::ready)
                return false;
            peer = address.get();
            tcp = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (tcp == INVALID_SOCKET)
                throw net::failure("socket");
            net::nonblocking(tcp);
            connected = ::connect(tcp, reinterpret_cast<sockaddr*>(&peer), sizeof(peer)) == 0;
            if (!connected) {
                int code = WSAGetLastError();
                if (code != WSAEWOULDBLOCK && code != WSAEINPROGRESS)
                    throw std::runtime_error("Не удалось подключиться к серверу.");
                return false;
            }
        }
        // Готовность сокета к записи сама по себе не подтверждает успех подключения.
        // Проверяем набор ошибок и код SO_ERROR, прежде чем начинать TLS.
        if (!connected) {
            fd_set writes, errors;
            FD_ZERO(&writes);
            FD_ZERO(&errors);
            FD_SET(tcp, &writes);
            FD_SET(tcp, &errors);
            timeval timeout{};
            int count = select(0, nullptr, &writes, &errors, &timeout);
            if (!count)
                return false;
            int error = 0;
            int length = sizeof(error);
            if (count < 0 || FD_ISSET(tcp, &errors) ||
                getsockopt(tcp, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) || error)
                throw std::runtime_error("Сервер недоступен. Проверьте адрес и порт.");
            connected = true;
        }
        return !tls || tls->handshake();
    }

    void queue(const std::string& body) {
        if (!output.push(body))
            throw std::runtime_error("Очередь отправки переполнена.");
    }

    std::optional<std::string> readFrame() {
        const auto now = Clock::now();
        // Первый таймер ограничивает ожидание ответа при входе. Второй не даёт
        // бесконечно ждать недостающие байты уже начатого кадра.
        if ((!greeted && now >= deadline) || (input.pending() && now >= frameDeadline))
            throw std::runtime_error("Время ожидания ответа сервера истекло.");
        if (!ready) {
            ready = connectStep();
            if (!ready)
                return {};
        }
        // Один send может передать лишь часть буфера. Удаляем ровно n отправленных байт,
        // оставляя хвост в очереди. Ограничиваем число записей за один опрос.
        for (int i = 0; i < 16 && !output.empty(); ++i) {
            const int len = static_cast<int>(output.size());
            const int n = tls ? tls->write(output.data(), len) : checked(::send(tcp, output.data(), len, 0));
            if (!n)
                break;
            output.consume(n);
        }
        // TCP передаёт поток байтов. Сначала пробуем извлечь кадр, оставшийся с прошлого
        // чтения. Если данных мало, дополняем декодер и сохраняем незавершённый кадр.
        std::string body;
        if (!input.next(body)) {
            char buffer[8192];
            int n = tls ? tls->read(buffer, sizeof(buffer)) : checked(::recv(tcp, buffer, sizeof(buffer), 0));
            if (!n)
                return {};
            if (!input.pending())
                frameDeadline = now + 10s;
            input.append(buffer, n);
            if (!input.next(body))
                return {};
        }
        frameDeadline = now + 10s;
        greeted = true;
        return body;
    }
};

Network::Network() = default;
Network::~Network() = default;
void Network::start(const Endpoint& endpoint, bool secure) {
    close();
    link_ = std::make_unique<Link>(endpoint, secure);
}
void Network::open(const Endpoint& endpoint) {
    start(endpoint, false);
}
void Network::openSecure(const Endpoint& endpoint) {
    start(endpoint, true);
}
void Network::close() {
    link_.reset();
}
// Только INPUT может пойти по UDP. Команды лобби, запросы снимков и управление
// транспортом остаются в упорядоченной очереди TCP.
void Network::send(const std::string& body) {
    if (!link_)
        throw std::runtime_error("Нет соединения.");
    if (body.rfind("INPUT ", 0) == 0 && link_->udp.sendInput(body, link_->output))
        return;
    link_->queue(body);
}
// Сначала читаем TCP, где могут прийти снимок или итог игры. При отсутствии
// готового кадра обслуживаем датаграммы, повторы ввода и таймеры UDP.
std::optional<std::string> Network::poll() {
    if (!link_)
        return {};
    if (auto frame = link_->readFrame())
        return frame;
    return link_->udp.poll(link_->output);
}
void Network::offerUdp(int port, const std::string& token) {
    link_->udp.bindSession(link_->peer, port, token, link_->output);
}
void Network::endMatch() {
    link_->udp.reset();
}
bool Network::needsSnapshot() {
    return link_ && link_->udp.needsSnapshot();
}
void Network::acceptedTick() {
    link_->udp.acceptedTick();
}

std::string Network::status() const {
    if (!link_)
        return "Сетевая игра";
    if (!link_->greeted)
        return "Подключение…";
    std::string name = link_->tls ? "TCP · TLS" : "TCP";
    if (link_->udp.active())
        name += " + UDP";
    if (link_->udp.failed())
        name += " · UDP недоступен";
    return name;
}
} // namespace client
