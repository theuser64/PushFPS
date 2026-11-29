// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 DosukaSOL and the PushFPS contributors. Part of PushFPS, a modified version of Veyra.
#include <winsock2.h>
#include <ws2tcpip.h>

#include "veyra/ui/PushNetpadSender.h"

#include <format>

namespace veyra::ui {

namespace {
bool wsaReady() {
    static const bool ok = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }();
    return ok;
}
} // namespace

bool PushNetpadSender::open(const std::string& host, std::uint16_t port, std::string& error) {
    close();
    if (!wsaReady()) { error = "Winsock did not start"; return false; }
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    addrinfo* found = nullptr;
    const std::string service = std::to_string(port);
    if (getaddrinfo(host.c_str(), service.c_str(), &hints, &found) != 0 || !found) {
        error = std::format("cannot find {}", host);
        return false;
    }
    SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) { freeaddrinfo(found); error = std::format("socket failed ({})", WSAGetLastError()); return false; }
    u_long nonBlocking = 1;
    ioctlsocket(s, FIONBIO, &nonBlocking);
    // Low-delay marking (DSCP EF); harmless where the network ignores it.
    int tos = 0xB8;
    setsockopt(s, IPPROTO_IP, IP_TOS, reinterpret_cast<const char*>(&tos), sizeof(tos));
    const int rc = ::connect(s, found->ai_addr, int(found->ai_addrlen));
    char text[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(found->ai_addr)->sin_addr, text, sizeof(text));
    freeaddrinfo(found);
    if (rc != 0) { error = std::format("connect failed ({})", WSAGetLastError()); closesocket(s); return false; }
    socket_ = std::uintptr_t(s);
    address_ = std::format("{}:{}", text, port);
    lastError_.clear();
    return true;
}

bool PushNetpadSender::send(const std::uint8_t* data, std::size_t size) {
    if (socket_ == kInvalid) { lastError_ = "not open"; return false; }
    const int n = ::send(SOCKET(socket_), reinterpret_cast<const char*>(data), int(size), 0);
    if (n == int(size)) return true;
    lastError_ = std::format("send failed ({})", WSAGetLastError());
    return false;
}

int PushNetpadSender::receive(std::uint8_t* data, std::size_t size) {
    if (socket_ == kInvalid) return -1;
    const int n = ::recv(SOCKET(socket_), reinterpret_cast<char*>(data), int(size), 0);
    if (n >= 0) return n;
    const int e = WSAGetLastError();
    // WSAECONNRESET: an ICMP "port unreachable" from the PS5 (payload not running) on a connected socket.
    if (e == WSAEWOULDBLOCK || e == WSAECONNRESET || e == WSAEMSGSIZE) return 0;
    lastError_ = std::format("receive failed ({})", e);
    return -1;
}

void PushNetpadSender::close() {
    if (socket_ != kInvalid) closesocket(SOCKET(socket_));
    socket_ = kInvalid;
    address_.clear();
}

} // namespace veyra::ui
