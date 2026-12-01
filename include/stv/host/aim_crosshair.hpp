#pragma once
// Widescreen aiming crosshair: host presentation only. It reads the latched
// aim input and the player torso object, never writes machine state, and is
// never part of rollback or replay hashes. Spec: docs/CROSSHAIR_SPEC.md.
#include "stv/host/scale.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace stv::host::crosshair {

enum class Style : std::uint8_t { Off, GapPlus, Diamond, ChunkyPlus, RingDot, CornerDots, Count };
inline constexpr int kStyleCount = int(Style::Count);
inline constexpr Style kDefaultStyle = Style::GapPlus;

inline const char* style_name(Style s) {
    switch (s) {
    case Style::Off: return "Off";
    case Style::GapPlus: return "Gap plus";
    case Style::Diamond: return "Diamond";
    case Style::ChunkyPlus: return "Chunky plus";
    case Style::RingDot: return "Ring dot";
    case Style::CornerDots: return "Corner dots";
    default: return "";
    }
}

struct Bitmap { int w = 0, h = 0; const char* const* rows = nullptr; };
inline Bitmap bitmap(Style s) {
    // X = player colour, H = highlight, '.' = transparent. 1:1 game pixels.
    static constexpr const char* gap[] = {"....XX....", "....XX....", "..........", "..........", "XX..HH..XX",
                                          "XX..HH..XX", "..........", "..........", "....XX....", "....XX...."};
    static constexpr const char* diamond[] = {"....XX....", "...XXXX...", "..XX..XX..", ".XX....XX.", "XX..HH..XX",
                                              "XX..HH..XX", ".XX....XX.", "..XX..XX..", "...XXXX...", "....XX...."};
    static constexpr const char* chunky[] = {"..XX..", "..XX..", "XXHHXX", "XXHHXX", "..XX..", "..XX.."};
    static constexpr const char* ring[] = {"...XXXX...", ".XX....XX.", ".X......X.", "X........X", "X...HH...X",
                                           "X...HH...X", "X........X", ".X......X.", ".XX....XX.", "...XXXX..."};
    static constexpr const char* corners[] = {"XX....XX", "XX....XX", "........", "...HH...",
                                              "...HH...", "........", "XX....XX", "XX....XX"};
    switch (s) {
    case Style::GapPlus: return {10, 10, gap};
    case Style::Diamond: return {10, 10, diamond};
    case Style::ChunkyPlus: return {6, 6, chunky};
    case Style::RingDot: return {10, 10, ring};
    case Style::CornerDots: return {8, 8, corners};
    default: return {};
    }
}

// Decode the latched aim word exactly as gsp bearing(): bits 4-7 select one of
// eight sectors, bits 10-15 the fine offset (32 = centre, 62 per sector, 0 =
// digital 8-way). Radians clockwise from up, in game-pixel space.
inline bool aim_angle(std::uint16_t input, double& angle) {
    static constexpr int sector_by_bits[16] = {-1, 0, 4, -1, 6, 7, 5, -1, 2, 1, 3, -1, -1, -1, -1, -1};
    const int sector = sector_by_bits[(input >> 4) & 15];
    if (sector < 0) return false;
    const int fine = input >> 10;
    angle = (sector + (fine ? (fine - 32) / 62.0 : 0.0)) * (3.14159265358979323846 / 4);
    return true;
}

// Offset in game pixels along the bullet's own ray, whose length is `radius`
// on screen: arcade pixels are 5:6, so horizontal game pixels are stretched.
struct Offset { double x, y; };
inline Offset orbit(double angle, double radius) {
    const double gx = std::sin(angle), gy = -std::cos(angle);
    const double screen = std::hypot(gx * kPixelAspect, gy);
    return {radius * gx / screen, radius * gy / screen};
}

inline constexpr double kRadius = 42.0;        // screen-circle radius, vertical game pixels (28 * 1.5)
inline constexpr double kKick = 2.0, kKickDecay = 0.5;
inline constexpr int kFlashFrames = 2;
inline constexpr double kHold = 0.75;           // sub-pixel hysteresis against 1 px shimmer

