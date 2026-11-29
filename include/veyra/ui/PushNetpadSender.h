// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 DosukaSOL and the PushFPS contributors. Part of PushFPS, a modified version of Veyra.
// WASDsense: one non-blocking UDP socket aimed at the PS5's netpad payload (remoteplay/PushNetpad.h has
// the packet). The socket stays out of this header so it needs no winsock2.h before windows.h.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace veyra::ui {

class PushNetpadSender {
public:
    PushNetpadSender() = default;
    PushNetpadSender(const PushNetpadSender&) = delete;
    PushNetpadSender& operator=(const PushNetpadSender&) = delete;
    ~PushNetpadSender() { close(); }

    // host: an IPv4 address or a name. False with the reason in error.
    bool open(const std::string& host, std::uint16_t port, std::string& error);
    // Never blocks; false if the datagram did not leave (the reason in lastError()).
    bool send(const std::uint8_t* data, std::size_t size);
    // Never blocks: the size of one waiting datagram (the PS5's ack), 0 when none waits, -1 on an error.
    int receive(std::uint8_t* data, std::size_t size);
    void close();
    bool isOpen() const { return socket_ != kInvalid; }
    const std::string& lastError() const { return lastError_; }
    const std::string& address() const { return address_; }

private:
    static constexpr std::uintptr_t kInvalid = ~std::uintptr_t(0);
    std::uintptr_t socket_ = kInvalid;
    std::string lastError_, address_;
};

} // namespace veyra::ui
