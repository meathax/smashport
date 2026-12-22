#pragma once
// Playable characters (presentation only). Character 0 is the retail contestant, who also
// wears the outfit styles (outfits.hpp). Every other character is a pack from
// character_packs.inc (newchar/tools/export_pack.py): palette pens plus pen edits authored
// against the retail contestant frames. At runtime the edits are applied to the frames of the
// player's own L8 ROM, each one only if its retail pixels match the CRC the art was made
// against, into a private copy of the DMA graphics that Machine::dma_draw reads for that
// player's palette bank. Game state, RAM, replays and netplay hashes never change.
#include "stv/gsp/machine.hpp"
#include "stv/host/character_calls.hpp"
#include "stv/host/outfits.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace stv::host::character {

#include "stv/host/character_packs.inc"

inline constexpr int kCount = 1 + kPackCount;
constexpr bool calls_match_packs() {
    if (kCallsCount != kPackCount) return false;
    for (int i = 0; i < kPackCount; ++i) if (!same_text(kCalls[i].id, kPack[i].id)) return false;
    return true;
}
static_assert(calls_match_packs(), "character_calls.hpp needs one row per pack, in kPack order");
inline bool valid(int c) { return c >= 0 && c < kCount; }
inline const char* id(int c) { return c > 0 && c < kCount ? kPack[c - 1].id : "contestant"; }
inline const char* name(int c) { return c > 0 && c < kCount ? kPack[c - 1].name : "THE CONTESTANT"; }
inline const char* tagline(int c) {
    return c > 0 && c < kCount ? kPack[c - 1].tagline : "Total carnage! I love it!";
}
inline bool has_styles(int c) { return c == 0; }   // outfits recolour the retail suit only
inline int cycle(int c, int delta) { return ((std::clamp(c, 0, kCount - 1) + (delta < 0 ? kCount - 1 : 1)) % kCount); }

inline std::uint32_t crc32(const std::uint8_t* p, std::size_t n) {
    static const std::array<std::uint32_t, 256> kTable = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xffffffffu;
    for (std::size_t i = 0; i < n; ++i)
        c = kTable[(c ^ p[i]) & 0xffu] ^ (c >> 8);
    return ~c;
}

// A contestant frame as the L8 ROM stores it: header fields and the gfx byte offset of row 0.
struct RomFrame { int w = 0, h = 0, ax = 0, ay = 0, stride = 0; std::size_t off = 0; bool ok = false; };
inline RomFrame rom_frame(const gsp::Machine& m, int f) {
    if (f < 0 || f >= kPackFrames) return {};
    struct Cache {
        std::uint64_t revision = ~0ull;
        std::size_t size = 0;
        std::array<RomFrame, kPackFrames> frames{};
        std::array<std::uint8_t, kPackFrames> valid{};
    };
    static Cache cache;
    if (cache.revision != m.static_revision || cache.size != m.gfx.size()) {
        cache.revision = m.static_revision;
        cache.size = m.gfx.size();
        cache.valid.fill(0);
    }
    if (cache.valid[std::size_t(f)]) return cache.frames[std::size_t(f)];
    RomFrame r;
    auto word = [&](std::uint32_t a) -> std::uint32_t {
        const std::uint32_t i = (a - 0xff800000u) >> 4;
        return a >= 0xff800000u && i < m.prog.size() ? m.prog[i] : 0u;
    };
    const auto& pf = kPackFrame[f];
    r.w = int(word(pf.header)); r.h = int(word(pf.header + 0x10));
    r.ax = std::int16_t(word(pf.header + 0x20)); r.ay = std::int16_t(word(pf.header + 0x30));
    std::uint32_t src = word(pf.header + 0x40) | (word(pf.header + 0x50) << 16);
    if (src >= 0x02000000u) src -= 0x02000000u;
    r.off = src >> 3;
    r.stride = (r.w + 3) & ~3;
    if (r.w == pf.w && r.h == pf.h && r.off + std::size_t(r.stride) * std::size_t(r.h) <= m.gfx.size()) {
        static std::vector<std::uint8_t> px;
        px.resize(std::size_t(r.w) * std::size_t(r.h));
        for (int y = 0; y < r.h; ++y)
            std::copy_n(m.gfx.begin() + std::ptrdiff_t(r.off + std::size_t(y) * std::size_t(r.stride)), r.w, px.begin() + std::ptrdiff_t(y * r.w));
        r.ok = crc32(px.data(), px.size()) == pf.crc;
    }
    cache.frames[std::size_t(f)] = r;
    cache.valid[std::size_t(f)] = 1;
    return r;
}

