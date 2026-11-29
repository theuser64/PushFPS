// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 DosukaSOL and the PushFPS contributors. Part of PushFPS, a modified version of Veyra.
// WASDsense network pad (remoteplay/PushNetpad.h): MAC, wire format v2, acks, key, pacing, round trips.
// Also builds with g++.
#include "veyra/remoteplay/PushNetpad.h"

#include <cstdio>
#include <cstring>
#include <string>

using namespace veyra::remoteplay;
using namespace veyra::remoteplay::netpad;
static int failures = 0;
static void check(bool ok, const char* label) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", label); if (!ok) ++failures; }

static std::string hex(const std::uint8_t* b, std::size_t n) {
    static const char d[] = "0123456789abcdef";
    std::string s;
    for (std::size_t i = 0; i < n; ++i) { s += d[b[i] >> 4]; s += d[b[i] & 15]; }
    return s;
}
static std::vector<std::uint8_t> bytes(const char* h) {
    std::vector<std::uint8_t> v;
    for (std::size_t i = 0; h[i] && h[i + 1]; i += 2) v.push_back(std::uint8_t(std::stoi(std::string(h + i, 2), nullptr, 16)));
    return v;
}

// The same bytes WASDsense's tests/test_net.c and tools/wasdsense_send.py produce.
static const char* kPacketHex =
    "5753443102060000d4c3b2a14d00000004030201018000000080ff7fd2042efb09ff02000005000000007f073704000000000000000000000000c03f000000000000803f00000000707d1f199a2acd99";
static const char* kNeutralHex =
    "5753443102010000d4c3b2a14e00000007000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000006ea00af4d6ce087b";
static const char* kAckHex =
    "5753413102030000090000000a0000000b0000002500000006005d80e803000002000000505053413338353030000000a90e5d3249ac7079";

int main() {
    const Key key{0x0706050403020100ull, 0x0f0e0d0c0b0a0908ull};
    {
        std::uint8_t m[64];
        for (int i = 0; i < 64; ++i) m[i] = std::uint8_t(i);
        check(siphash24(key, m, 0) == 0x726fdb47dd0e0e31ull && siphash24(key, m, 1) == 0x74f839c593dc67fdull &&
              siphash24(key, m, 8) == 0x93f5f5799a932462ull && siphash24(key, m, 15) == 0xa129ca6149be45e5ull &&
              siphash24(key, m, 63) == 0x958a324ceb064572ull, "SipHash-2-4 reference vectors");
    }
    {
        ControllerState s; s.inputActive = true;
        s.buttons = ControllerState::Cross | ControllerState::PS;
        s.leftX = -32768; s.leftY = 32767; s.rightX = 1234; s.rightY = -1234; s.l2 = 9; s.r2 = 255;
        s.touches[1] = {5, 1919, 1079};
        s.motionValid = true; s.gyro = {0, 0, 1.5f}; s.accel = {0, 1, 0};
        const Packet p = encode({0xa1b2c3d4u, 77, 0x01020304u, true}, s, key);
        check(hex(p.data(), p.size()) == kPacketHex, "the packet is WASDsense's, byte for byte (MAC included)");
        s.inputActive = false;
        const Packet n = encode({0xa1b2c3d4u, 78, 7, false}, s, key);
        check(hex(n.data(), n.size()) == kNeutralHex, "a state without input goes as neutral, nothing pressed, no motion");
        ControllerState still; still.inputActive = true; still.motionValid = true; still.gyro = {NAN, 0, 0};
        const Packet q = encode({1, 1, 1, false}, still, key);
        check(q[5] == 0 && q[48] == 0, "motion that is not finite is not sent");
        ControllerState big; big.inputActive = true; big.touches[0] = {3, 5000, 5000};
        const Packet t = encode({1, 2, 1, false}, big, key);
        check(t[34] == 1 && t[36] == 3 && detail::get(t.data() + 38, 2) == 1919 && detail::get(t.data() + 40, 2) == 1079, "touch clamped to the pad");
    }
    {
        const auto b = bytes(kAckHex);
        const auto a = decodeAck(b.data(), b.size(), key);
        check(a && a->state == (kAckLive | kAckInserted) && a->session == 9 && a->seq == 10 && a->senderUs == 11 &&
              a->recvToInsertUs == 37 && a->insertResult == -2141388794 && a->accepted == 1000 && a->dropped == 2 &&
              a->title == "PPSA38500", "an ack from the PS5");
        auto bad = b;
        bad[20] ^= 1;
        check(!decodeAck(bad.data(), bad.size(), key), "a changed ack is refused");
        check(!decodeAck(b.data(), b.size(), Key{1, 2}), "an ack under another key is refused");
        check(!decodeAck(b.data(), b.size() - 1, key), "a short ack is refused");
    }
    {
        check(parseKey("") && parseKey("")->k0 == 0 && parseKey("  ")->k1 == 0, "no key");
        const auto k = parseKey("0x00112233445566778899AABBCCDDEEFF");
        check(k && k->k1 == 0x0011223344556677ull && k->k0 == 0x8899aabbccddeeffull, "a 128-bit key");
        check(parseKey(" abc ") && parseKey(" abc ")->k0 == 0xabc, "a short key");
        check(!parseKey("000112233445566778899aabbccddeeff") && !parseKey("xyz") && !parseKey("12 34"), "bad keys are refused");
    }
    {
        Pacer p;
        ControllerState s; s.inputActive = true;
        check(p.due(s, 0), "the first state goes at once");
        p.sent(s, 0);
        check(!p.due(s, 10'000), "an unchanged state waits");
        check(p.due(s, kKeepaliveUs), "... until the keepalive");
        p.sent(s, kKeepaliveUs);
        ControllerState b = s; b.buttons = ControllerState::Cross;
        check(p.due(b, kKeepaliveUs + 1), "a button goes at once");
        ControllerState t = s; t.r2 = 255;
        check(p.due(t, kKeepaliveUs + 1), "a trigger goes at once");
        ControllerState f = s; f.touches[0] = {1, 10, 10};
        check(p.due(f, kKeepaliveUs + 1), "a finger going down goes at once");
        ControllerState m = s; m.rightX = 400;
        check(!p.due(m, kKeepaliveUs + 500), "movement alone waits for its interval");
        check(p.due(m, kKeepaliveUs + kMovementUs), "... then goes");
        ControllerState g = s; g.motionValid = true; g.gyro = {0.1f, 0, 0};
        check(!p.due(g, kKeepaliveUs + 500) && p.due(g, kKeepaliveUs + kMovementUs), "gyro counts as movement");
        ControllerState off = s; off.inputActive = false;
        check(p.due(off, kKeepaliveUs + 1), "losing the input goes at once");
        p.reset();
        check(p.due(s, kKeepaliveUs + 2), "after a reset the next state goes at once");
    }
    {
        RoundTrips r;
        check(r.empty() && r.median() < 0, "no round trips yet");
        for (int i = 1; i <= 100; ++i) r.add(i * 0.01);
        check(r.median() > 0.74 && r.median() < 0.77 && r.p95() > 0.96 && r.p95() <= 1.0, "median and 95th percentile of the last 50");
        r.add(-1); r.add(5000);
        check(r.p95() <= 1.0, "impossible values are ignored");
    }
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
