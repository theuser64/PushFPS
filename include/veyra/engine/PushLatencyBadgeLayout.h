// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 DosukaSOL and the PushFPS contributors. Part of PushFPS, a modified version of Veyra.
//
// The latency readout drawn into the picture in full screen: its text, its colour level and where it
// sits, in back-buffer pixels. Pure (no Windows, no D3D), so it is tested without a graphics card; the
// presenter clears the rectangles (VideoPresenter.cpp). In windowed mode the QML badge is used instead.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace veyra::engine {

struct BadgeRect { long left = 0, top = 0, right = 0, bottom = 0; };

struct BadgeLayout {
    BadgeRect background;
    BadgeRect dot;
    std::vector<BadgeRect> text;   // one s x s rectangle per lit font pixel
    int level = 0;                 // 0 no numbers (grey), 1 < 30 ms, 2 < 60 ms, 3 otherwise
};

// 5 x 7 bitmap font. Each row is 5 bits, the leftmost column in bit 4. Only the characters the readout
// needs; anything else renders as blank.
struct PushLatencyGlyph { char ch; unsigned char rows[7]; };
inline constexpr PushLatencyGlyph kPushLatencyGlyphs[] = {
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}},
    {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
    {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
};

// The seven rows of a character, or nullptr when the font has no such character.
inline const unsigned char* pushLatencyGlyph(char ch) {
    for (const auto& g : kPushLatencyGlyphs) if (g.ch == ch) return g.rows;
    return nullptr;
}

inline bool pushLatencyFinite(const std::optional<double>& v) { return v && std::isfinite(*v); }

// "LAT 23 MS  P95 31  120 FPS  1% 96". Whole numbers, rounded to nearest. A missing mean reads "LAT -- MS";
// the P95, FPS and 1% parts are left out when their value is missing.
inline std::string pushLatencyBadgeText(std::optional<double> meanMs, std::optional<double> p95Ms,
                                        std::optional<double> fps, std::optional<double> low1Fps) {
    const auto whole = [](double v) { return std::to_string(std::lround(v)); };
    std::string out = "LAT ";
    out += pushLatencyFinite(meanMs) ? whole(*meanMs) + " MS" : std::string("-- MS");
    if (pushLatencyFinite(p95Ms)) out += "  P95 " + whole(*p95Ms);
    if (pushLatencyFinite(fps)) out += "  " + whole(*fps) + " FPS";
    if (pushLatencyFinite(low1Fps)) out += "  1% " + whole(*low1Fps);
    return out;
}

// Colour level from the mean latency: 0 none, 1 green (< 30 ms), 2 amber (< 60 ms), 3 red.
inline int pushLatencyBadgeLevel(std::optional<double> meanMs) {
    if (!pushLatencyFinite(meanMs)) return 0;
    return *meanMs < 30 ? 1 : *meanMs < 60 ? 2 : 3;
}

// A rectangle clipped to lie inside outer.
inline BadgeRect badgeClip(BadgeRect r, const BadgeRect& outer) {
    r.left = std::clamp(r.left, outer.left, outer.right);
    r.right = std::clamp(r.right, outer.left, outer.right);
    r.top = std::clamp(r.top, outer.top, outer.bottom);
    r.bottom = std::clamp(r.bottom, outer.top, outer.bottom);
    return r;
}

// Geometry of the readout over the picture (picture: its rectangle in back-buffer pixels).
//   sizeStep: 0 standard, 1 large (x1.4), 2 largest (x1.8), as the QML badge.
//   shareX / shareY: where it sits, thousandths of the room it has (the same rule as PushLatencyBadge.qml).
// Everything is kept inside the picture. Unknown characters take their cell but draw nothing.
inline BadgeLayout pushLatencyBadgeLayout(const std::string& text, int level, BadgeRect picture, int bufferHeight,
                                          int sizeStep, int shareX, int shareY) {
    BadgeLayout out;
    out.level = std::clamp(level, 0, 3);
    if (picture.right <= picture.left || picture.bottom <= picture.top) return out;
    const int step = std::clamp(sizeStep, 0, 2);
    const double k = step == 2 ? 1.8 : step == 1 ? 1.4 : 1.0;
    const long s = std::max(1L, std::lround(2.0 * k * bufferHeight / 1080.0));   // one font pixel
    const long pad = 3 * s, dot = 4 * s, gap = 3 * s, textH = 7 * s;
    const long chars = long(text.size());
    const long textW = chars > 0 ? 6 * s * chars - s : 0;   // 5 columns and a gap per character, no trailing gap
    const long bgW = pad + dot + gap + textW + pad, bgH = textH + 2 * pad;
    const long margin = std::lround(12.0 * bufferHeight / 1080.0);
    const long roomX = (picture.right - picture.left) - bgW - 2 * margin;
    const long roomY = (picture.bottom - picture.top) - bgH - 2 * margin;
    const long x = picture.left + margin + long(std::clamp(shareX, 0, 1000)) * std::max(0L, roomX) / 1000;
    const long y = picture.top + margin + long(std::clamp(shareY, 0, 1000)) * std::max(0L, roomY) / 1000;
    BadgeRect bg;
    bg.left = std::max(picture.left, std::min(x, picture.right - bgW));
    bg.top = std::max(picture.top, std::min(y, picture.bottom - bgH));
    bg.right = std::min(bg.left + bgW, picture.right);
    bg.bottom = std::min(bg.top + bgH, picture.bottom);
    out.background = bg;
    const long textTop = bg.top + pad;
    out.dot = badgeClip({bg.left + pad, textTop + (textH - dot) / 2, bg.left + pad + dot, textTop + (textH - dot) / 2 + dot}, bg);
    const long textLeft = bg.left + pad + dot + gap;
    for (long i = 0; i < chars; ++i) {
        const unsigned char* rows = pushLatencyGlyph(text[size_t(i)]);
        if (!rows) continue;
        for (long r = 0; r < 7; ++r)
            for (long c = 0; c < 5; ++c) {
                if (((rows[r] >> (4 - c)) & 1) == 0) continue;
                const long left = textLeft + i * 6 * s + c * s, top = textTop + r * s;
                const BadgeRect px = badgeClip({left, top, left + s, top + s}, bg);
                if (px.right > px.left && px.bottom > px.top) out.text.push_back(px);
            }
    }
    return out;
}

} // namespace veyra::engine
