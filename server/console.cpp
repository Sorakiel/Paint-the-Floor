#include "socket.hpp"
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
        char buffer[256];
        int count = recv(socket, buffer, sizeof(buffer), 0);
        closesocket(socket);
        if (count < 0) throw net::failure("recv");
        cout.write(buffer, count);
    } catch (const exception &error) {
        cerr << error.what() << '\n';
        return 1;
    }
}
