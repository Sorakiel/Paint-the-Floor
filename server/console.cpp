#include "protocol.hpp"
#include "socket.hpp"
#include <atomic>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <thread>

using namespace std;

namespace {
const char *help = "hello NAME | rooms | create | join ID | ready | unready | leave\n"
                   "up | down | left | right | stop | sync | top | quit | protocol message\n";
// Консоль переводит короткие команды в сообщения протокола.
string command(const string &line, int &seq) {
    istringstream in(line);
    string cmd;
    in >> cmd;
    if (cmd == "hello") {
        string name;
        getline(in >> ws, name);
        ostringstream out;
        out << "HELLO 1 " << quoted(name);
        return out.str();
    }
    if (cmd == "rooms")
        return "LIST_ROOMS";
    if (cmd == "create")
        return "CREATE_ROOM";
    if (cmd == "join") {
        string room;
        getline(in >> ws, room);
        return "JOIN_ROOM " + room;
    }
    if (cmd == "ready")
        return "READY 1";
    if (cmd == "unready")
        return "READY 0";
    if (cmd == "leave")
        return "LEAVE_ROOM";
    if (cmd == "top")
        return "TOP_SCORES";
    if (cmd == "sync")
        return "SYNC";
    // Каждая смена направления, включая остановку, получает новый номер.
    // Сервер удерживает последнее направление между тиками.
    if (cmd == "up" || cmd == "down" || cmd == "left" || cmd == "right" || cmd == "stop")
        return "INPUT " + to_string(++seq) + " " + cmd;
    // Заглавные имена позволяют отправить сообщение протокола напрямую.
    return line;
}
// Даже блокирующий send может передать только часть кадра.
void send_all(SOCKET socket, const string &bytes) {
    size_t offset = 0;
    while (offset < bytes.size()) {
        int count = send(socket, bytes.data() + offset, static_cast<int>(bytes.size() - offset), 0);
        if (count < 0 && WSAGetLastError() == WSAEINTR)
            continue;
        if (count <= 0)
            throw net::failure("send");
        offset += static_cast<size_t>(count);
    }
}
}
int main(int argc, char *argv[]) {
    if (argc > 3) {
        cerr << "Usage: paint_console [host] [port]\n";
        return 2;
    }
    try {
        net::Runtime runtime;
        auto socket =
            net::open_tcp(argc > 1 ? argv[1] : "127.0.0.1", argc > 2 ? argv[2] : "54000", false);
        try {
            atomic<bool> connected{true};
            // Ответы сервера выводятся, даже пока пользователь набирает команду.
            thread receiver([&] {
                try {
                    wire::Decoder decoder;
                    char buffer[8192];
                    while (connected) {
                        int count = recv(socket, buffer, sizeof(buffer), 0);
                        if (count < 0 && WSAGetLastError() == WSAEINTR)
                            continue;
                        if (count <= 0)
                            break;
                        decoder.append(buffer, static_cast<size_t>(count));
                        string value;
                        while (decoder.next(value))
                            cout << value << endl;
                    }
                } catch (const exception &e) {
                    cerr << e.what() << '\n';
                }
                connected = false;
                cerr << "Disconnected. Press Enter to close the console.\n";
            });
            cout << help;
            string line;
            int seq = 0;
            while (connected && getline(cin, line)) {
                if (line == "quit")
                    break;
                if (line.empty() || !connected)
                    continue;
                if (line == "help") {
                    cout << help;
                    continue;
                }
                try {
                    send_all(socket, wire::frame(command(line, seq)));
                } catch (const exception &e) {
                    cerr << e.what() << '\n';
                }
            }
            connected = false;
            // Прерываем ожидание в recv, чтобы поток чтения мог завершиться,
            // даже если сервер больше ничего не пришлёт.
            shutdown(socket, SD_BOTH);
            receiver.join();
        } catch (...) {
            closesocket(socket);
            throw;
        }
        closesocket(socket);
        return 0;
    } catch (const exception &e) {
        cerr << e.what() << '\n';
        return 1;
    }
}
