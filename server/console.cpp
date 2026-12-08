#include "socket.hpp"
#include "protocol.hpp"
#include <iostream>
using namespace std;

int main(int argc, char *argv[]) {
    if (argc > 3) {
        cerr << "Usage: paint_console [host] [port]\n";
        return 2;
    }
    const char *host = argc > 1 ? argv[1] : "127.0.0.1";
    const char *port = argc > 2 ? argv[2] : "54000";
    try {
        net::Runtime runtime;
        SOCKET socket = net::open_tcp(host, port, false);
        try {
            string bytes = wire::frame("HELLO 1 \"Console\"");
            size_t offset = 0;
            while (offset < bytes.size()) {
                int count = send(socket, bytes.data() + offset,
                                 static_cast<int>(bytes.size() - offset), 0);
                if (count <= 0) throw net::failure("send");
                offset += static_cast<size_t>(count);
            }
            wire::Decoder decoder;
            string response;
            while (!decoder.next(response)) {
                char buffer[8192];
                int count = recv(socket, buffer, sizeof(buffer), 0);
                if (count <= 0) throw runtime_error("Connection closed during WELCOME");
                decoder.append(buffer, static_cast<size_t>(count));
            }
            cout << response << endl;
        } catch (...) {
            closesocket(socket);
            throw;
        }
        closesocket(socket);
    } catch (const exception &error) {
        cerr << error.what() << '\n';
        return 1;
    }
}
