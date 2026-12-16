#include "database.hpp"
#include "datagrams.hpp"
#include "lobby.hpp"
#include "socket.hpp"
#include "tls.hpp"
#include <csignal>
#include <iostream>
#include <map>

using namespace std;

namespace {
volatile sig_atomic_t running = 1;
void stop(int) { running = 0; }
// Данные одного подключения. Игровая сессия хранится отдельно в Lobby.
struct Peer {
    SOCKET socket;
    wire::Decoder input;
    wire::Outbox output;
    bool dead = false;
    unique_ptr<net::Tls> tls;
    int tls_write_size = 0;
    game::Clock::time_point accepted = game::Clock::now(), frame_started = accepted;
    explicit Peer(SOCKET handle) : socket(handle) {}
};
// Читаем доступные байты. Неполные сообщения остаются в буфере подключения.
void receive_data(Peer &peer, game::Clock::time_point now) {
    char buffer[8192];
    int size = peer.tls ? peer.tls->read(buffer, sizeof(buffer))
                        : recv(peer.socket, buffer, sizeof(buffer), 0);
    if (peer.tls && net::Tls::pending(size)) return;
    if (peer.tls && size < 0) {
        peer.dead = true;
        return;
    }
    if (size == 0)
        peer.dead = true;
    else if (size < 0) {
        int error = WSAGetLastError();
        if (error != WSAEWOULDBLOCK && error != WSAEINTR) peer.dead = true;
    } else {
        // Отсчитываем время с первого фрагмента. Если каждый байт продлевал бы срок,
        // клиент мог бы держать незаконченный кадр в буфере сколько угодно.
        if (!peer.input.pending()) peer.frame_started = now;
        try {
            peer.input.append(buffer, static_cast<size_t>(size));
        } catch (const exception &) {
            peer.dead = true;
        }
    }
}

// За один проход отправляем доступную часть очереди; остаток уйдёт позже.
void send_pending(Peer &peer) {
    // После WANT_READ или WANT_WRITE повторяем запись с тем же размером блока.
    // Сдвигаем очередь только после подтверждения от Mbed TLS.
    if (peer.tls && !peer.tls_write_size)
        peer.tls_write_size = min<int>(16384, int(peer.output.size()));
    int sent = peer.tls ? peer.tls->write(peer.output.data(), peer.tls_write_size)
                        : send(peer.socket, peer.output.data(), int(peer.output.size()), 0);
    if (peer.tls && net::Tls::pending(sent)) return;
    if (peer.tls && sent < 0) {
        peer.dead = true;
        return;
    }
    if (sent > 0) {
        peer.output.consume(static_cast<size_t>(sent));
        peer.tls_write_size = 0;
    } else {
        int error = WSAGetLastError();
        if (sent == 0 || (error != WSAEWOULDBLOCK && error != WSAEINTR)) peer.dead = true;
    }
}

int run(const char *port, const char *address, const string &scores_file, int duration) {
    net::Runtime runtime;
    storage::Database database(credentials::databaseKey(scores_file));
    storage::Accounts accounts(database, scores_file + ".accounts.db");
    storage::Scores scores(
        scores_file, [&] { return database.read(scores_file); },
        [&](const string &text) { database.write(scores_file, text); });
    net::TlsConfig tls_config;
    tls_config.setup(getenv("PAINT_TLS_CERT"), getenv("PAINT_TLS_KEY"));
    const char *tls_port = getenv("PAINT_TLS_PORT");
    auto tls_listener = net::open_tcp(address, tls_port ? tls_port : "54001", true);
    net::nonblocking(tls_listener);
    auto listener = net::open_tcp(address, port, true);
    net::Datagrams datagrams(address, port);
    map<int, Peer> peers;
    // Явно закрываем дескрипторы и при штатном выходе, и при исключении.
    auto close_sockets = [&] {
        for (auto &[id, peer] : peers)
            closesocket(peer.socket);
        closesocket(listener);
        if (tls_listener != INVALID_SOCKET) closesocket(tls_listener);
    };
    try {
        net::nonblocking(listener);
        int next_id = 1;
        auto send_message = [&](int player_id, const string &message) {
            auto it = peers.find(player_id);
            if (it == peers.end() || it->second.dead) return;
            // По UDP могут уйти только изменения карты. Пока клиент не включил UDP,
            // они попадают в ту же очередь TCP, что и остальные сообщения.
            if (message.rfind("MATCH_DELTA ", 0) == 0 &&
                datagrams.delta(player_id, message))
                return;
            if (!it->second.output.push(message)) it->second.dead = true;
            // Сначала клиент получает начальное поле и ID матча. Следом отправляем
            // параметры UDP, чтобы клиент мог связать их с этим матчем.
            if (message.rfind("MATCH_START ", 0) == 0) {
                if (!it->second.output.push(datagrams.offer(player_id, it->second.socket, message)))
                    it->second.dead = true;
            }
            if (message.rfind("MATCH_RESULT ", 0) == 0) datagrams.remove(player_id);
        };
        app::Lobby lobby(
            scores, send_message, duration,
            [&](const string &name, const string &password, bool signup) {
                return accounts.authenticate(name, password, signup);
            },
            [&](const string &name) { return accounts.exists(name); });
        signal(SIGINT, stop);
        signal(SIGTERM, stop);
        cout << "Listening on " << address << ':' << port << ", scores " << scores_file << endl;
        while (running) {
            fd_set reads, writes;
            FD_ZERO(&reads);
            FD_ZERO(&writes);
            FD_SET(listener, &reads);
            if (tls_listener != INVALID_SOCKET) FD_SET(tls_listener, &reads);
            for (auto &entry : peers) {
                auto &peer = entry.second;
                FD_SET(peer.socket, &reads);
                if (!peer.output.empty() || (peer.tls && !peer.tls->ready))
                    FD_SET(peer.socket, &writes);
            }
            timeval wait{0, 10000};
            // POSIX проверяет дескрипторы до FD_SETSIZE - 1, Winsock игнорирует границу.
            int result = select(FD_SETSIZE, &reads, &writes, nullptr, &wait);
            if (result < 0) {
                if (WSAGetLastError() == WSAEINTR) continue;
                throw net::failure("select");
            }
            auto now = game::Clock::now();
            // Сначала выполняем наступившие тики: новый ввод не должен менять прошлые шаги.
            lobby.tick(now);
            datagrams.poll([&](int id, const string &body) { lobby.message(id, body, now); });
            for (SOCKET acceptor : {listener, tls_listener}) {
                if (acceptor != INVALID_SOCKET && FD_ISSET(acceptor, &reads)) {
                    // Ограничиваем число подключений за проход, чтобы не задерживать игровые тики.
                    for (int i = 0; i < 8; ++i) {
                        SOCKET socket = accept(acceptor, nullptr, nullptr);
                        if (socket == INVALID_SOCKET) {
                            int error = WSAGetLastError();
                            if (error == WSAEWOULDBLOCK || error == WSAEINTR) break;
                            throw net::failure("accept");
                        }
                        if (!net::selectable(socket) || peers.size() >= FD_SETSIZE - 3) {
                            closesocket(socket);
                            continue;
                        }
                        int player_id = next_id++;
                        // После вставки дескриптор входит в общий список закрытия.
                        try {
                            peers.emplace(player_id, Peer(socket));
                        } catch (...) {
                            closesocket(socket);
                            throw;
                        }
                        net::nonblocking(socket);
                        if (acceptor == tls_listener) {
                            auto &peer = peers.at(player_id);
                            peer.tls = make_unique<net::Tls>();
                            peer.tls->setup(tls_config, peer.socket);
                        }
                        lobby.connect(player_id, acceptor == tls_listener);
                    }
                }
            }
            for (auto &entry : peers) {
                int player_id = entry.first;
                auto &peer = entry.second;
                if (peer.dead) continue;
                if ((!lobby.greeted(player_id) && now - peer.accepted > chrono::seconds(10)) ||
                    (peer.input.pending() && now - peer.frame_started > chrono::seconds(10))) {
                    peer.dead = true;
                    continue;
                }
                // Пока идёт согласование TLS, байты сокета обрабатывает Mbed TLS.
                // К разбору игровых команд переходим после завершения рукопожатия.
                if (peer.tls && !peer.tls->ready) {
                    try {
                        peer.tls->handshake();
                    } catch (const exception &) {
                        peer.dead = true;
                    }
                    if (peer.dead || !peer.tls->ready) continue;
                }
                // Повреждённый кадр отключает только его отправителя. Ошибка файла рейтинга
                // прерывает сервер.
                // В Mbed TLS могут оставаться данные от прошлого чтения, даже если
                // с момента вызова select в сокет ничего не поступило.
                if (FD_ISSET(peer.socket, &reads) || (peer.tls && peer.tls->buffered()))
                    receive_data(peer, now);
                // Ограничиваем число команд одного клиента за проход. Остаток буфера
                // разберём на следующем проходе, даже если новых данных не будет.
                for (int i = 0; i < 32 && !peer.dead; ++i) {
                    string message;
                    try {
                        if (!peer.input.next(message)) break;
                        peer.frame_started = now;
                    } catch (const exception &) {
                        peer.dead = true;
                        break;
                    }
                    if (!datagrams.command(player_id, message))
                        lobby.message(player_id, message, now);
                }
                if (!peer.dead && !peer.output.empty() && FD_ISSET(peer.socket, &writes))
                    send_pending(peer);
            }
            // Сообщение о разрыве может переполнить очередь второго игрока.
            // Повторяем обход, пока все отмеченные соединения не будут закрыты.
            bool changed;
            do {
                changed = false;
                for (auto it = peers.begin(); it != peers.end();) {
                    if (it->second.dead) {
                        datagrams.remove(it->first);
                        lobby.disconnect(it->first);
                        closesocket(it->second.socket);
                        it = peers.erase(it);
                        changed = true;
                    } else
                        ++it;
                }
            } while (changed);
        }
    } catch (...) {
        close_sockets();
        throw;
    }
    close_sockets();
    return 0;
}
} // namespace
int main(int argc, char *argv[]) {
    if (argc > 5) {
        cerr << "Usage: paint_server [port] [bind-address] [scores-file] [round-ms]\n";
        return 2;
    }
    try {
        int duration = 60000;
        if (argc > 4) {
            string value = argv[4];
            size_t end = 0;
            duration = stoi(value, &end);
            if (end != value.size() || duration < 200 || duration > 60000)
                throw runtime_error("round-ms must be 200..60000");
        }
        const char *port = argc > 1 ? argv[1] : "54000";
        const char *address = argc > 2 ? argv[2] : "0.0.0.0";
        const char *scores_file = argc > 3 ? argv[3] : "scores.db";
        return run(port, address, scores_file, duration);
    } catch (const exception &e) {
        cerr << e.what() << '\n';
        return 1;
    }
}
