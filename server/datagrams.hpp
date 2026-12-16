#pragma once
#include "socket.hpp"
#include <functional>
#include <iomanip>
#include <map>
#include <sodium.h>
#include <sstream>

namespace net {
using namespace std;
// UDP-токен относится к одному матчу и одному TCP-соединению.
class Datagrams {
    struct Link {
        string token;
        sockaddr_in address{};
        unsigned long ip = 0;
        bool bound = false, active = false;
    };
    SOCKET socket_ = INVALID_SOCKET;
    map<int, Link> links_;
    int port_;
    void send_packet(const Link &link, const string &body) {
        string packet = "UDP " + link.token + " " + body;
        sendto(socket_, packet.data(), int(packet.size()), 0,
               reinterpret_cast<const sockaddr *>(&link.address), sizeof(link.address));
    }

  public:
    Datagrams(const char *address, const char *port) : port_(stoi(port)) {
        socket_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (socket_ == INVALID_SOCKET) throw failure("UDP socket");
        sockaddr_in bind_address{};
        bind_address.sin_family = AF_INET;
        bind_address.sin_port = htons(static_cast<unsigned short>(port_));
        if (inet_pton(AF_INET, address, &bind_address.sin_addr) != 1 ||
            ::bind(socket_, reinterpret_cast<sockaddr *>(&bind_address), sizeof(bind_address))) {
            closesocket(socket_);
            throw failure("UDP bind");
        }
        nonblocking(socket_);
    }
    ~Datagrams() { closesocket(socket_); }
    void remove(int id) { links_.erase(id); }
    // Берём номер комнаты и ID матча из MATCH_START. Для каждого игрока
    // создаём свой токен, даже если оба подключились с одного IP.
    string offer(int id, SOCKET tcp, const string &start) {
        istringstream input(start);
        string type, match;
        int room;
        input >> type >> room >> match;
        Link link;
        unsigned char bytes[16];
        char token[33];
        randombytes_buf(bytes, sizeof(bytes));
        sodium_bin2hex(token, sizeof(token), bytes, sizeof(bytes));
        link.token = token;
        sockaddr_in peer{};
        AddressLength size = sizeof(peer);
        if (getpeername(tcp, reinterpret_cast<sockaddr *>(&peer), &size))
            throw failure("getpeername");
        link.ip = peer.sin_addr.s_addr;
        links_[id] = link;
        return "UDP_OFFER " + to_string(room) + " " + match + " " + to_string(port_) + " " + token;
    }
    bool command(int id, const string &body) {
        if (body != "UDP_ON" && body != "UDP_OFF") return false;
        if (body == "UDP_OFF") {
            remove(id);
            return true;
        }
        auto it = links_.find(id);
        // BIND запоминает адрес для ответов. Переводим дельты на UDP только
        // после того, как клиент получил READY и прислал UDP_ON по TCP.
        if (it != links_.end()) it->second.active = it->second.bound;
        return true;
    }
    bool delta(int id, const string &body) {
        auto it = links_.find(id);
        if (it == links_.end() || !it->second.active) return false;
        send_packet(it->second, body);
        return true;
    }
    void poll(const function<void(int, const string &)> &input) {
        // После 32 пакетов возвращаем управление общему циклу, чтобы успеть
        // обработать TCP-соединения и очередной игровой тик.
        for (int i = 0; i < 32; ++i) {
            char data[4096];
            sockaddr_in peer{};
            AddressLength size = sizeof(peer);
            int n = recvfrom(socket_, data, sizeof(data), 0, reinterpret_cast<sockaddr *>(&peer),
                             &size);
            if (n < 0) break;
            istringstream packet(string(data, n));
            string prefix, token, command;
            if (!(packet >> prefix >> token >> command) || prefix != "UDP") continue;
            for (auto &[id, link] : links_) {
                if (token != link.token || peer.sin_addr.s_addr != link.ip) continue;
                if (command == "BIND" && (packet >> ws).eof()) {
                    // Если READY потерялся, клиент может повторить BIND с того же порта.
                    // Первую привязку сохраняем до конца работы с этим токеном.
                    if (link.bound && (peer.sin_port != link.address.sin_port)) break;
                    link.address = peer;
                    link.bound = true;
                    send_packet(link, "READY");
                } else if (command == "INPUT" && link.bound &&
                           peer.sin_port == link.address.sin_port) {
                    string seq, direction, extra;
                    if (!(packet >> seq >> direction) || (packet >> extra) || seq.empty() ||
                        seq.find_first_not_of("0123456789") != string::npos || seq.size() > 9 ||
                        (direction != "up" && direction != "down" && direction != "left" &&
                         direction != "right" && direction != "stop"))
                        break;
                    // Повторный INPUT тоже получает ACK. По номеру seq игра сама определит,
                    // нужно ли менять направление или команда уже устарела.
                    input(id, "INPUT " + seq + " " + direction);
                    send_packet(link, "ACK " + seq);
                }
                break;
            }
        }
    }
};
} // namespace net