// Pack pens as staged in the player's bank. Player 1's bank (NUP1, bank 0) is shared with
// world art: the arena floor fill is its pen 61, and the attract/game-over screens draw its
// pen 59. Rewriting those pens recoloured the whole floor (Richard Simmons' white sneakers on
// pen 61 turned it white). Packs keep their authored layout; these two pens move to pens 45
// and 25, which no retail contestant frame, no pack and no world art in either player bank
// uses (all 61 stage routes plus attract and game over sampled in both banks).
inline constexpr std::uint8_t stage_pen(std::uint8_t pen) {
    return pen == 61 ? std::uint8_t(45) : pen == 59 ? std::uint8_t(25) : pen;
}

// The DMA graphics with character c's frames applied (null for the retail contestant).
// Cached per character and per ROM data revision.
inline std::shared_ptr<const std::vector<std::uint8_t>> gfx(const gsp::Machine& m, int c) {
    if (c <= 0 || c >= kCount || m.gfx.empty()) return nullptr;
    struct Entry { std::uint64_t revision = ~0ull; std::size_t size = 0; std::shared_ptr<const std::vector<std::uint8_t>> art; };
    static std::array<Entry, kCount> cache;
    auto& e = cache[std::size_t(c)];
    if (e.art && e.revision == m.static_revision && e.size == m.gfx.size()) return e.art;
    auto art = std::make_shared<std::vector<std::uint8_t>>(m.gfx);
    const Pack& pk = kPack[c - 1];
    for (int f = 0; f < kPackFrames; ++f) {
        const RomFrame r = rom_frame(m, f);
        if (!r.ok) continue;   // not the retail art the edits were made for: keep retail
        for (std::uint32_t k = pk.first[f]; k < pk.first[f + 1]; ++k) {
            const int at = pk.edits[k].at, x = at % r.w, y = at / r.w;
            (*art)[r.off + std::size_t(y) * std::size_t(r.stride) + std::size_t(x)] = stage_pen(pk.edits[k].pen);
        }
    }
    e = {m.static_revision, m.gfx.size(), std::move(art)};
    return e.art;
}

// Character colours into a 64-pen bank of the display pens; player p (0/1) adds the
// character's player-2 colours (e.g. a different outfit colour) when it has them.
inline void apply_palette(std::span<std::uint32_t> pens, int bank, int c, int p = 0) {
    if (c <= 0 || c >= kCount || bank < 0 || std::size_t(bank) + 64 > pens.size()) return;
    const Pack& pk = kPack[c - 1];
    for (int i = 0; i < pk.pen_count; ++i) pens[std::size_t(bank) + stage_pen(pk.pens[i].pen)] = pk.pens[i].rgb;
    if ((p & 1) && pk.pens2)
        for (int i = 0; i < pk.pen2_count; ++i) pens[std::size_t(bank) + stage_pen(pk.pens2[i].pen)] = pk.pens2[i].rgb;
}

// The 64-colour retail palette of player p (NUP1 / NUP2 in the L8 program) with character c
// and, for the contestant, outfit style s applied: what the preview draws with.
inline std::array<std::uint32_t, 64> palette(const gsp::Machine& m, int p, int c, int s) {
    std::array<std::uint32_t, 64> pal{};
    const std::uint32_t base = outfit::kNup[p & 1];
    for (int i = 0; i < 64; ++i) {
        const std::uint32_t a = base + 16u * std::uint32_t(i + 1);
        const std::uint16_t v = a >= 0xff800000u && ((a - 0xff800000u) >> 4) < m.prog.size() ? m.prog[(a - 0xff800000u) >> 4] : 0;
        auto ch5 = [](unsigned f) { return (f << 3) | (f >> 2); };
        pal[std::size_t(i)] = (ch5((v >> 10) & 31u) << 16) | (ch5((v >> 5) & 31u) << 8) | ch5(v & 31u);
    }
    if (c == 0) outfit::apply(pal, 0, s);
    else apply_palette(pal, 0, c, p);
    return pal;
}

// Frame index by stored direction and role: run legs (step n), shooting-stance legs, or the
// torso of a weapon block. -1 when the ROM has no such frame.
inline int find_frame(int kind, int dir, int block, int n = 0) {
    int seen = 0;
    for (int f = 0; f < kPackFrames; ++f) {
        const auto& pf = kPackFrame[f];
        if (pf.kind != kind || pf.dir != dir || (kind == 2 && pf.block != block)) continue;
        if (seen++ == n) return f;
    }
    return -1;
}
inline int run_steps(int dir) { int n = 0; while (find_frame(0, dir, 0, n) >= 0) ++n; return n; }
inline int torso_steps(int dir, int block) { int n = 0; while (find_frame(2, dir, block, n) >= 0) ++n; return n; }
// Pen 1 in a legs frame is the retail drop-shadow dither (the "blob"), not the body; torso
// frames also use pen 1 for gun bodies, so only legs frames drop it.
inline bool shadow_pen(int kind, std::uint8_t pen) { return (kind == 0 || kind == 1) && pen == 1; }
// Sole row (lowest body row, shadow excluded) of a direction's planted stance (the
// shooting-stance legs frame), relative to the object point. The run cycle's lowest toe is up
// to 5 rows lower than the planted feet, so it must not be used for placement. Identical for
// every character because packs never move retail geometry.
inline int foot_row(const gsp::Machine& m, int dir) {
    int f = find_frame(1, dir, 0);
    if (f < 0) f = find_frame(0, dir, 0);
    const RomFrame r = rom_frame(m, f);
    if (f < 0 || !r.ok) return 50;
    for (int y = r.h - 1; y >= 0; --y)
        for (int x = 0; x < r.w; ++x) {
            const std::uint8_t pen = m.gfx[r.off + std::size_t(y) * std::size_t(r.stride) + std::size_t(x)];
            if (pen && !shadow_pen(1, pen)) return y - r.ay;
        }
    return 50;
}