struct Tracker {
    bool aiming = false;
    double angle = 0;
    double kick = 0;
    double prev_kick = 0;       // kick of the previous game frame (render-rate interpolation)
    int flash = 0;
    int ox = 0, oy = 0;         // last integer offset from the pivot
    void reset() { *this = Tracker{}; }
    // One call per presented game frame.
    void step(bool active, double a, bool shot) {
        prev_kick = kick;
        kick = std::max(0.0, kick - kKickDecay);
        if (flash) --flash;
        aiming = active;
        if (aiming) angle = a;
        if (shot) flash = kFlashFrames;   // user 2026-11-29: flash kept, no shot kick (shake)
    }
    // Integer offset; keeps the previous pixel while within kHold so a stick
    // resting on a step boundary cannot make the sprite shimmer.
    void place(double radius) {
        const auto o = orbit(angle, radius + kick);
        const bool keep = std::fabs(o.x - ox) < kHold && std::fabs(o.y - oy) < kHold;
        if (!keep) { ox = int(std::lround(o.x)); oy = int(std::lround(o.y)); }
    }
};

// Torso centre of a live player in frame pixels. `ram` is the 0x01000000
// window as 16-bit words at bit addresses (TMS34010). Owners as in
// gsp place_player_shot and host observe_effect_scene.
struct Pivot { bool valid = false; int x = 0, y = 0; std::uint32_t torso = 0; };
inline Pivot torso_pivot(const std::vector<std::uint16_t>& ram, int player, int camera_x, int camera_y) {
    Pivot p;
    auto word = [&](std::uint32_t a) -> std::uint32_t {
        const std::uint32_t i = (a - 0x01000000u) >> 4;
        return a >= 0x01000000u && i < ram.size() ? ram[i] : 0u;
    };
    auto longword = [&](std::uint32_t a) { return word(a) | (word(a + 16) << 16); };
    auto byte = [&](std::uint32_t a) { return (word(a) >> (a & 8)) & 255u; };
    if (player < 0 || player > 1) return p;
    const std::uint32_t proc = longword(0x010de2b0u + std::uint32_t(player) * 32);
    if ((proc & 15) || proc < 0x01000000u || proc > 0x010ffde0u || word(proc + 0x20) != 247u + unsigned(player) ||
        byte(proc + 0x1d8) != unsigned(player) + 1)
        return p;
    if (byte(proc + 0x208) | byte(proc + 0x210)) return p;   // ROBO.KILL_PLYR DEAD field
    const std::uint32_t torso = longword(0x010dd780u + std::uint32_t(player) * 32);
    if ((torso & 15) || torso < 0x01000000u || word(torso + 0x150) != 0x4101u + unsigned(player)) return p;
    const int w = int(word(torso + 0xf0)), h = int(word(torso + 0x100));
    if (w < 1 || h < 1 || w > 64 || h > 64) return p;
    p.x = int(std::int16_t(word(torso + 0x70))) - camera_x + w / 2;
    p.y = int(std::int16_t(word(torso + 0x90))) - camera_y + h / 2;
    p.torso = torso;
    p.valid = true;
    return p;
}

struct Pixel { int x, y; std::uint32_t rgb; };
inline constexpr std::array<std::uint32_t, 2> kMain{0xff3b30u, 0x2f8bffu}, kHigh{0xffe27au, 0xbff6ffu};

inline std::uint32_t dimmed(std::uint32_t c) { return (c >> 1) & 0x7f7f7fu; }

// Rasterise one crosshair centred on (cx, cy) with a 1 px black outline
// (8-neighbour). Outline first, so pixel order is back to front.
inline void rasterise(Style s, int player, int cx, int cy, bool dim, bool flash, std::vector<Pixel>& out) {
    const Bitmap b = bitmap(s);
    if (!b.rows || player < 0 || player > 1) return;
    const int x0 = cx - b.w / 2, y0 = cy - b.h / 2;
    auto ink = [&](int r, int c) { return r >= 0 && r < b.h && c >= 0 && c < b.w && b.rows[r][c] != '.'; };
    for (int r = -1; r <= b.h; ++r)
        for (int c = -1; c <= b.w; ++c) {
            if (ink(r, c)) continue;
            bool edge = false;
            for (int dr = -1; dr <= 1 && !edge; ++dr)
                for (int dc = -1; dc <= 1 && !edge; ++dc) edge = ink(r + dr, c + dc);
            if (edge) out.push_back({x0 + c, y0 + r, 0});
        }
    for (int r = 0; r < b.h; ++r)
        for (int c = 0; c < b.w; ++c) {
            const char k = b.rows[r][c];
            if (k == '.') continue;
            std::uint32_t rgb = k == 'X' ? (flash ? kHigh[player] : kMain[player]) : (flash ? 0xffffffu : kHigh[player]);
            out.push_back({x0 + c, y0 + r, dim ? dimmed(rgb) : rgb});
        }
}

} // namespace stv::host::crosshair
