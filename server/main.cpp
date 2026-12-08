#include "socket.hpp"
#include <iostream>
using namespace std;

int main(int argc, char *argv[]) {
    if (argc > 3) {
        cerr << "Usage: paint_server [port] [bind-address]\n";
        return 2;
    }
    const char *port = argc > 1 ? argv[1] : "54000";
    const char *address = argc > 2 ? argv[2] : "0.0.0.0";
    try {
        net::Runtime runtime;
        SOCKET listener = net::open_tcp(address, port, true);
        cout << "Listening on " << address << ':' << port << endl;
        try {
            for (;;) {
                SOCKET client = accept(listener, nullptr, nullptr);
                if (client == INVALID_SOCKET) throw net::failure("accept");
                // Первый каркас проверяет подключение и передачу короткого ответа.
                string response = "Paint the Floor\n";
                send(client, response.data(), static_cast<int>(response.size()), 0);
                closesocket(client);
            }
        } catch (...) {
            closesocket(listener);
            throw;
        }
    } catch (const exception &error) {
        cerr << error.what() << '\n';
        return 1;
    }
}
