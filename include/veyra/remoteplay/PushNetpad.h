// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 DosukaSOL and the PushFPS contributors. Part of PushFPS, a modified version of Veyra.
// WASDsense: the controller state goes straight to a payload on the PS5 over UDP, which makes it a
// virtual DualSense there (no Remote Play session). Wire format v2, the same as WASDsense src/kbm_net.h:
//   packet, 80 bytes: 0 u32 'WSD1' | 4 u8 version 2 | 5 u8 flags (1 neutral, 2 motion, 4 ack please) | 6 u16 0
//     8 u32 session | 12 u32 seq | 16 u32 sender_us | 20 u32 buttons (ControllerState::Button)
//     24 i16 leftX leftY rightX rightY | 32 u8 l2 r2 | 34 u8 touch-down bits | 35 u8 0 | 36 u8 touch ids[2]
//     38 u16 x0 y0 x1 y1 (0..1919, 0..1079) | 46 u16 0 | 48 f32 gyro[3] (rad/s) | 60 f32 accel[3] (g)
//     72 u64 SipHash-2-4 of bytes 0..71 under the 128-bit key
//   ack, 56 bytes: 0 u32 'WSA1' | 4 u8 2 | 5 u8 state | 8 u32 session | 12 u32 seq | 16 u32 sender_us
//     20 u32 recv->insert us | 24 i32 insert result | 28 u32 accepted | 32 u32 dropped | 36 char title[12] | 48 u64 MAC
// Pure: also builds with g++ (tests/unit/PushNetpadTests.cpp).
#pragma once
#include "veyra/remoteplay/Types.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::remoteplay::netpad {

constexpr std::uint32_t kMagic = 0x31445357u;     // "WSD1"
constexpr std::uint32_t kAckMagic = 0x31415357u;  // "WSA1"
constexpr std::uint8_t kVersion = 2;
constexpr std::uint8_t kFlagNeutral = 0x01, kFlagMotion = 0x02, kFlagAck = 0x04;
constexpr std::uint8_t kAckLive = 0x01, kAckInserted = 0x02, kAckEvicted = 0x04, kAckHid = 0x08, kAckPending = 0x10;
constexpr std::size_t kPacketSize = 80, kAckSize = 56;
constexpr std::uint16_t kDefaultPort = 39555;
// The payload lets go after 300 ms without a packet: an unchanged state is sent again this often.
constexpr std::int64_t kKeepaliveUs = 50'000;
// Stick, motion and touch movement alone (a mouse reports up to 8000 times a second) goes out at most
// this often; buttons and triggers always go at once.
constexpr std::int64_t kMovementUs = 1'000;
// How often a packet asks for an ack (the round trip and the PS5's state).
constexpr std::int64_t kAckEveryUs = 100'000;

using Packet = std::array<std::uint8_t, kPacketSize>;

struct Key { std::uint64_t k0 = 0, k1 = 0; };   // k0 = the low 64 bits of the hex number

namespace detail {
inline void put(std::uint8_t* p, std::uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) p[i] = std::uint8_t(v >> (8 * i));
}
inline std::uint64_t get(const std::uint8_t* p, int bytes) {
    std::uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= std::uint64_t(p[i]) << (8 * i);
    return v;
}
inline void putf(std::uint8_t* p, float f) { std::uint32_t u; std::memcpy(&u, &f, 4); put(p, u, 4); }
constexpr std::uint64_t rotl(std::uint64_t x, int b) { return (x << b) | (x >> (64 - b)); }
}  // namespace detail

// SipHash-2-4, the reference algorithm (the same function as WASDsense's kbm_siphash24).
inline std::uint64_t siphash24(Key k, const std::uint8_t* in, std::size_t len) {
    using detail::rotl;
    std::uint64_t v0 = 0x736f6d6570736575ull ^ k.k0, v1 = 0x646f72616e646f6dull ^ k.k1;
    std::uint64_t v2 = 0x6c7967656e657261ull ^ k.k0, v3 = 0x7465646279746573ull ^ k.k1;
    auto round = [&] {
        v0 += v1; v1 = rotl(v1, 13); v1 ^= v0; v0 = rotl(v0, 32);
        v2 += v3; v3 = rotl(v3, 16); v3 ^= v2;
        v0 += v3; v3 = rotl(v3, 21); v3 ^= v0;
        v2 += v1; v1 = rotl(v1, 17); v1 ^= v2; v2 = rotl(v2, 32);
    };
    const std::size_t whole = len & ~std::size_t(7);
    for (std::size_t i = 0; i < whole; i += 8) {
        const std::uint64_t m = detail::get(in + i, 8);
        v3 ^= m; round(); round(); v0 ^= m;
    }
    std::uint64_t b = std::uint64_t(len) << 56;
    for (std::size_t i = 0; i < (len & 7); ++i) b |= std::uint64_t(in[whole + i]) << (8 * i);
    v3 ^= b; round(); round(); v0 ^= b;
    v2 ^= 0xff;
    round(); round(); round(); round();
    return v0 ^ v1 ^ v2 ^ v3;
}

struct Header { std::uint32_t session = 0, seq = 0, senderUs = 0; bool ack = false; };

