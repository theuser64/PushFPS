// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 DosukaSOL and the PushFPS contributors. Part of PushFPS, a modified version of Veyra.
// WASDsense: "Control the PS5 over the network" on a thread of its own. The interface thread draws the
// interface (in software by default) and a 2 ms timer there waited behind every frame of it; here the link
// wakes every 1 ms on a high-resolution timer, and at once when the keyboard or the mouse changes (wake()).
// While it runs this thread is the only SDL user: it opens its own controller reader (SDL calls stay on one
// thread), and the bridge stops the link before any other session takes the shared reader.
#pragma once
#include "veyra/remoteplay/PushNetpad.h"
#include "veyra/remoteplay/Types.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace veyra::ui {

class PushNetpadLink {
public:
    // The controller state read on the link's thread -> what is sent (the keyboard and mouse added).
    // Called on the link's thread; it has to take its own locks.
    using Mix = std::function<remoteplay::ControllerState(const remoteplay::ControllerState&)>;
    struct Status {
        bool running = false;
        std::string address, error, pad;
        std::uint64_t sent = 0, failed = 0;
        std::uint32_t session = 0;
        std::optional<remoteplay::netpad::Ack> ack;
        double ackAgeMs = -1;            // since the last ack; -1: none yet
        double sinceStartMs = 0;
        double rttMs = -1, rttP95Ms = -1;
    };

    PushNetpadLink() = default;
    PushNetpadLink(const PushNetpadLink&) = delete;
    PushNetpadLink& operator=(const PushNetpadLink&) = delete;
    ~PushNetpadLink();

    // Opens the socket here and starts the thread. False with the reason in error.
    bool start(const std::string& host, std::uint16_t port, remoteplay::netpad::Key key, Mix mix, std::string& error);
    // Releases everything on the PS5 (three neutral packets), ends the thread, closes the socket.
    void stop();
    bool running() const { return running_.load(); }
    void wake();                                         // the keyboard or the mouse changed: send now
    void setFocused(bool focused) { focused_.store(focused); }
    Status status() const;

private:
    void run();
    std::jthread thread_;
    std::atomic<bool> running_{false}, stop_{false}, focused_{true};
    void* wakeEvent_ = nullptr;                          // HANDLE, kept out of this header
    std::string host_;
    std::uint16_t port_ = 0;
    remoteplay::netpad::Key key_;
    std::uint32_t session_ = 0;
    Mix mix_;
    std::int64_t startUs_ = 0;
    std::atomic<std::int64_t> lastAckUs_{-1};
    mutable std::mutex statusLock_;
    Status status_;
};

} // namespace veyra::ui
