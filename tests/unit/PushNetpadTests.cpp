// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 DosukaSOL and the PushFPS contributors. Part of PushFPS, a modified version of Veyra.
// WASDsense network pad (remoteplay/PushNetpad.h): wire format, key, when to send. Also builds with g++.
#include "veyra/remoteplay/PushNetpad.h"

#include <cstdio>
#include <cstring>

using namespace veyra::remoteplay;
using namespace veyra::remoteplay::netpad;
static int failures = 0;
static void check(bool ok, const char* label) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", label); if (!ok) ++failures; }

int main() {
    {
        // The same bytes WASDsense's tests/test_net.c and test_net_udp.py expect.
        ControllerState s; s.inputActive = true;
        s.buttons = ControllerState::Cross | ControllerState::PS;
        s.leftX = -32768; s.leftY = 32767; s.rightX = 1234; s.rightY = -1234; s.l2 = 9; s.r2 = 255;
        const Packet p = encode(77, s, 0x0123456789abcdefull);
        const std::uint8_t head[] = {0x57, 0x53, 0x44, 0x31, 1, 0, 0, 0, 0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01,
                                     77, 0, 0, 0, 0x01, 0x80, 0, 0};
        check(std::memcmp(p.data(), head, sizeof(head)) == 0, "header, key, sequence and buttons in WASDsense's layout");
        check(p[24] == 0x00 && p[25] == 0x80 && p[26] == 0xff && p[27] == 0x7f, "sticks little-endian, SDL frame");
        check(p[28] == 0xd2 && p[29] == 0x04 && p[30] == 0x2e && p[31] == 0xfb, "right stick both ways");
        check(p[32] == 9 && p[33] == 255 && p[34] == 0 && p[35] == 0, "triggers, reserved zero");
        s.inputActive = false;
        const Packet n = encode(78, s, 1);
        bool zero = true;
        for (std::size_t i = 20; i < kPacketSize; ++i) zero = zero && n[i] == 0;
        check(n[5] == kFlagNeutral && zero && n[16] == 78, "a state without input goes as neutral, nothing pressed");
    }
    {
        check(parseKey("") == 0u && parseKey("  ") == 0u, "no key");
        check(parseKey("0123456789ABCDEF") == 0x0123456789abcdefull && parseKey(" 0xff ") == 0xffu, "hex keys");
        check(!parseKey("00112233445566778") && !parseKey("xyz") && !parseKey("12 34"), "bad keys are refused");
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
        ControllerState m = s; m.rightX = 400;
        check(!p.due(m, kKeepaliveUs + 500), "movement alone waits for its interval");
        check(p.due(m, kKeepaliveUs + kMovementUs), "... then goes");
        ControllerState off = s; off.inputActive = false;
        check(p.due(off, kKeepaliveUs + 1), "losing the input goes at once");
        p.reset();
        check(p.due(s, kKeepaliveUs + 2), "after a reset the next state goes at once");
    }
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
