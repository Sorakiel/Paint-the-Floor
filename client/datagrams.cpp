#include "datagrams.hpp"

namespace client {
using namespace std::chrono_literals;

void Datagrams::reset() {
    if (socket_ != INVALID_SOCKET)
        closesocket(socket_);
    socket_ = INVALID_SOCKET;
    active_ = failed_ = resync_ = false;
    prefix_.clear();
    unconfirmed_.clear();
}

void Datagrams::fallback(wire::Outbox& tcp) {
    // Повтор INPUT с прежним seq безопасен даже при потере только подтверждения.
    if (!tcp.push("UDP_OFF") || (!unconfirmed_.empty() && !tcp.push(unconfirmed_)))
        throw std::runtime_error("Очередь TCP переполнена.");
    const bool lost = active_;
    reset();
    failed_ = true;
    resync_ = lost;
}

bool Datagrams::transmit(const std::string& body) {
    const auto packet = prefix_ + body;
    const auto size = static_cast<int>(packet.size());
    return ::send(socket_, packet.data(), size, 0) == size;
}

void Datagrams::bindSession(sockaddr_in peer, int port, const std::string& token, wire::Outbox& tcp) {
    if (socket_ != INVALID_SOCKET || failed_)
        return;
    socket_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    peer.sin_port = htons(static_cast<unsigned short>(port));
    prefix_ = "UDP " + token + " ";
    deadline_ = Clock::now() + 1s;
    if (socket_ == INVALID_SOCKET) {
        fallback(tcp);
        return;
    }
    try {
        net::nonblocking(socket_);
    } catch (const std::runtime_error&) {
        fallback(tcp);
        return;
    }
    if (::connect(socket_, reinterpret_cast<sockaddr*>(&peer), sizeof(peer)) || !transmit("BIND"))
        fallback(tcp);
}

bool Datagrams::sendInput(const std::string& body, wire::Outbox& tcp) {
    if (!active_)
        return false;
    if (unconfirmed_.empty())
        ackDeadline_ = Clock::now() + 650ms;
    unconfirmed_ = body;
    nextRetry_ = Clock::now() + 100ms;
    if (!transmit(body))
        fallback(tcp);
    return true;
}

std::optional<std::string> Datagrams::poll(wire::Outbox& tcp) {
    if (socket_ == INVALID_SOCKET)
        return {};
    const auto now = Clock::now();
    if (now >= deadline_ || (!unconfirmed_.empty() && now >= ackDeadline_)) {
        fallback(tcp);
        return {};
    }
    if (!unconfirmed_.empty() && now >= nextRetry_) {
        if (!transmit(unconfirmed_)) {
            fallback(tcp);
            return {};
        }
        nextRetry_ = now + 100ms;
    }
    for (int i = 0; i < 16; ++i) {
        char data[4096];
        int n = ::recv(socket_, data, sizeof(data), 0);
        if (n < 0) {
            const int error = WSAGetLastError();
            if (error != WSAEWOULDBLOCK && error != WSAEINTR)
                fallback(tcp);
            break;
        }
        std::string packet(data, n);
        if (packet.compare(0, prefix_.size(), prefix_) != 0)
            continue;
        auto body = packet.substr(prefix_.size());
        if (!active_ && body == "READY") {
            if (!tcp.push("UDP_ON"))
                throw std::runtime_error("Очередь TCP переполнена.");
            active_ = true;
            deadline_ = now + 1s;
        } else if (active_ && body.rfind("MATCH_DELTA ", 0) == 0) {
            return body;
        } else if (!unconfirmed_.empty() && body.rfind("ACK ", 0) == 0) {
            const auto seq = unconfirmed_.substr(6, unconfirmed_.find(' ', 6) - 6);
            if (body.substr(4) == seq)
                unconfirmed_.clear();
        }
    }
    return {};
}
} // namespace client