// A state that is not inputActive (focus lost, the device gone) goes as neutral: everything released.
inline Packet encode(const Header& h, const ControllerState& s, Key key) {
    Packet p{};
    using detail::put;
    put(p.data(), kMagic, 4);
    p[4] = kVersion;
    const bool neutral = !s.inputActive;
    const bool motion = !neutral && s.motionValid && std::isfinite(s.gyro[0]) && std::isfinite(s.gyro[1]) &&
                        std::isfinite(s.gyro[2]) && std::isfinite(s.accel[0]) && std::isfinite(s.accel[1]) && std::isfinite(s.accel[2]);
    p[5] = std::uint8_t((neutral ? kFlagNeutral : 0) | (motion ? kFlagMotion : 0) | (h.ack ? kFlagAck : 0));
    put(p.data() + 8, h.session, 4);
    put(p.data() + 12, h.seq, 4);
    put(p.data() + 16, h.senderUs, 4);
    if (!neutral) {
        put(p.data() + 20, s.buttons & 0xFFFFu, 4);
        put(p.data() + 24, std::uint16_t(s.leftX), 2);
        put(p.data() + 26, std::uint16_t(s.leftY), 2);
        put(p.data() + 28, std::uint16_t(s.rightX), 2);
        put(p.data() + 30, std::uint16_t(s.rightY), 2);
        p[32] = s.l2;
        p[33] = s.r2;
        for (std::size_t i = 0; i < 2; ++i) {
            const auto& t = s.touches[i];
            if (t.id < 0) continue;
            p[34] |= std::uint8_t(1u << i);
            p[36 + i] = std::uint8_t(t.id & 0x7f);
            put(p.data() + 38 + 4 * i, std::min<std::uint16_t>(t.x, 1919), 2);
            put(p.data() + 40 + 4 * i, std::min<std::uint16_t>(t.y, 1079), 2);
        }
        if (motion)
            for (int i = 0; i < 3; ++i) { detail::putf(p.data() + 48 + 4 * i, s.gyro[i]); detail::putf(p.data() + 60 + 4 * i, s.accel[i]); }
    }
    put(p.data() + 72, siphash24(key, p.data(), 72), 8);
    return p;
}

struct Ack {
    std::uint8_t state = 0;
    std::uint32_t session = 0, seq = 0, senderUs = 0, recvToInsertUs = 0, accepted = 0, dropped = 0;
    std::int32_t insertResult = 0;
    std::string title;   // running title id, empty on the home screen
};

inline std::optional<Ack> decodeAck(const std::uint8_t* b, std::size_t len, Key key) {
    using detail::get;
    if (len != kAckSize || get(b, 4) != kAckMagic || b[4] != kVersion) return std::nullopt;
    if (get(b + 48, 8) != siphash24(key, b, 48)) return std::nullopt;
    Ack a;
    a.state = b[5];
    a.session = std::uint32_t(get(b + 8, 4));
    a.seq = std::uint32_t(get(b + 12, 4));
    a.senderUs = std::uint32_t(get(b + 16, 4));
    a.recvToInsertUs = std::uint32_t(get(b + 20, 4));
    a.insertResult = std::int32_t(std::uint32_t(get(b + 24, 4)));
    a.accepted = std::uint32_t(get(b + 28, 4));
    a.dropped = std::uint32_t(get(b + 32, 4));
    for (int i = 0; i < 11 && b[36 + i]; ++i) {
        const char c = char(b[36 + i]);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') a.title.push_back(c);
    }
    return a;
}

// "0123456789abcdef…" (up to 32 hex digits, "0x" allowed) or empty (no key).
inline std::optional<Key> parseKey(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) text.remove_prefix(2);
    if (text.size() > 32) return std::nullopt;
    Key k;
    for (char c : text) {
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return std::nullopt;
        k.k1 = (k.k1 << 4) | (k.k0 >> 60);
        k.k0 = (k.k0 << 4) | std::uint64_t(d);
    }
    return k;
}

// When to send: every change of buttons, triggers or fingers going down/up at once, stick, motion and
// touch movement at most every kMovementUs, and the unchanged state every kKeepaliveUs so the PS5 keeps it.
class Pacer {
public:
    bool due(const ControllerState& s, std::int64_t nowUs) const {
        if (!sent_) return true;
        const bool active = s.inputActive;
        if (active != last_.inputActive) return true;
        if (active) {
            if (s.buttons != last_.buttons || s.l2 != last_.l2 || s.r2 != last_.r2) return true;
            for (std::size_t i = 0; i < 2; ++i)
                if ((s.touches[i].id < 0) != (last_.touches[i].id < 0)) return true;
            const bool moved = s.leftX != last_.leftX || s.leftY != last_.leftY || s.rightX != last_.rightX ||
                               s.rightY != last_.rightY || s.touches != last_.touches ||
                               (s.motionValid && (s.gyro != last_.gyro || s.accel != last_.accel));
            if (moved && nowUs - lastUs_ >= kMovementUs) return true;
        }
        return nowUs - lastUs_ >= kKeepaliveUs;
    }
    void sent(const ControllerState& s, std::int64_t nowUs) { last_ = s; lastUs_ = nowUs; sent_ = true; }
    void reset() { sent_ = false; }

private:
    ControllerState last_{};
    std::int64_t lastUs_ = 0;
    bool sent_ = false;
};

// Round trips of the last few seconds: median and 95th percentile, in milliseconds.
class RoundTrips {
public:
    void add(double ms) {
        if (!(ms >= 0) || ms > 1000) return;
        if (window_.size() == kWindow) window_.erase(window_.begin());
        window_.push_back(ms);
    }
    void clear() { window_.clear(); }
    bool empty() const { return window_.empty(); }
    double median() const { return quantile(0.5); }
    double p95() const { return quantile(0.95); }

private:
    static constexpr std::size_t kWindow = 50;   // 5 s at one ack every 100 ms
    double quantile(double q) const {
        if (window_.empty()) return -1;
        std::vector<double> v = window_;
        std::sort(v.begin(), v.end());
        return v[std::min(v.size() - 1, std::size_t(q * double(v.size() - 1) + 0.5))];
    }
    std::vector<double> window_;
};

}  // namespace veyra::remoteplay::netpad