inline constexpr int kWeaponBlocks = 6;
inline constexpr const char* kWeaponName[kWeaponBlocks] = {"MACHINE GUN", "STANDARD GUN", "SPREAD GUN",
                                                             "GRENADE LAUNCHER", "HEAVY GUN", "BUZZ SAW"};

// Character c's pen edits by gfx offset: what gfx() writes, without its 8 MB copy of the ROM.
// The menus draw every character once; only characters in play need the full copy.
struct ArtEdit { std::uint32_t at; std::uint8_t pen; };
inline const std::vector<ArtEdit>& art_edits(const gsp::Machine& m, int c) {
    struct Entry { std::uint64_t revision = ~0ull; std::size_t size = 0; std::vector<ArtEdit> edits; };
    static std::array<Entry, kCount> cache;
    static const std::vector<ArtEdit> none;
    if (c <= 0 || c >= kCount || m.gfx.empty()) return none;
    auto& e = cache[std::size_t(c)];
    if (e.revision == m.static_revision && e.size == m.gfx.size()) return e.edits;
    std::vector<ArtEdit> edits;
    const Pack& pk = kPack[c - 1];
    for (int f = 0; f < kPackFrames; ++f) {
        const RomFrame r = rom_frame(m, f);
        if (!r.ok) continue;
        for (std::uint32_t k = pk.first[f]; k < pk.first[f + 1]; ++k) {
            const int at = pk.edits[k].at, x = at % r.w, y = at / r.w;
            edits.push_back({std::uint32_t(r.off + std::size_t(y) * std::size_t(r.stride) + std::size_t(x)), stage_pen(pk.edits[k].pen)});
        }
    }
    // Frames can share ROM art; as in gfx(), the last edit of a byte stands.
    std::stable_sort(edits.begin(), edits.end(), [](const ArtEdit& a, const ArtEdit& b) { return a.at < b.at; });
    std::size_t n = 0;
    for (const ArtEdit& a : edits)
        if (n && edits[n - 1].at == a.at) edits[n - 1] = a;
        else edits[n++] = a;
    edits.resize(n);
    edits.shrink_to_fit();
    e = {m.static_revision, m.gfx.size(), std::move(edits)};
    return e.edits;
}

// Draw frame f of character c for player p into an RGB canvas at (x, y) = the object's
// world position (the frame's anchor lands there), scaled by k, mirrored for right-facing
// views. Pen 0 is transparent; keep_shadow = false drops the legs' drop-shadow dither.
inline void draw_frame(const gsp::Machine& m, int c, const std::array<std::uint32_t, 64>& pal, int f,
                       std::vector<std::uint32_t>& canvas, int cw, int ch, int x, int y, int k, bool mirror,
                       bool keep_shadow = true) {
    const RomFrame r = rom_frame(m, f);
    if (!r.ok) return;
    const auto& edits = art_edits(m, c);
    auto edit = std::lower_bound(edits.begin(), edits.end(), r.off, [](const ArtEdit& a, std::size_t at) { return a.at < at; });
    for (int j = 0; j < r.h; ++j)
        for (int i = 0; i < r.w; ++i) {
            const std::size_t at = r.off + std::size_t(j) * std::size_t(r.stride) + std::size_t(i);
            while (edit != edits.end() && edit->at < at) ++edit;
            const std::uint8_t pen = edit != edits.end() && edit->at == at ? edit->pen : m.gfx[at];
            if (!pen || (!keep_shadow && shadow_pen(kPackFrame[f].kind, pen))) continue;
            const int sx = mirror ? x + r.ax - i : x - r.ax + i, sy = y - r.ay + j;   // anchor (ax, ay) sits on (x, y)
            for (int b = 0; b < k; ++b)
                for (int a = 0; a < k; ++a) {
                    const int px = sx * k + a, py = sy * k + b;
                    if (px >= 0 && py >= 0 && px < cw && py < ch) canvas[std::size_t(py) * std::size_t(cw) + std::size_t(px)] = pal[pen & 63];
                }
        }
}

}  // namespace stv::host::character
