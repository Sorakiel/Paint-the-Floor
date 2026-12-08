#include "socket.hpp"
#include "protocol.hpp"
#include <iomanip>
#include <iostream>
#include <sstream>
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
                try {
                    wire::Decoder decoder;
                    string message;
                    // Чтение продолжается до получения полного кадра.
                    while (!decoder.next(message)) {
                        char buffer[8192];
                        int count = recv(client, buffer, sizeof(buffer), 0);
                        if (count <= 0) throw runtime_error("Connection closed during HELLO");
                        decoder.append(buffer, static_cast<size_t>(count));
                    }
                    istringstream input(message);
                    string type, name;
                    int version = 0;
                    bool valid = bool(input >> type >> version >> quoted(name));
                    string response = valid && type == "HELLO" && version == 1 && !name.empty()
                        ? "WELCOME 1 1" : "ERROR BAD_REQUEST \"Expected HELLO 1 name\"";
                    string bytes = wire::frame(response);
                    size_t offset = 0;
                    while (offset < bytes.size()) {
                        int count = send(client, bytes.data() + offset,
                                         static_cast<int>(bytes.size() - offset), 0);
                        if (count <= 0) throw net::failure("send");
                        offset += static_cast<size_t>(count);
                    }
                } catch (const exception &error) {
                    cerr << error.what() << '\n';
                }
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
