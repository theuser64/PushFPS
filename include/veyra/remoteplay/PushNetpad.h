// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 DosukaSOL and the PushFPS contributors. Part of PushFPS, a modified version of Veyra.
// WASDsense: the controller state goes straight to a payload on the PS5 over UDP, which makes it a
// virtual DualSense there (no Remote Play session). Wire format: WASDsense src/kbm_net.h, 36 bytes:
//   0 u32 magic 'WSD1' | 4 u8 version 1 | 5 u8 flags (1 = neutral) | 6 u16 0 | 8 u64 key | 16 u32 seq
//   20 u32 buttons (ControllerState::Button) | 24 i16 leftX leftY rightX rightY | 32 u8 l2 r2 | 34 u16 0
// Pure: also builds with g++ (tests/unit/PushNetpadTests.cpp).
#pragma once
#include "veyra/remoteplay/Types.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace veyra::remoteplay::netpad {

constexpr std::uint32_t kMagic = 0x31445357u;   // "WSD1"
constexpr std::uint8_t kVersion = 1;
constexpr std::uint8_t kFlagNeutral = 0x01;
constexpr std::size_t kPacketSize = 36;
constexpr std::uint16_t kDefaultPort = 39555;
// The payload lets go after 300 ms without a packet: an unchanged state is sent again this often.
constexpr std::int64_t kKeepaliveUs = 50'000;
// Stick movement alone (the mouse reports up to 8000 times a second) goes out at most this often;
// buttons and triggers always go at once.
constexpr std::int64_t kMovementUs = 1'000;

using Packet = std::array<std::uint8_t, kPacketSize>;

namespace detail {
inline void put(Packet& p, std::size_t at, std::uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) p[at + std::size_t(i)] = std::uint8_t(v >> (8 * i));
}
}  // namespace detail

// A state that is not inputActive (focus lost, the device gone) goes as neutral: everything released.
inline Packet encode(std::uint32_t seq, const ControllerState& s, std::uint64_t key) {
    Packet p{};
    detail::put(p, 0, kMagic, 4);
    p[4] = kVersion;
    const bool neutral = !s.inputActive;
    p[5] = neutral ? kFlagNeutral : 0;
    detail::put(p, 8, key, 8);
    detail::put(p, 16, seq, 4);
    if (neutral) return p;
    detail::put(p, 20, s.buttons & 0xFFFFu, 4);
    detail::put(p, 24, std::uint16_t(s.leftX), 2);
    detail::put(p, 26, std::uint16_t(s.leftY), 2);
    detail::put(p, 28, std::uint16_t(s.rightX), 2);
    detail::put(p, 30, std::uint16_t(s.rightY), 2);
    p[32] = s.l2;
    p[33] = s.r2;
    return p;
}

// "0123456789abcdef", "0x…", or empty (no key). Up to 16 hex digits.
inline std::optional<std::uint64_t> parseKey(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) text.remove_prefix(2);
    if (text.empty()) return 0;
    if (text.size() > 16) return std::nullopt;
    std::uint64_t v = 0;
    for (char c : text) {
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return std::nullopt;
        v = (v << 4) | std::uint64_t(d);
    }
    return v;
}

// When to send: every change of buttons or triggers at once, stick movement at most every kMovementUs,
// and the unchanged state every kKeepaliveUs so the PS5 keeps it held.
class Pacer {
public:
    bool due(const ControllerState& s, std::int64_t nowUs) const {
        if (!sent_) return true;
        const bool active = s.inputActive;
        if (active != last_.inputActive) return true;
        if (active && (s.buttons != last_.buttons || s.l2 != last_.l2 || s.r2 != last_.r2)) return true;
        const bool moved = active && (s.leftX != last_.leftX || s.leftY != last_.leftY ||
                                      s.rightX != last_.rightX || s.rightY != last_.rightY);
        if (moved && nowUs - lastUs_ >= kMovementUs) return true;
        return nowUs - lastUs_ >= kKeepaliveUs;
    }
    void sent(const ControllerState& s, std::int64_t nowUs) { last_ = s; lastUs_ = nowUs; sent_ = true; }
    void reset() { sent_ = false; }

private:
    ControllerState last_{};
    std::int64_t lastUs_ = 0;
    bool sent_ = false;
};

}  // namespace veyra::remoteplay::netpad
