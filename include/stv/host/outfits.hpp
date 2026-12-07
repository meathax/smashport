#pragma once
// Contestant outfits (presentation only): recolour the player's suit at display
// time. The retail player palettes NUP1/NUP2 (L8 FFFC6160 / FFFC6570, 64
// colours each, loaded by GETFPAL into the torso object's OPAL) differ in the
// suit ramp (entries 4..10) and the skin/accent entries; only the seven suit
// entries are replaced, so skin, gun and outline stay retail. Every style is free to
// pick in OPTIONS > CHARACTER (character_select_win.hpp); `need` is unused history.
// Game state and replays are never touched.
#include "stv/gsp/object_lifecycle.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace stv::host::outfit {

struct Outfit { const char* name; std::uint32_t rgb; int need; };
inline constexpr std::array<Outfit, 14> kOutfits{{
    {"CLASSIC", 0x000000u, 0},        {"GOLD RUSH", 0xffc21eu, 25},    {"TOXIC WASTE", 0x5cff3cu, 60},
    {"ROYAL FLUSH", 0x9a4dffu, 100},  {"HOT PINK", 0xff4fb4u, 150},    {"MIDNIGHT", 0x4a5c9au, 210},
    {"CHROME", 0xd8dde8u, 280},       {"INFERNO", 0xff6a10u, 360},     {"PRIME TIME", 0x20e0d0u, 450},
    {"ULTRAVIOLET", 0xc040ffu, 550},  {"EMERALD", 0x10c060u, 650},     {"BLOOD MONEY", 0xd01828u, 760},
    {"PLATINUM", 0xf0f4ffu, 880},     {"GRAND CHAMPION", 0xffe070u, 1000},
}};
inline constexpr int kSuitFirst = 4, kSuitCount = 7;
inline constexpr std::uint32_t kNup[2] = {0xfffc6160u, 0xfffc6570u};   // P1, P2 palette headers (count word first)

// Seven-step suit ramp, dark to light like the retail ramp, highlights toward white.
inline std::uint32_t ramp(std::uint32_t rgb, int i) {
    static constexpr int lum[kSuitCount] = {58, 80, 104, 130, 168, 212, 255};
    static constexpr int white[kSuitCount] = {0, 0, 0, 0, 12, 36, 72};
    auto ch = [&](int s) {
        int v = int((rgb >> s) & 255u) * lum[i] / 255;
        v += (255 - v) * white[i] / 255;
        return std::uint32_t(std::clamp(v, 0, 255)) << s;
    };
    return ch(16) | ch(8) | ch(0);
}
inline bool valid(int outfit) { return outfit > 0 && outfit < int(kOutfits.size()); }
inline void apply(std::span<std::uint32_t> pens, int bank, int outfit) {
    if (!valid(outfit) || bank < 0 || std::size_t(bank + kSuitFirst + kSuitCount) > pens.size()) return;
    for (int i = 0; i < kSuitCount; ++i) pens[std::size_t(bank + kSuitFirst + i)] = ramp(kOutfits[std::size_t(outfit)].rgb, i);
}
// Palette bank (pen base) of the player's torso object (PLYROBJS 010DD780h + 32*p, OPAL +110h), or -1.
// The bank counts only while the palette allocator (PALL.ASM GETFPAL; SYS.RBO: PALRAM 010853F0h,
// 32 entries of PALRSIZ 48 bits, PALID long first) still holds this player's NUP1/NUP2 there. Between
// rooms the game frees the player palettes while the switched-off torso keeps its stale OPAL; that
// bank then belongs to the scrolling room art, which the character colours must not repaint.
inline int player_bank(std::span<const std::uint16_t> ram, int p) {
    auto word = [&](std::uint32_t a) -> std::uint32_t {
        const std::uint32_t i = (a - 0x01000000u) >> 4;
        return a >= 0x01000000u && i < ram.size() ? ram[i] : 0u;
    };
    const std::uint32_t at = 0x010dd780u + 32u * std::uint32_t(p);
    const std::uint32_t node = word(at) | (word(at + 16) << 16), off = node - gsp::object_pool_base;
    if (node < gsp::object_pool_base || off % gsp::object_stride || off / gsp::object_stride >= gsp::object_slots) return -1;
    const unsigned pal = word(node + 0x110);
    const int bank = int((pal & 0xf00u) | ((pal >> 8) & 0xc0u));
    // FINDPAL's YUNIT colour map: palette number bits 0-3 -> bank bits 8-11, bits 4-5 -> bits 6-7.
    const std::uint32_t number = ((std::uint32_t(bank) >> 8) & 15u) | ((std::uint32_t(bank) >> 6 & 3u) << 4);
    const std::uint32_t entry = 0x010853f0u + 48u * number;
    if (number >= 32u || (word(entry) | (word(entry + 16) << 16)) != kNup[p & 1]) return -1;
    return bank;
}
// Next style (delta +-1), wrapping. Every style is available.
inline int cycle(int current, int delta) {
    const int n = int(kOutfits.size());
    return (std::clamp(current, 0, n - 1) + (delta < 0 ? n - 1 : 1)) % n;
}

}  // namespace stv::host::outfit
