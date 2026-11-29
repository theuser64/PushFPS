// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 DosukaSOL and the PushFPS contributors. Part of PushFPS, a modified version of Veyra.
#include <windows.h>

#include "veyra/ui/PushNetpadLink.h"
#ifdef VEYRA_ENABLE_REMOTEPLAY
#include "veyra/remoteplay/ControllerInput.h"
#endif
#include "veyra/ui/PushNetpadSender.h"
#include "veyra/Log.h"

#include <chrono>
#include <format>
#include <random>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace veyra::ui {

namespace netpad = remoteplay::netpad;

namespace {
#ifdef VEYRA_ENABLE_REMOTEPLAY
using PadReader = remoteplay::ControllerInput;
#else
// Built without Remote Play there is no SDL reader: only the keyboard and mouse are sent.
struct PadReader {
    struct Capabilities { bool connected = false; std::string name; };
    bool start() { return true; }
    void stop() {}
    void setFollowLastPressed(bool) {}
    remoteplay::ControllerState poll(bool) { return {}; }
    Capabilities capabilities() const { return {}; }
};
#endif
std::int64_t nowUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

PushNetpadLink::~PushNetpadLink() {
    stop();
    if (wakeEvent_) CloseHandle(static_cast<HANDLE>(wakeEvent_));
}

bool PushNetpadLink::start(const std::string& host, std::uint16_t port, netpad::Key key, Mix mix, std::string& error) {
    stop();
    // The socket is opened once here, only to say at once whether the address resolves; the thread
    // opens its own (a socket and its reads stay with one thread).
    {
        PushNetpadSender probe;
        if (!probe.open(host, port, error)) return false;
        std::lock_guard lock(statusLock_);
        status_ = {};
        status_.address = probe.address();
    }
    host_ = host;
    port_ = port;
    key_ = key;
    mix_ = std::move(mix);
    session_ = std::random_device{}();
    startUs_ = nowUs();
    lastAckUs_.store(-1);
    if (!wakeEvent_) wakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    stop_.store(false);
    running_.store(true);
    {
        std::lock_guard lock(statusLock_);
        status_.running = true;
        status_.session = session_;
    }
    thread_ = std::jthread([this] { run(); });
    return true;
}

void PushNetpadLink::stop() {
    if (thread_.joinable()) {
        stop_.store(true);
        if (wakeEvent_) SetEvent(static_cast<HANDLE>(wakeEvent_));
        thread_.join();
    }
    running_.store(false);
    std::lock_guard lock(statusLock_);
    status_.running = false;
}

void PushNetpadLink::wake() {
    if (running_.load() && wakeEvent_) SetEvent(static_cast<HANDLE>(wakeEvent_));
}

PushNetpadLink::Status PushNetpadLink::status() const {
    std::lock_guard lock(statusLock_);
    Status s = status_;
    const std::int64_t now = nowUs(), lastAck = lastAckUs_.load();
    s.sinceStartMs = double(now - startUs_) / 1000.0;
    s.ackAgeMs = lastAck < 0 ? -1.0 : double(now - lastAck) / 1000.0;
    return s;
}

void PushNetpadLink::run() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    PushNetpadSender socket;
    std::string error;
    if (!socket.open(host_, port_, error)) {
        std::lock_guard lock(statusLock_);
        status_.error = error;
        status_.running = false;
        running_.store(false);
        return;
    }
    // Its own reader, started on this thread: every SDL call of this session stays here.
    PadReader pad;
    if (!pad.start()) veyra::log::warn("netpad", "SDL gamepad initialization failed on the link thread");
    pad.setFollowLastPressed(true);
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);   // before Windows 10 1803
    veyra::log::info("netpad", std::format("link thread started {} session={:08x}", socket.address(), session_));

    netpad::Pacer pacer;
    netpad::RoundTrips rtt;
    std::uint32_t seq = 0;
    std::int64_t askedUs = 0, padNameUs = 0;
    std::uint64_t sent = 0, failed = 0;
    std::optional<netpad::Ack> ack;
    auto send = [&](const remoteplay::ControllerState& state, bool force) {
        const std::int64_t now = nowUs();
        if (!force && !pacer.due(state, now)) return;
        const bool ask = now - askedUs >= netpad::kAckEveryUs;
        if (ask) askedUs = now;
        const auto packet = netpad::encode({session_, ++seq, std::uint32_t(now), ask}, state, key_);
        if (socket.send(packet.data(), packet.size())) ++sent; else ++failed;
        pacer.sent(state, now);
    };

    while (!stop_.load()) {
        if (timer) {
            LARGE_INTEGER due;
            due.QuadPart = -10000;   // 1 ms, relative
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            HANDLE wait[2] = {static_cast<HANDLE>(wakeEvent_), timer};
            WaitForMultipleObjects(2, wait, FALSE, 100);
        } else {
            WaitForSingleObject(static_cast<HANDLE>(wakeEvent_), 1);
        }
        if (stop_.load()) break;

        // The PS5's acks: round trip and what the payload reports.
        std::uint8_t buf[128];
        bool heard = false;
        for (int i = 0; i < 16; ++i) {
            const int n = socket.receive(buf, sizeof(buf));
            if (n <= 0) break;
            auto a = netpad::decodeAck(buf, std::size_t(n), key_);
            if (!a || a->session != session_) continue;
            const std::int64_t now = nowUs();
            rtt.add(double(std::uint32_t(now) - a->senderUs) / 1000.0);
            ack = std::move(a);
            lastAckUs_.store(now);
            heard = true;
        }

        const remoteplay::ControllerState state = mix_(pad.poll(focused_.load()));
        send(state, false);

        const std::int64_t now = nowUs();
        const bool refreshPad = now - padNameUs >= 500'000;
        if (heard || refreshPad) {
            std::string name;
            if (refreshPad) {
                padNameUs = now;
                const auto caps = pad.capabilities();
                name = caps.connected ? caps.name : std::string();
            }
            std::lock_guard lock(statusLock_);
            status_.sent = sent;
            status_.failed = failed;
            if (refreshPad) status_.pad = name;
            if (!socket.lastError().empty()) status_.error = socket.lastError();
            if (heard) {
                status_.ack = ack;
                status_.rttMs = rtt.median();
                status_.rttP95Ms = rtt.p95();
            }
        }
    }

    // Let go of everything on the PS5 before going quiet (it would also after 300 ms on its own).
    remoteplay::ControllerState released;
    for (int i = 0; i < 3; ++i) send(released, true);
    veyra::log::info("netpad", std::format("link thread stop sent={} failed={}", sent, failed));
    if (timer) CloseHandle(timer);
    pad.stop();
    std::lock_guard lock(statusLock_);
    status_.sent = sent;
    status_.failed = failed;
    status_.running = false;
}

} // namespace veyra::ui
