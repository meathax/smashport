#pragma once
#include "stv/host/button_prompts.hpp"
#include <cstdlib>
// Widescreen game-show presentation: combo meter, prize cash
// bursts, the room-clear show and the instant-replay studio monitor.
//
// Host presentation only. Inputs are read-only RAM observations and object
// lifecycle events from the confirmed machine; nothing here writes machine
// state, feeds rollback, replays or score proofs. Everything is drawn 1:1 in
// game pixels into a colour-keyed canvas (kKey = transparent).
#include "stv/gsp/object_lifecycle.hpp"
#include "stv/gsp/variants.hpp"
#include "stv/host/character_calls.hpp"
#include "stv/host/pixel_font_data.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace stv::host::show {

inline constexpr std::uint32_t kKey = 0xff00ffu;      // overlay clear key, never drawn
inline constexpr std::uint32_t kGlassKey = 0xff0080u; // overlay glass key, never drawn

// ------------------------------------------------------------------ canvas
// Keyed game-pixel canvas over external storage (a DIB section on Windows).
// Dirty 16x16 tiles let the presenter blit only what was drawn.
struct Canvas {
    static constexpr int kTile = 16;
    int w = 0, h = 0, tw = 0, th = 0;
    std::uint32_t* px = nullptr;
    std::vector<std::uint8_t> dirty, stale;
    void bind(std::uint32_t* storage, int width, int height) {
        px = storage; w = width; h = height;
        tw = (w + kTile - 1) / kTile; th = (h + kTile - 1) / kTile;
        dirty.assign(std::size_t(tw) * th, 0); stale = dirty;
        if (px) std::fill(px, px + std::size_t(w) * h, kKey);
    }
    // Clear what the previous frame drew, then start a new dirty set.
    void begin() {
        if (!px) return;
        for (int ty = 0; ty < th; ++ty)
            for (int tx = 0; tx < tw; ++tx) {
                if (!dirty[std::size_t(ty) * tw + tx]) continue;
                const int x1 = std::min(w, (tx + 1) * kTile), y1 = std::min(h, (ty + 1) * kTile);
                for (int y = ty * kTile; y < y1; ++y) std::fill(px + std::size_t(y) * w + tx * kTile, px + std::size_t(y) * w + x1, kKey);
            }
        std::fill(dirty.begin(), dirty.end(), std::uint8_t(0));
    }
    void put(int x, int y, std::uint32_t c) {
        if (!px || unsigned(x) >= unsigned(w) || unsigned(y) >= unsigned(h) || c == kKey || c == kGlassKey) return;
        px[std::size_t(y) * w + x] = c;
        dirty[std::size_t(y / kTile) * tw + x / kTile] = 1;
    }
    void fill(int x, int y, int fw, int fh, std::uint32_t c) {
        for (int j = 0; j < fh; ++j) for (int i = 0; i < fw; ++i) put(x + i, y + j, c);
    }
    std::uint32_t at(int x, int y) const {
        return px && unsigned(x) < unsigned(w) && unsigned(y) < unsigned(h) ? px[std::size_t(y) * w + x] : kKey;
    }
    bool any() const { return std::find(dirty.begin(), dirty.end(), std::uint8_t(1)) != dirty.end(); }
};

// ------------------------------------------------------------------ text
inline int text_width(std::string_view s, int scale) { return int(s.size()) * 8 * scale; }
// 8x8 pixel font, `scale` game pixels per font pixel, with an `outline` pixel ring.
inline void text8(Canvas& c, std::string_view s, int x, int y, int scale, std::uint32_t color, std::uint32_t outline,
                  int ring = 1) {
    for (int pass = 0; pass < 2; ++pass)
        for (std::size_t i = 0; i < s.size(); ++i) {
            const unsigned ch = unsigned(static_cast<unsigned char>(s[i]));
            if (ch < 32 || ch > 126) continue;
            const auto& g = kPixelFont8x8[ch - 32];
            for (int r = 0; r < 8; ++r)
                for (int b = 0; b < 8; ++b) {
                    if (!(g[r] & (0x80 >> b))) continue;
                    const int gx = x + (int(i) * 8 + b) * scale, gy = y + r * scale;
                    if (pass == 0) c.fill(gx - ring, gy - ring, scale + 2 * ring, scale + 2 * ring, outline);
                    else c.fill(gx, gy, scale, scale, color);
                }
        }
}
// Compact 3x5 font (digits, A-Z, common punctuation; lowercase 'x' is a
// times sign, other lowercase prints as capitals) for popups, call-outs,
// item labels and the combo meter. Unknown characters keep their advance.
inline const std::uint8_t* small_glyph(char ch) {
    static constexpr std::uint8_t digits[10][5] = {{7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
                                                   {7,4,7,1,7},{7,4,7,5,7},{7,1,2,2,2},{7,5,7,5,7},{7,5,7,1,7}};
    static constexpr std::uint8_t letters[26][5] = {
        {2,5,7,5,5},{6,5,6,5,6},{3,4,4,4,3},{6,5,5,5,6},{7,4,6,4,7},{7,4,6,4,4},{3,4,5,5,3},{5,5,7,5,5},
        {7,2,2,2,7},{1,1,1,5,2},{5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{6,5,5,5,5},{2,5,5,5,2},{6,5,6,4,4},
        {2,5,5,6,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},{5,5,5,5,7},{5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},
        {5,5,2,2,2},{7,1,2,4,7}};
    static constexpr std::uint8_t plus[5] = {0,2,7,2,0}, times[5] = {0,5,2,5,0};
    struct Punct { char c; std::uint8_t g[5]; };
    static constexpr Punct punct[] = {
        {'!',{2,2,2,0,2}},{'?',{6,1,2,0,2}},{'.',{0,0,0,0,2}},{',',{0,0,0,2,4}},{'\'',{2,2,0,0,0}},
        {'-',{0,0,7,0,0}},{':',{0,2,0,2,0}},{'=',{0,7,0,7,0}},{'/',{1,1,2,4,4}},{'$',{3,6,2,3,6}},
        {'%',{5,1,2,4,5}},{'<',{1,2,4,2,1}},{'>',{4,2,1,2,4}},{'^',{2,5,0,0,0}},{'(',{1,2,2,2,1}},
        {')',{4,2,2,2,4}},{'#',{5,7,5,7,5}},{'&',{2,5,2,5,3}},{'*',{5,2,7,2,5}},{'"',{5,5,0,0,0}}};
    if (ch >= '0' && ch <= '9') return digits[ch - '0'];
    if (ch == '+') return plus;
    if (ch == 'x') return times;
    if (ch >= 'a' && ch <= 'z') ch = char(ch - 'a' + 'A');
    if (ch >= 'A' && ch <= 'Z') return letters[ch - 'A'];
    for (const auto& p : punct) if (p.c == ch) return p.g;
    return nullptr;
}
inline int small_width(std::string_view s, int scale) { return s.empty() ? 0 : (int(s.size()) * 4 - 1) * scale; }
inline void text_small(Canvas& c, std::string_view s, int x, int y, int scale, std::uint32_t color, std::uint32_t outline) {
    for (int pass = 0; pass < 2; ++pass)
        for (std::size_t i = 0; i < s.size(); ++i) {
            const auto* g = small_glyph(s[i]);
            if (!g) continue;
            for (int r = 0; r < 5; ++r)
                for (int b = 0; b < 3; ++b) {
                    if (!(g[r] & (4 >> b))) continue;
                    const int gx = x + (int(i) * 4 + b) * scale, gy = y + r * scale;
                    if (pass == 0) c.fill(gx - 1, gy - 1, scale + 2, scale + 2, outline);
                    else c.fill(gx, gy, scale, scale, color);
                }
        }
}

// ------------------------------------------------------------------ inputs
inline std::int64_t bcd(std::uint32_t v) {
    std::int64_t n = 0;
    for (int i = 7; i >= 0; --i) {
        const unsigned d = (v >> (i * 4)) & 15;
        if (d > 9) return -1;
        n = n * 10 + d;
    }
    return n;
}

struct Kill { float x, y; };                 // world pixels (camera added back on use)
constexpr int kReplayMinKills = 6;

constexpr bool replay_boss_room(std::uint32_t room) {
    return room == 0x0000000au || room == 0x00010007u ||
           room == 0x00020007u || room == 0x00020015u;
}
constexpr bool replay_first_room(std::uint32_t room) {
    return (room & 0xffffu) <= 1u;
}
constexpr bool replay_excluded_room(std::uint32_t room) {
    return replay_boss_room(room) || replay_first_room(room);
}
struct Prize { float x, y; bool key; const char* name = nullptr; };   // name: what was collected (item-name label)
struct CompanionTag {
    int x = 0, y = 0;
    std::uint32_t edge = 0;
    const char* name = nullptr;
    int character = 0;
    int slot = -1;
    bool standing = false;
};
struct Box { int x = 0, y = 0, w = 0, h = 0; bool valid = false; };
struct Rect { int x = 0, y = 0, w = 0, h = 0; };

struct Frame {
    bool live = false;                        // Widescreen arena, game state 10h
    std::uint64_t frame = 0;
    int width = 0, height = 0, camera_x = 0, camera_y = 0;
    std::uint32_t room = 0;
    std::array<std::int64_t, 2> score{-1, -1};
    std::array<bool, 2> player{};
    std::array<int, 2> px{}, py{};            // torso centre, frame pixels
    std::array<Box, 2> panel{};               // score panels (HUD), frame pixels
    std::array<int, 2> lives{-1, -1};         // PLIVES low byte; -1 = unknown
    bool exit_open = false;                   // ROBO.SUBARW exit arrow is displayed
    float door_x = 0, door_y = 0;
    std::vector<Kill> kills;
    std::vector<Prize> prizes;
    std::vector<Kill> spawns;                 // enemies inserted this frame (world pixels)
    // Widescreen scoring owner (host copies it from the Machine; not in RAM).
    std::array<std::uint64_t, 2> chain_frame{};
    std::array<int, 2> chain_kills{}, chain_bonus{};
    std::uint64_t report_frame = 0;
    std::array<int, 2> bonus_nodeath{}, bonus_fast{}, bonus_chain{};
    int par = 0, elapsed = 0;                 // frames; par 0 = no open room
    bool money = false;
    int season = 0;
    std::array<bool, 2> last_shots{}, brush{}; // last meter segment / enemy within 3 px
    std::array<CompanionTag, 6> companions{};  // underfoot name plates: AI companions (character) and players 3/4 ("P3"/"P4")
    int companion_count = 0;
};

struct Options {
    bool popups = true, room_clear = true, prizes = true, replay = true; bool reduce_flashing = false;
    int callouts = 2;   // announcer: 0 off, 1 rarely, 2 normal, 3 frequent
    bool item_names = true;   // name label for every collected item; own toggle, never muted by the announcer
    std::array<int, 2> character{};   // each player's character (characters.hpp); 0 keeps the announcer's lines
};

// Object lifecycle intake (Machine::on_object on the confirmed machine).
// Records kills and collected prizes with their world positions once per slot.
class EventLog {
public:
    using Word = std::uint16_t;
    static bool killable(std::uint16_t oid) {   // matches achievement_detail::killable
        if (oid == 0x0800 || oid == 0x0b00 || oid == 0x0e00) return true;
        if ((oid & 0xe000) != 0x8000) return false;
        switch ((oid >> 8) & 31) {
        case 3: case 4: case 6: case 8: case 9: case 11: case 14: case 16: case 17: return true;
        default: return false;
        }
    }
    void observe(std::span<const Word> ram, gsp::ObjectEvent event, std::uint32_t node, std::uint32_t partner) {
        const int slot = slot_of(node);
        if (slot < 0) return;
        auto word = [&](std::uint32_t a) -> std::uint32_t {
            const std::uint32_t i = (a - 0x01000000u) >> 4;
            return a >= 0x01000000u && i < ram.size() ? ram[i] : 0u;
        };
        auto centre = [&](float& x, float& y) {
            x = float(std::int16_t(word(node + 0x70))) + float(word(node + 0xf0)) * .5f;
            y = float(std::int16_t(word(node + 0x90))) + float(word(node + 0x100)) * .5f;
        };
        switch (event) {
        case gsp::ObjectEvent::Insert: {
            killed_[std::size_t(slot)] = false;
            if (killable(std::uint16_t(word(node + 0x150))) && spawns_.size() < 64) { Kill k{}; centre(k.x, k.y); spawns_.push_back(k); }
            return;
        }
        case gsp::ObjectEvent::Retag: {
            const auto old = std::uint16_t(word(node + 0x150)), now = std::uint16_t(partner);
            // SHOTS.ASM SENDCRNR / TPZ: a collected key, prize or cash retags to CLSNEUT|TYPNEUT.
            if (now == 0 && (old & 0xff00) == 0x0c00) {
                const unsigned sub = old & 0xff;
                if (sub == 0x08 || (sub >= 0x0b && sub <= 0x0f)) {
                    Prize p{}; centre(p.x, p.y); p.key = sub == 0x08;
                    p.name = collected_name(sub, word(0x010eb610u));   // CIRCUIT word (0-based)
                    if (prizes_.size() < 32) prizes_.push_back(p);
                }
                return;
            }
            if (killable(old) && !killable(now)) kill(slot, centre);
            return;
        }
        case gsp::ObjectEvent::Retire:
            if (killable(std::uint16_t(word(node + 0x150)))) kill(slot, centre);
            killed_[std::size_t(slot)] = false;
            return;
        case gsp::ObjectEvent::SmartBombVictim:
            if (killable(std::uint16_t(word(node + 0x150)))) kill(slot, centre);
            return;
        default: return;
        }
    }
    // SHOTS.ASM TLST: the three prizes of each circuit (TTXT / T2TXT / T3TXT, by SUBPZ1..3).
    static const char* collected_name(unsigned sub, std::uint32_t circuit) {
        static constexpr const char* kPrize[3][3] = {{"TOASTER", "NEW CAR", "VCR"},
                                                     {"TV SET", "LUGGAGE", "VACATION TRIP"},
                                                     {"HOME GYM", "MICROWAVE", "MEAT"}};
        if (sub == 0x08) return "KEY";
        if (sub >= 0x0b && sub <= 0x0d) return kPrize[circuit < 3 ? circuit : 0][sub - 0x0b];
        return "CASH";
    }
    void take(Frame& f) {
        f.kills.swap(kills_); kills_.clear();
        f.prizes.swap(prizes_); prizes_.clear();
        f.spawns.swap(spawns_); spawns_.clear();
    }
    void reset() { kills_.clear(); prizes_.clear(); spawns_.clear(); killed_.fill(false); }

private:
    static int slot_of(std::uint32_t node) {
        const auto off = node - gsp::object_pool_base;
        if (node < gsp::object_pool_base || off % gsp::object_stride || off / gsp::object_stride >= gsp::object_slots) return -1;
        return int(off / gsp::object_stride);
    }
    template <class F> void kill(int slot, F& centre) {
        if (killed_[std::size_t(slot)]) return;
        killed_[std::size_t(slot)] = true;
        Kill k{}; centre(k.x, k.y);
        if (kills_.size() < 128) kills_.push_back(k);
    }
    std::array<bool, gsp::object_slots> killed_{};
    std::vector<Kill> kills_, spawns_;
    std::vector<Prize> prizes_;
};

// Fill the RAM-owned parts of a Frame (scores, exit arrow, room) from the
// presented machine. `ram` is the 0x01000000 window as bit-addressed words.
inline void observe_ram(std::span<const std::uint16_t> ram, Frame& f) {
    auto word = [&](std::uint32_t a) -> std::uint32_t {
        const std::uint32_t i = (a - 0x01000000u) >> 4;
        return a >= 0x01000000u && i < ram.size() ? ram[i] : 0u;
    };
    auto longword = [&](std::uint32_t a) { return word(a) | (word(a + 16) << 16); };
    // ROBO.EQU PSCORE = PDATA+40h, 32-bit BCD; P1DATA 01086220h, P2DATA 010863E0h.
    f.score = {bcd(longword(0x01086260u)), bcd(longword(0x01086420u))};
    // ROBO.EQU PLIVES = PDATA+140h.
    f.lives = {int(word(0x01086360u) & 0xffu), int(word(0x01086520u) & 0xffu)};
    f.room = (word(0x010eb610u) << 16) | word(0x010eb630u);
    f.camera_x = std::int16_t(word(0x01000280u));
    f.camera_y = std::int16_t(word(0x01000290u));
    f.exit_open = false;
    std::uint32_t node = longword(0x01000040u);
    for (unsigned guard = 0; node && guard < gsp::object_slots; ++guard, node = longword(node)) {
        const auto off = node - gsp::object_pool_base;
        if (node < gsp::object_pool_base || off % gsp::object_stride || off / gsp::object_stride >= gsp::object_slots) break;
        if (word(node + 0x150) != 1) continue;   // ROBO.SUBARW exit arrow
        f.exit_open = true;
        f.door_x = float(std::int16_t(word(node + 0x70)) - f.camera_x) + float(word(node + 0xf0)) * .5f;
        f.door_y = float(std::int16_t(word(node + 0x90)) - f.camera_y) + float(word(node + 0x100)) * .5f;
        break;
    }
    auto byte = [&](std::uint32_t a) { return (word(a & ~15u) >> (a & 15u)) & 0xffu; };
    struct Box4 { int x0, y0, x1, y1; };
    auto box = [&](std::uint32_t n) {
        const int x = std::int16_t(word(n + 0x70)), y = std::int16_t(word(n + 0x90));
        return Box4{x, y, x + int(word(n + 0xf0)), y + int(word(n + 0x100))};
    };
    std::array<Box4, 2> torso{};
    std::array<bool, 2> alive{};
    for (int p = 0; p < 2; ++p) {
        // SCORE meter: stage byte 010DE418h + 8*p runs 1..6 while a weapon lasts (7 = spent);
        // PLYRPRCS 010DE2B0h + 32*p, WPN_TYP +198h.
        const std::uint32_t proc = longword(0x010de2b0u + std::uint32_t(p) * 32u);
        f.last_shots[std::size_t(p)] = proc && word(proc + 0x198) && byte(0x010de418u + std::uint32_t(p) * 8u) == 6;
        const std::uint32_t t = longword(0x010dd780u + std::uint32_t(p) * 32u);   // PLYROBJS torso
        const auto off = t - gsp::object_pool_base;
        alive[std::size_t(p)] = t >= gsp::object_pool_base && !(off % gsp::object_stride) && off / gsp::object_stride < gsp::object_slots;
        if (alive[std::size_t(p)]) torso[std::size_t(p)] = box(t);
        f.brush[std::size_t(p)] = false;
    }
    node = longword(0x01000040u);
    for (unsigned guard = 0; node && guard < gsp::object_slots && (alive[0] || alive[1]); ++guard, node = longword(node)) {
        const auto off = node - gsp::object_pool_base;
        if (node < gsp::object_pool_base || off % gsp::object_stride || off / gsp::object_stride >= gsp::object_slots) break;
        if (!EventLog::killable(std::uint16_t(word(node + 0x150)))) continue;
        const Box4 e = box(node);
        for (int p = 0; p < 2; ++p) {
            if (!alive[std::size_t(p)] || f.brush[std::size_t(p)]) continue;
            const Box4& b = torso[std::size_t(p)];
            const int gx = std::max({e.x0 - b.x1, b.x0 - e.x1, 0}), gy = std::max({e.y0 - b.y1, b.y0 - e.y1, 0});
            if (std::max(gx, gy) <= 3) f.brush[std::size_t(p)] = true;
        }
    }
}

// ------------------------------------------------------------------ palette
inline constexpr std::array<std::uint32_t, 2> kPlayer{0xff3b30u, 0x2f8bffu}, kPlayerLight{0xffe27au, 0xbff6ffu};
inline constexpr std::uint32_t kInk = 0x14081cu;                // outline: deep studio purple-black
inline constexpr std::uint32_t kGold = 0xffd23au, kWhite = 0xffffffu;
inline constexpr std::array<std::uint32_t, 7> kConfetti{0xff3b30u, 0xffe27au, 0x2f8bffu, 0x3ddc84u, 0xff6fd8u, 0xffffffu, 0xff9f1au};

struct Tier { int kills; const char* name; std::uint32_t color; };
inline constexpr std::array<Tier, 6> kTiers{{{5, "", 0xffffffu}, {10, "HOT STREAK", 0xffe27au}, {25, "PRIME TIME", 0xff9f1au},
                                             {50, "RATINGS SPIKE", 0xff3b30u}, {100, "SUPERSTAR", 0xff6fd8u},
                                             {200, "LEGEND", 0x7ffcffu}}};
inline int tier_of(int count) {
    int t = -1;
    for (int i = 0; i < int(kTiers.size()); ++i) if (count >= kTiers[std::size_t(i)].kills) t = i;
    return t;
}

// ------------------------------------------------------------------ announcer
// Every event has a themed phrase bank. Only one call-out is ever on screen and
// a fixed gap follows each one, so the show stays punchy rather than noisy; a
// higher-priority event replaces a waiting one, and each event has its own
// cooldown so the same line does not come round again too soon.
enum class Ev : std::uint8_t {
    Multi1, Multi2, Multi3, Multi4, Multi5,     // fast kill chains
    Tier1, Tier2, Tier3, Tier4, Tier5,          // streak milestones (kTiers 1..5)
    StreakEnd, PointBlank, LongShot, FirstBlood, Cash, Key, Item, Jackpot,
    SpeedClear, CarnageClear, Death, Revenge, Teamwork, Lull, Boom,
    // Weapon/power-up variants, in gsp::Variant order (ids 1..20).
    VarHotLead, VarRicochet, VarWallOfLead, VarShrapnel, VarCluster, VarNapalm, VarTunnel, VarTwinSeekers,
    VarMortar, VarQuake, VarBuzzStorm, VarThrownBlades, VarDoubleTap, VarGoldRush, VarReflector, VarShockwave,
    VarAfterburner, VarBulldozer, VarClone, VarLastStand,
    // Milestones and situations.
    ScoreSixFig, ScoreQuarter, ScoreHalf, ScoreMillion, LeadChange, RoomCentury, RoomBodyCount, Marathon,
    ExitLinger, RoomEntry, ExtraLife, DeathQuick, MoneyMagnet, ShoppingSpree, TestDrive, Survivor,
    FlawlessClear, Camper, CloseCall,
    // Catalogue variants (ids above kVariantEvents), by tier: Normal, Strong, Powerful, Ultra.
    VarNormal, VarStrong, VarPowerful, VarUltra, Count
};
inline constexpr int kVariantEvents = 20;
struct Bank { int priority, cooldown; std::uint32_t color; bool big, global; std::array<const char*, 6> say; };
inline constexpr std::array<Bank, std::size_t(Ev::Count)> kBanks{{
    {3,  900, 0xffe27au, false, false, {"MULTI KILL!", "DOUBLE TROUBLE!", "TWO FOR ONE!", "BUY ONE GET ONE!"}},
    {4,  900, 0xff9f1au, true,  false, {"MEGA KILL!", "KILLING SPREE!", "BIG MONEY!", "MOW 'EM DOWN!"}},
    {5, 1200, 0xff3b30u, true,  false, {"ULTRA KILL!", "RAMPAGE!", "TOTAL CARNAGE!", "MASS DESTRUCTION!"}},
    {6, 1500, 0xff6fd8u, true,  false, {"MONSTER KILL!", "UNSTOPPABLE!", "TOTAL CARNAGE! I LOVE IT!", "OVERKILL!"}},
    {7, 1800, 0x7ffcffu, true,  false, {"LUDICROUS KILL!", "GODLIKE!", "ANNIHILATION!", "WICKED SICK!", "I LOVE IT!"}},
    {2,  600, 0xffe27au, false, false, {"HOT STREAK", "HE'S HEATING UP!", "WARMING UP!", "NOW WE'RE COOKING!"}},
    {4,  600, 0xff9f1au, true,  false, {"PRIME TIME!", "HE'S ON FIRE!", "NOW WE'RE TALKING!", "ON A ROLL!"}},
    {5,  600, 0xff3b30u, true,  false, {"RATINGS SPIKE!", "THE CROWD GOES WILD!", "HE'S ON FIRE!", "SHOWSTOPPER!"}},
    {6,  600, 0xff6fd8u, true,  false, {"SUPERSTAR!", "DOMINATING!", "I LOVE IT!", "WHAT A PERFORMANCE!"}},
    {7,  600, 0x7ffcffu, true,  false, {"LEGEND!", "HALL OF FAME!", "IMMORTAL!", "THE GREATEST OF ALL TIME!"}},
    {4, 1800, 0xffd23au, true,  false, {"WHAT A RUN!", "TOTAL CARNAGE! I LOVE IT!", "SEND IN MORE GUYS!", "TAKE A BOW!"}},
    {3, 1500, 0xff3b30u, false, false, {"FATALITY!", "UP CLOSE AND PERSONAL!", "IN YOUR FACE!", "POINT BLANK!", "BRUTALITY!"}},
    {2, 1800, 0x7ffcffu, false, false, {"LONG SHOT!", "SNIPED!", "FROM DOWNTOWN!", "NOTHING BUT NET!"}},
    {2, 3600, 0xff3b30u, false, false, {"FIRST BLOOD!", "AND WE'RE LIVE!", "LET'S GET IT ON!", "FIGHT!"}},
    {2,  900, 0x3ddc84u, false, false, {"BIG MONEY!", "I'D BUY THAT FOR A DOLLAR!", "CHA-CHING!", "BIG PRIZES!", "CASH GRAB!"}},
    {5,  300, 0xffd23au, true,  false, {"KEY GET!", "ONE STEP CLOSER!", "PLEASURE DOME BOUND!", "UNLOCKED!"}},
    {1, 1200, 0xffd23au, false, false, {"LOCKED AND LOADED!", "NEW TOY!", "GEARED UP!", "THAT'S GONNA LEAVE A MARK!", "BIG PRIZES!"}},
    {4, 1200, 0x3ddc84u, true,  false, {"JACKPOT!", "BIG MONEY! BIG PRIZES!", "BONUS!", "KA-CHING!"}},
    {5, 1800, 0x7ffcffu, true,  true,  {"SPEED DEMON!", "EXPRESS DELIVERY!", "TOO EASY!", "IN RECORD TIME!"}},
    {5, 1800, 0xff3b30u, true,  true,  {"WHAT A MASSACRE!", "TOTAL CARNAGE!", "BLOODBATH!", "EXTERMINATED!"}},
    {6,  600, 0xff6fd8u, true,  true,  {"OUCH!", "THAT'S GOTTA HURT!", "MEDIC!", "GOOD LUCK! YOU'LL NEED IT!", "TOAST!"}},
    {5, 1800, 0xff9f1au, true,  false, {"REVENGE!", "PAYBACK TIME!", "BACK FROM THE DEAD!", "COMEBACK KID!"}},
    {4, 2400, 0x2f8bffu, true,  true,  {"TEAMWORK!", "DYNAMIC DUO!", "DOUBLE TROUBLE!", "TAG TEAM!"}},
    {1, 3600, 0xbff6ffu, false, true,  {"WAKE UP OUT THERE!", "THE CROWD IS GETTING BORED!", "WHAT ARE YOU WAITING FOR?", "SHOOT SOMETHING!"}},
    {5, 1200, 0xff9f1au, true,  false, {"BOOM!", "BOOMSHAKALAKA!", "KABOOM!", "SCREEN CLEAR!", "OBLITERATED!"}},
    // Variant pickups: rarer and stronger than the retail item, so they outrank most calls.
    {5,  600, 0xff6f3au, true,  false, {"HOT LEAD!", "FEEL THE HEAT!", "LEAD POISONING!", "TOO HOT TO HANDLE!"}},
    {5,  600, 0x7ffcffu, true,  false, {"RICOCHET!", "BANK SHOT!", "OFF THE WALLS!", "TRICK SHOT ARTIST!"}},
    {5,  600, 0xffd23au, true,  false, {"WALL OF LEAD!", "BULLET HELL!", "SPRAY AND PRAY!", "NOWHERE TO HIDE!"}},
    {5,  600, 0xff9f1au, true,  false, {"SHRAPNEL!", "SHRED 'EM!", "FRAG FEST!", "PIECES OF EIGHT!"}},
    {5,  600, 0xff3b30u, true,  false, {"CLUSTER BOMBS!", "CHAIN REACTION!", "SPLIT AND SPLATTER!", "MORE BOOM PER BUCK!"}},
    {5,  600, 0xff6f1au, true,  false, {"NAPALM!", "BURN BABY BURN!", "FIRE IN THE HOLE!", "SMELLS LIKE VICTORY!"}},
    {5,  600, 0xbff6ffu, true,  false, {"TUNNEL ROCKETS!", "NO WALL CAN STOP ME!", "DRILL BABY DRILL!", "STRAIGHT THROUGH!"}},
    {5,  600, 0xff6fd8u, true,  false, {"TWIN SEEKERS!", "LOCK ON!", "FIRE AND FORGET!", "HEAT SEEKERS!"}},
    {6,  600, 0xff9f1au, true,  false, {"MORTAR BARRAGE!", "INCOMING!", "DEATH FROM ABOVE!", "RAIN OF FIRE!"}},
    {6,  600, 0xffe27au, true,  false, {"QUAKE SHELL!", "EARTHSHAKER!", "SHAKE THE STUDIO!", "SEISMIC!"}},
    {6,  600, 0xff3b30u, true,  false, {"BUZZ STORM!", "BLENDER MODE!", "SLICE AND DICE!", "WHIRLWIND OF DEATH!"}},
    {6,  600, 0xd0d8ffu, true,  false, {"THROWN BLADES!", "FLYING SAWS!", "HEADS WILL ROLL!", "CATCH!"}},
    {6,  600, 0xffffffu, true,  false, {"DOUBLE TAP!", "TWICE THE BOOM!", "ENCORE!", "AGAIN! AGAIN!"}},
    {6,  600, 0x3ddc84u, true,  false, {"GOLD RUSH!", "MAKE IT RAIN!", "BIG MONEY! BIG PRIZES!", "I'D BUY THAT FOR A DOLLAR!"}},
    {5,  600, 0x7ffcffu, true,  false, {"REFLECTOR!", "RIGHT BACK AT YA!", "RETURN TO SENDER!", "BULLETPROOF!"}},
    {5,  600, 0x2f8bffu, true,  false, {"SHOCKWAVE SHIELD!", "BACK OFF!", "FORCE PUSH!", "PERSONAL SPACE!"}},
    {5,  600, 0xff6f1au, true,  false, {"AFTERBURNER!", "BLAZING SPEED!", "CATCH ME IF YOU CAN!", "LEAVE 'EM IN THE DUST!"}},
    {5,  600, 0xffd23au, true,  false, {"BULLDOZER BOOTS!", "OUTTA MY WAY!", "STEAMROLLER!", "UNSTOPPABLE FORCE!"}},
    {6,  600, 0xff6fd8u, true,  false, {"CLONE!", "DOUBLE TROUBLE!", "SEEING DOUBLE!", "ATTACK OF THE CLONES!"}},
    {6,  600, 0xff3b30u, true,  false, {"LAST STAND!", "NOT TODAY!", "DEATH CAN WAIT!", "NEVER SAY DIE!"}},
    // Milestones and situations.
    {4,    0, 0x3ddc84u, true,  false, {"SIX FIGURES!", "100,000 POINTS!", "MOVING ON UP!", "BIG MONEY!"}},
    {4,    0, 0x3ddc84u, true,  false, {"QUARTER MILLION!", "250,000!", "HIGH ROLLER!", "RICH AND FAMOUS!"}},
    {5,    0, 0xffd23au, true,  false, {"HALF A MILLION!", "500,000!", "BIG MONEY! BIG PRIZES!", "BALLER!"}},
    {6,    0, 0xffd23au, true,  false, {"MILLIONAIRE!", "ANOTHER MILLION!", "I LOVE IT!", "MONEY MONEY MONEY!"}},
    {3, 3600, 0xffffffu, false, false, {"TAKES THE LEAD!", "NEW LEADER!", "PASSED!", "OUT IN FRONT!"}},
    {4, 1800, 0xff9f1au, true,  true,  {"100 IN THE ROOM!", "TRIPLE DIGITS!", "CENTURY!", "BODY COUNT: HIGH!"}},
    {5, 1800, 0xff3b30u, true,  true,  {"BODIES EVERYWHERE!", "THE FLOOR IS RED!", "CLEAN UP CREW!", "SLAUGHTERHOUSE!"}},
    {4, 2400, 0xff9f1au, true,  false, {"MARATHON MAN!", "NON-STOP ACTION!", "KEEP IT GOING!", "NO BREAKS!"}},
    {2, 1800, 0xbff6ffu, false, true,  {"THE DOOR IS OPEN!", "MOVE IT!", "PICK A DOOR!", "NEXT ROOM, CONTESTANT!"}},
    {1, 2400, 0xffe27au, false, true,  {"LET'S DO IT!", "HERE WE GO!", "GOOD LUCK! YOU'LL NEED IT!", "FRESH MEAT!", "ROUND AND ROUND!"}},
    {6,  600, 0x3ddc84u, true,  false, {"EXTRA LIFE!", "1UP!", "ANOTHER CHANCE!", "STILL KICKING!"}},
    {6,  600, 0xff6fd8u, true,  true,  {"THAT WAS QUICK!", "ROUGH START!", "DEAD ON ARRIVAL!", "OOPS!"}},
    {4, 2400, 0x3ddc84u, true,  false, {"MONEY MAGNET!", "CASH IS KING!", "GREED IS GOOD!", "DOLLAR DOLLAR BILLS!"}},
    {4, 2400, 0xffd23au, true,  false, {"SHOPPING SPREE!", "LOADED UP!", "KID IN A CANDY STORE!", "ARMED TO THE TEETH!"}},
    {4, 1800, 0xff9f1au, true,  false, {"TEST DRIVE!", "PUTTING IT TO GOOD USE!", "NOW THAT'S A WEAPON!", "WORKS GREAT!"}},
    {3, 3600, 0x7ffcffu, false, true,  {"SURVIVOR!", "HANGING TOUGH!", "STILL STANDING!", "IRON MAN!"}},
    {6, 1800, 0x7ffcffu, true,  true,  {"FLAWLESS!", "FLAWLESS VICTORY!", "PERFECT ROOM!", "NOT A SCRATCH!"}},
    {2, 3600, 0xbff6ffu, false, false, {"CAMPER!", "STOP HIDING!", "GET IN THERE!", "MOVE YOUR FEET!"}},
    {4, 1200, 0x7ffcffu, false, false, {"CLOSE CALL!", "TOO CLOSE!", "WHOA, NELLY!", "NEAR MISS!", "BY A HAIR!"}},
    {4,  300, 0xffe27au, true,  false, {"NEW TOY!", "LOCKED AND LOADED!", "TRY THIS ONE ON!", "THAT'S GONNA LEAVE A MARK!", "GEARED UP!"}},
    {5,  300, 0xff9f1au, true,  false, {"NOW WE'RE TALKING!", "SERIOUS HARDWARE!", "BIG PRIZES!", "ARMED AND DANGEROUS!", "OOH, SHINY!"}},
    {6,  300, 0xff3b30u, true,  false, {"POWER UP!", "HEAVY ARTILLERY!", "MAXIMUM CARNAGE!", "NOW THAT'S A WEAPON!", "THE CROWD GOES WILD!"}},
    {7,  120, 0x7ffcffu, true,  true,  {"ULTRA WEAPON!!!", "JACKPOT! ULTRA PRIZE!", "GODLIKE ARSENAL!", "TOTAL ANNIHILATION!", "I LOVE IT!!!", "BIG MONEY! BIG PRIZES! ULTRA!"}},
}};
// Which of a character's own lines (character_calls.hpp) stands in for an event; -1 keeps the
// announcer (lines that tell the players something, e.g. the open door).
constexpr int call_kind(Ev e) {
    using K = character::CallKind;
    const auto in = [e](Ev a, Ev b) { return e >= a && e <= b; };
    // The signature lines: long chains, streak peaks, screen clears and room massacres.
    if (in(Ev::Multi3, Ev::Multi5) || in(Ev::Tier3, Ev::Tier5) || e == Ev::StreakEnd || e == Ev::Boom ||
        e == Ev::CarnageClear || e == Ev::FlawlessClear || in(Ev::RoomCentury, Ev::RoomBodyCount)) return int(K::Big);
    if (in(Ev::Multi1, Ev::FirstBlood) || e == Ev::SpeedClear || e == Ev::Marathon) return int(K::Kill);
    if (e == Ev::Item || in(Ev::VarHotLead, Ev::VarLastStand) || in(Ev::ShoppingSpree, Ev::TestDrive) ||
        in(Ev::VarNormal, Ev::VarUltra)) return int(K::Weapon);
    if (e == Ev::Cash || e == Ev::Key || e == Ev::Jackpot || in(Ev::ScoreSixFig, Ev::ScoreMillion) ||
        e == Ev::MoneyMagnet) return int(K::Money);
    if (e == Ev::Death || e == Ev::DeathQuick) return int(K::Hurt);
    if (e == Ev::Revenge || e == Ev::ExtraLife || e == Ev::CloseCall || e == Ev::Survivor) return int(K::Comeback);
    if (e == Ev::LeadChange || e == Ev::RoomEntry || e == Ev::Lull || e == Ev::Camper) return int(K::Taunt);
    return -1;
}
inline int bank_size(const Bank& b) { int n = 0; while (n < int(b.say.size()) && b.say[std::size_t(n)]) ++n; return n; }

// ------------------------------------------------------------------ show
class GameShow {
public:
    static constexpr int kComboWindow = 90, kMaxBits = 800;
    // Item-name labels: retail items 60 frames, variants 10 more per tier (Ultra 100 = kNameLife).
    static constexpr int kNameBase = 60, kNameTierBonus = 10, kNameLife = kNameBase + 4 * kNameTierBonus, kMaxNames = 8;
    static constexpr int kBannerLife = 150;
    // Call-outs: on screen for kCallLife, then at least kCallGap of silence (Normal).
    // The frequency setting only scales spacing: Rarely 3x the gap and 2x every event's
    // cooldown; Frequent under half the gap and half the cooldowns. All spacing is 5x the
    // original tuning (user request 2026-11-29: call-outs were far too frequent).
    static constexpr int kCallLife = 110, kCallGap = 1000, kCallWait = 90, kChainGap = 30;
    static constexpr std::array<int, 4> kGapFor{0, 3000, kCallGap, 450};
    static constexpr std::array<int, 4> kCooldownPct{0, 1000, 500, 250};
    static constexpr std::array<int, 5> kChain{6, 10, 16, 24, 36};   // Multi1..Multi5 chain lengths

    void reset() { *this = GameShow{}; }
    // A weapon/power-up was collected by `player`: gold glints on the next live frame.
    // `variant` is the gsp::Variant id (1..20 = a variant; anything else = the retail item).
    void item_pickup(int player, int variant = 0) {
        if (player != 0 && player != 1) return;
        pickup_[std::size_t(player)] = true;
        pickup_variant_[std::size_t(player)] = variant;
        const auto& info = gsp::pickup_toast_info(std::uint16_t(variant));
        const char* effect = gsp::pickup_effect_label(std::uint16_t(variant));
        const int tier = gsp::pickup_tier(std::uint16_t(variant));
        // One line: the item's name (the same name the Compendium and toasts use); the tier
        // dresses its frame and lettering.
        if (effect && *effect) add_name(effect, player, 0.f, 0.f, info.tint, nullptr, tier);
    }

    // One call per presented game frame. Returns true on the frame the room is cleared.
    bool step(const Frame& f, const Options& o) {
        ++tick_;
        bool cleared = false;
        // Effects live in world pixels so they stay with their room while the camera
        // pans through a door; frame pixels are only used at spawn and draw time.
        cam_x_ = float(f.camera_x); cam_y_ = float(f.camera_y);
        // Keep the last live viewport through the entry scroll. The selector
        // can already name the destination while the old room is still visible.
        if (f.live) {
            // The selector advances a few live frames before the camera leaves the
            // cleared room; its celebration stays until the camera has moved on.
            const bool selected_early = f.room != particle_room_id_ && particle_room_.w == f.width &&
                                        std::abs(f.camera_x - particle_room_.x) < 32 &&
                                        std::abs(f.camera_y - particle_room_.y) < 32;
            if (!selected_early) {
                if (f.room != particle_room_id_) {
                    bits_.clear();
                    bits_next_ = 0;
                    volleys_.clear();
                }
                particle_room_id_ = f.room;
                particle_room_ = {f.camera_x, f.camera_y, f.width, f.height};
            }
        }
        step_names(f);
        step_extras(f);
        calls_ = std::clamp(o.callouts, 0, 3);
        chars_ = o.character;
        if (!calls_) { call_.ev = pending_.ev = -1; }
        // The scoring hook runs at DRW_ARW entry, before any arrow sprite is
        // observed. Keep the clear tied to this room through a scene change.
        const bool reported_clear = room_start_ && f.room == room_ && f.report_frame >= room_start_ &&
                                    f.report_frame <= f.frame && f.report_frame != clear_report_;
        clear_report_ = f.report_frame;
        if (!f.live && !reported_clear) { live_ = false; age(); pending_.ev = -1; clear_companion_quips(); pump(f); return false; }
        const bool entered = live_ && f.room != room_;
        if (!live_ || f.room != room_) {                 // new room or re-entry: resync quietly
            if (f.room != room_ || !room_start_) { room_cleared_ = false; clear_companion_quips(); }
            room_ = f.room; room_kills_ = 0; room_start_ = f.frame; room_tick_ = tick_; exit_seen_ = f.exit_open;
            quiet_since_ = tick_; exit_tick_ = 0; room_death_ = survivor_said_ = linger_said_ = false;
            if (entered) say(Ev::RoomEntry, -1);
            for (int p = 0; p < 2; ++p) {
                score_[p] = f.score[std::size_t(p)];
                lives_[std::size_t(p)] = f.lives[std::size_t(p)];
                chain_[std::size_t(p)] = 0; chain_level_[std::size_t(p)] = -1;
            }
        }
        live_ = true;
        if (!f.kills.empty() && room_kills_ == 0) say(Ev::FirstBlood, nearest(f, f.kills.front()));
        const int kills_before = room_kills_;
        room_kills_ += int(f.kills.size());
        if (kills_before < 100 && room_kills_ >= 100) say(Ev::RoomCentury, -1);
        if (kills_before < 300 && room_kills_ >= 300) say(Ev::RoomBodyCount, -1);
        if (!f.kills.empty()) {
            last_kill_ = f.frame; quiet_since_ = tick_;
            last_kill_x_ = f.kills.back().x - float(f.camera_x); last_kill_y_ = f.kills.back().y - float(f.camera_y);
        }
        if (int(f.kills.size()) >= 8) say(Ev::Boom, nearest(f, f.kills.front()));
        attribute(f);
        for (const auto& p : f.prizes) {
            if (o.prizes) burst(p.x - float(f.camera_x), p.y - float(f.camera_y), p.key);
            const int who = nearest(f, {p.x, p.y});
            say(p.key ? Ev::Key : Ev::Cash, who);
            if (!p.key) {
                if (tick_ - cash_tick_ > 600) cash_count_ = 0;
                cash_tick_ = tick_;
                if (++cash_count_ == 3) say(Ev::MoneyMagnet, who);
            }
        }
        for (int p = 0; p < 2; ++p) {
            if (!pickup_[std::size_t(p)]) continue;
            pickup_[std::size_t(p)] = false;
            const auto up = std::size_t(p);
            if (tick_ - shop_tick_[up] > 600) shop_count_[up] = 0;
            shop_tick_[up] = tick_;
            if (++shop_count_[up] == 3) say(Ev::ShoppingSpree, p);
            drive_tick_[up] = tick_; drive_kills_[up] = 0; drive_said_[up] = false;
            const int v = pickup_variant_[std::size_t(p)];
            const int tier = gsp::pickup_tier(std::uint16_t(v));
            say(v >= 1 && v <= kVariantEvents ? Ev(int(Ev::VarHotLead) + v - 1) : tier > 0 ? Ev(int(Ev::VarNormal) + tier - 1) : Ev::Item, p);
            if (tier >= 3 && o.prizes && f.player[std::size_t(p)]) {
                glints(float(f.px[std::size_t(p)]), float(f.py[std::size_t(p)]));
                nova(float(f.px[std::size_t(p)]), float(f.py[std::size_t(p)]), gsp::pickup_toast_info(std::uint16_t(v)).tint, tier);
            }
            if (tier >= 4 && o.prizes && f.player[std::size_t(p)]) burst(float(f.px[std::size_t(p)]), float(f.py[std::size_t(p)]), true);
            if (o.prizes && f.player[std::size_t(p)]) glints(float(f.px[std::size_t(p)]), float(f.py[std::size_t(p)]));
        }
        for (int p = 0; p < 2; ++p) {   // a life lost: PLIVES fell inside the same live room
            const int now = f.lives[std::size_t(p)], before = lives_[std::size_t(p)];
            if (now >= 0 && before >= 0 && now < before && before - now <= 2) {
                say(tick_ - room_tick_ < 300 ? Ev::DeathQuick : Ev::Death, p);
                death_tick_[std::size_t(p)] = tick_; room_death_ = true;
            } else if (now >= 0 && before >= 0 && now == before + 1) say(Ev::ExtraLife, p);
            lives_[std::size_t(p)] = now;
        }
        for (int p = 0; p < 2; ++p) {   // score milestones: 100k, 250k, 500k, then every million
            const auto s = f.score[std::size_t(p)];
            const int level = s < 0 ? -1 : s < 100000 ? 0 : s < 250000 ? 1 : s < 500000 ? 2 : 3 + int(s / 1000000);
            const int was = score_level_[std::size_t(p)];
            if (was >= 0 && level > was)
                say(level == 1 ? Ev::ScoreSixFig : level == 2 ? Ev::ScoreQuarter : level == 3 ? Ev::ScoreHalf : Ev::ScoreMillion, p);
            score_level_[std::size_t(p)] = level;
        }
        if (f.player[0] && f.player[1] && f.score[0] > 0 && f.score[1] > 0 && f.score[0] != f.score[1]) {
            const int leader = f.score[0] > f.score[1] ? 0 : 1;
            if (leader_ >= 0 && leader != leader_) say(Ev::LeadChange, leader);
            leader_ = leader;
        }
        for (int p = 0; p < 2; ++p) {   // standing still while the room is busy
            const auto up = std::size_t(p);
            if (!f.player[up]) continue;
            const float dx = float(f.px[up]) - camp_x_[up], dy = float(f.py[up]) - camp_y_[up];
            if (dx * dx + dy * dy > 48.f * 48.f) { camp_x_[up] = float(f.px[up]); camp_y_[up] = float(f.py[up]); camp_tick_[up] = tick_; }
            else if (tick_ - camp_tick_[up] > 720 && tick_ - quiet_since_ < 60 && !f.exit_open) { say(Ev::Camper, p); camp_tick_[up] = tick_; }
        }
        if (!room_death_ && !survivor_said_ && !f.exit_open && tick_ - room_tick_ > 3600) { say(Ev::Survivor, -1); survivor_said_ = true; }
        if (f.exit_open) {
            if (!exit_tick_) exit_tick_ = tick_;
            if (!linger_said_ && tick_ - exit_tick_ > 480) { say(Ev::ExitLinger, -1); linger_said_ = true; }
        } else exit_tick_ = 0;
        if (chain_[0] >= 5 && chain_[1] >= 5) say(Ev::Teamwork, -1);
        if (!f.exit_open && tick_ - room_tick_ > 900 && tick_ - quiet_since_ > 900) { say(Ev::Lull, -1); quiet_since_ = tick_; }
        if (!room_cleared_ && (reported_clear || (f.exit_open && !exit_seen_))) {
            room_cleared_ = true; cleared = true;
            split_set_ = false; banner_par_ = f.par;
            const bool fresh = f.report_frame && f.frame - f.report_frame < 600;
            banner_bonus_ = {fresh ? f.bonus_nodeath[0] + f.bonus_nodeath[1] : 0, fresh ? f.bonus_fast[0] + f.bonus_fast[1] : 0,
                             fresh ? f.bonus_chain[0] + f.bonus_chain[1] : 0};
            if (o.room_clear) celebrate(f);
            const int wait = kBannerLife + kCallWait;   // speaks once the banner has gone
            if (!room_death_ && room_kills_ >= 40) say(Ev::FlawlessClear, -1, wait);
            if (room_kills_ >= 150) say(Ev::CarnageClear, -1, wait);
            else if (tick_ - room_tick_ < 20 * 60 && room_kills_ >= 20) say(Ev::SpeedClear, -1, wait);
            // Arm post-room companion catchphrases (waits if slo-mo replay holds the show).
            comp_post_armed_ = true;
            comp_stage_ = 0;
            comp_delay_ = 36;
            comp_next_slot_ = int(next() & 1u);
        }
        exit_seen_ = f.exit_open;
        age();
        step_companion_quips(f);
        for (int p = 0; p < 2; ++p) {
            const auto& cb = combo_[std::size_t(p)];
            if (cb.final_age == 0 && cb.final >= 50) say(Ev::StreakEnd, p);
        }
        pump(f);
        return cleared;
    }

    // Room-clear replay hold: the game is paused, confetti keeps flying on host
    // time (hold_tick at 60 Hz) and the banner/call-outs wait until release.
    void hold(bool on) {
        if (on) comp_had_hold_ = true;
        else if (holding_ && comp_post_armed_) {
            // Replay just finished: let standing companions chime in right away!
            comp_stage_ = 0;
            comp_delay_ = 16;
        }
        holding_ = on;
    }
    bool holding() const { return holding_; }
    void hold_tick() { ++tick_; age(); }

    void render(Canvas& c, const Frame& f, const Options& o) const {
        const float cx = float(f.camera_x), cy = float(f.camera_y);
        ParticleCanvas particles{c, particle_room_};
        particles.bounds.x -= f.camera_x;
        particles.bounds.y -= f.camera_y;
        for (const auto& b : bits_) draw_bit(particles, b, cx, cy);
        if (holding_) return;
        if (o.popups) for (int p = 0; p < 2; ++p) draw_combo(c, f, p, o);   // no floating score numbers
        draw_call(c, f, o);
        draw_companion_quips(c, f, o);
        if (o.item_names) draw_names(c, f, o, cx, cy);
        if (banner_ >= 0) draw_banner(c, f, o);
    }
    // Personal-best split for the room just cleared (host-side records).
    void set_split(long long delta, bool has_best) { split_ = delta; split_known_ = has_best; split_set_ = true; }
    // Live item-name labels (tests / diagnostics).
    int item_names_live() const { int n = 0; for (const auto& l : names_) n += l.text && l.age < l.life; return n; }
    const char* item_name(int i) const { return names_[std::size_t(i)].age < names_[std::size_t(i)].life ? names_[std::size_t(i)].text : nullptr; }
    const char* item_title(int i) const { return names_[std::size_t(i)].age < names_[std::size_t(i)].life ? names_[std::size_t(i)].title : nullptr; }

    std::uint64_t last_kill_frame() const { return last_kill_; }
    float last_kill_x() const { return last_kill_x_; }   // frame pixels at the time of the kill
    float last_kill_y() const { return last_kill_y_; }
    int combo(int p) const { return combo_[std::size_t(p)].count; }
    std::size_t bit_count() const { return bits_.size(); }
    bool banner_active() const { return banner_ >= 0; }
    // Where the room-clear banner sits (for keeping other cards off it).
    Rect banner_rect(const Frame& f) const {
        if (banner_ < 0) return {};
        const int bw = text_width("ROOM CLEARED", 2) + 24, bh = 44;
        return {f.width / 2 - bw / 2, std::max(16, f.height / 4 - bh / 2), bw, bh};
    }
    // The call-out on screen (nullptr when silent) and the event behind it.
    const char* callout() const { return call_.ev >= 0 ? call_.text : nullptr; }
    int callout_event() const { return call_.ev; }
    // Active companion post-room catchphrase bubbles (tests / diagnostics).
    const char* companion_quip(int slot) const {
        if (slot < 0 || slot >= kMaxQuipSlots) return nullptr;
        const auto& q = comp_quips_[std::size_t(slot)];
        return q.text && q.age < q.life ? q.text : nullptr;
    }
    int companion_quips_live() const {
        int n = 0;
        for (const auto& q : comp_quips_) if (q.text && q.age < q.life) ++n;
        return n;
    }

private:
    struct Combo { int count = 0, since = 1000, tier = -1, pop = 0, final = 0, final_age = 1000; };
    struct Call { int ev = -1, player = -1, age = 0; const char* text = nullptr; float x = 0, y = 0; std::uint64_t expire = 0; int who = -1; bool wall = false; };   // wall: called during the fight

    // Queue `e` for `player` (-1 = whole show). Waits at most `wait` ticks for the gap.
    void say(Ev e, int player, int wait = kCallWait) {
        const auto i = std::size_t(e);
        if (!calls_ || tick_ < ready_[i]) return;
        if (pending_.ev >= 0 && kBanks[std::size_t(pending_.ev)].priority >= kBanks[i].priority) return;
        const int who = player;   // whose catchphrase it is, even when the call is shown centre-screen
        if (kBanks[i].global) player = -1;
        pending_ = {int(e), player, 0, nullptr, 0, 0, tick_ + std::uint64_t(wait), who};
    }
    void pump(const Frame& f) {
        if (call_.ev >= 0) {
            if (call_.player >= 0 && f.player[std::size_t(call_.player)]) {   // remember where the player was
                call_.x = float(f.px[std::size_t(call_.player)]); call_.y = float(f.py[std::size_t(call_.player)]);
            }
            if (++call_.age >= kCallLife) { call_.ev = -1; quiet_until_ = tick_ + std::uint64_t(kGapFor[std::size_t(calls_)]); }
            return;
        }
        if (pending_.ev < 0) return;
        if (tick_ > pending_.expire) { pending_.ev = -1; return; }
        if (tick_ < quiet_until_ || banner_ >= 0) return;
        const auto i = std::size_t(pending_.ev);
        const int n = bank_size(kBanks[i]);
        int pick = int(next() % std::uint32_t(n));
        if (n > 1 && pick == last_say_[i]) pick = (pick + 1 + int(next() % std::uint32_t(n - 1))) % n;   // never twice running
        last_say_[i] = pick;
        ready_[i] = tick_ + std::uint64_t(kBanks[i].cooldown * kCooldownPct[std::size_t(calls_)] / 100);
        call_ = pending_; pending_.ev = -1; call_.wall = !room_cleared_;
        call_.text = kBanks[i].say[std::size_t(pick)];
        // A pack character speaks for itself: its own line for the player behind the event.
        // An event of the whole show goes to a pack character on the floor (with two, either
        // one, so they trade lines). Each kind deals its lines out like a deck: none comes
        // round again before the others have been heard.
        int who = call_.who;
        if (who < 0) {
            const bool can[2] = {f.player[0] && character::calls(chars_[0]), f.player[1] && character::calls(chars_[1])};
            who = can[0] && can[1] ? int(next() & 1u) : can[0] ? 0 : can[1] ? 1 : -1;
        }
        const int kind = call_kind(Ev(i));
        if (const auto* cc = who >= 0 && kind >= 0 ? character::calls(chars_[std::size_t(who)]) : nullptr) {
            const auto& lines = cc->say[std::size_t(kind)];
            const int m = character::call_lines(lines);
            auto& deck = deck_[std::size_t(who)][std::size_t(kind)];
            if (deck.character != chars_[std::size_t(who)]) deck = {chars_[std::size_t(who)], 0u, -1};
            const unsigned all = (1u << m) - 1u;
            const bool fresh = (deck.used & all) == all;   // a new deck never opens on the line just heard
            if (fresh) deck.used = 0u;
            int line = int(next() % std::uint32_t(m));
            while ((deck.used & (1u << line)) || (fresh && line == deck.last)) line = (line + 1) % m;
            deck.used |= 1u << line;
            call_.text = lines[std::size_t(deck.last = line)];
        }
        if (call_.player >= 0 && !f.player[std::size_t(call_.player)]) call_.player = -1;
        if (call_.player >= 0) { call_.x = float(f.px[std::size_t(call_.player)]); call_.y = float(f.py[std::size_t(call_.player)]); }
    }
    static int nearest(const Frame& f, Kill k) {
        const float x = k.x - float(f.camera_x), y = k.y - float(f.camera_y);
        int owner = -1; float best = 1e30f;
        for (int p = 0; p < 2; ++p) {
            if (!f.player[std::size_t(p)]) continue;
            const float d = std::hypot(x - float(f.px[std::size_t(p)]), y - float(f.py[std::size_t(p)]));
            if (d < best) { best = d; owner = p; }
        }
        return owner;
    }
    enum class Bit : std::uint8_t { Bill, Sparkle, Confetti, Glint };
    struct Volley { int at; float x, y, a, spread, speed; int left; };
    struct Particle { float x, y, vx, vy; int age, life; Bit kind; std::uint32_t color; std::uint8_t phase; };

    std::uint32_t rng_ = 0x9e3779b9u;
    std::uint32_t next() { rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5; return rng_; }
    float unit() { return float(next() & 0xffffff) / float(0x1000000); }

    void attribute(const Frame& f) {
        std::array<std::int64_t, 2> delta{};
        for (int p = 0; p < 2; ++p) {
            const auto now = f.score[std::size_t(p)], before = score_[std::size_t(p)];
            if (now >= 0 && before >= 0 && now > before && now - before < 1000000) delta[std::size_t(p)] = now - before;
            score_[std::size_t(p)] = now;   // also resyncs after a reset, continue or new game
        }
        // Kills go to the scoring player; with both or neither scoring, the nearest one.
        for (auto& v : attr_mine_) v.clear();
        for (const auto& k : f.kills) {
            const float x = k.x - float(f.camera_x), y = k.y - float(f.camera_y);
            int owner = delta[0] && !delta[1] ? 0 : delta[1] && !delta[0] ? 1 : -1;
            if (owner < 0) {
                float best = 1e30f;
                for (int p = 0; p < 2; ++p) {
                    if (!f.player[std::size_t(p)]) continue;
                    const float d = std::hypot(x - float(f.px[std::size_t(p)]), y - float(f.py[std::size_t(p)]));
                    if (d < best) { best = d; owner = p; }
                }
            }
            if (owner >= 0) attr_mine_[std::size_t(owner)].push_back({x, y});
        }
        for (int p = 0; p < 2; ++p) {
            auto& cb = combo_[std::size_t(p)];
            const int n = int(attr_mine_[std::size_t(p)].size());
            const auto up = std::size_t(p);
            if (tick_ - chain_tick_[up] > std::uint64_t(kChainGap)) { chain_[up] = 0; chain_level_[up] = -1; }
            if (n) {
                if (!cb.count) { combo_start_[up] = tick_; marathon_said_[up] = false; }
                cb.count += n; cb.since = 0; cb.pop = 4;
                if (!marathon_said_[up] && tick_ - combo_start_[up] > 1200) { say(Ev::Marathon, p); marathon_said_[up] = true; }
                if (tick_ - drive_tick_[up] < 180 && !drive_said_[up] && (drive_kills_[up] += n) >= 12) {
                    say(Ev::TestDrive, p); drive_said_[up] = true;
                }
                const int t = tier_of(cb.count);
                if (t > cb.tier && t >= 1) {
                    const bool payback = t == 1 && death_tick_[up] && tick_ - death_tick_[up] < 900;
                    say(payback ? Ev::Revenge : Ev(int(Ev::Tier1) + t - 1), p);
                }
                cb.tier = std::max(cb.tier, t);
                // Kill chain: kills no more than kChainGap apart.
                chain_[up] += n; chain_tick_[up] = tick_;
                int level = -1;
                for (int i = 0; i < int(kChain.size()); ++i) if (chain_[up] >= kChain[std::size_t(i)]) level = i;
                if (level > chain_level_[up]) { chain_level_[up] = level; say(Ev(int(Ev::Multi1) + level), p); }
                // Range of the kill from this player.
                if (f.player[up]) for (const auto& k : attr_mine_[up]) {
                    const float d = std::hypot(k.x - float(f.px[up]), k.y - float(f.py[up]));
                    if (d < 28.f) say(Ev::PointBlank, p);
                    else if (d > 320.f) say(Ev::LongShot, p);
                }
            }
            if (delta[up] >= 10000) say(Ev::Jackpot, p);
        }
    }

    // Small, close cash pop: a few short-hop bills and twinkles that stay near the prize,
    // so several pickups at once still read clearly.
    void burst(float x, float y, bool key) {
        const int bills = key ? 0 : 8, sparks = key ? 7 : 5;
        for (int i = 0; i < bills + sparks; ++i) {
            const bool bill = i < bills;
            const float a = -1.5708f + (unit() - .5f) * 1.7f, s = .6f + unit() * (bill ? .9f : 1.2f);
            spawn({x, y, std::cos(a) * s, std::sin(a) * s, 0, int(30 + (next() % 16)), bill ? Bit::Bill : Bit::Sparkle,
                   bill ? 0x3ddc84u : (i & 1 ? kGold : kWhite), std::uint8_t(next())});
        }
    }

    // Powerful / Ultra pickup: a ring of the item's colour bursts out of the player (Ultra: a
    // second, faster white-gold ring), so a big pickup reads from across the arena.
    void nova(float x, float y, std::uint32_t tint, int tier) {
        const int rings = tier >= 4 ? 2 : 1;
        for (int r = 0; r < rings; ++r) {
            const int n = r ? 28 : 20;
            for (int i = 0; i < n; ++i) {
                const float a = float(i) * (6.2832f / float(n)) + float(r) * .11f, sp = r ? 2.6f : 1.9f;
                spawn({x, y, std::cos(a) * sp * 1.25f, std::sin(a) * sp, 0, int(r ? 22 : 28), Bit::Glint,
                       r ? ((i & 1) ? kWhite : kGold) : ((i & 3) == 0 ? kWhite : (tint ? tint : kGold)), std::uint8_t(i * 37 + r)});
            }
        }
    }

    // Item pickup: a soft halo of gold glints that drift up off the player.
    void glints(float x, float y) {
        static constexpr std::array<std::uint32_t, 3> gold{0xffd23au, 0xffe9a0u, 0xffffffu};
        for (int i = 0; i < 14; ++i) {
            const float a = float(i) * (6.2832f / 14.f) + (unit() - .5f) * .4f, r = 5.f + unit() * 6.f;
            const float s = .25f + unit() * .45f;
            spawn({x + std::cos(a) * r * 1.2f, y + std::sin(a) * r, std::cos(a) * s * 1.2f, std::sin(a) * s - .35f, 0,
                   int(26 + (next() % 20)), Bit::Glint, gold[std::size_t(next() % gold.size())], std::uint8_t(next())});
        }
    }

    void celebrate(const Frame& f) {
        // No "ROOM CLEARED" plate (removed at user request); confetti only.
        banner_kills_ = room_kills_;
        banner_seconds_ = int((f.frame - room_start_) / 60);
        // Confetti guns hidden off every edge fire staggered volleys into the stage.
        const float w = float(f.width), h = float(f.height);
        volleys_.clear(); volley_clock_ = 0;
        const int guns = 7 + int(next() % 3);
        for (int g = 0; g < guns; ++g) {
            Volley v{};
            v.at = g < 2 ? int(next() % 6) : int(next() % 80);
            v.left = 34 + int(next() % 22);
            v.spread = .35f + unit() * .35f;
            switch (g < 2 ? 3 : int(next() % 4)) {   // the first two always come from the floor
            case 0: v.x = -6; v.y = h * (.1f + unit() * .55f); v.a = -.25f - unit() * .55f; v.speed = 4.f; break;
            case 1: v.x = w + 6; v.y = h * (.1f + unit() * .55f); v.a = 3.1416f + .25f + unit() * .55f; v.speed = 4.f; break;
            case 2: v.x = w * (.08f + unit() * .84f); v.y = -6; v.a = 1.5708f + (unit() - .5f) * 1.4f; v.speed = 2.2f; break;
            default: v.x = w * (.05f + unit() * .9f); v.y = h + 6; v.a = -1.5708f + (unit() - .5f) * .9f; v.speed = 4.6f; break;
            }
            v.x += cam_x_; v.y += cam_y_;   // guns stay with the cleared room
            volleys_.push_back(v);
        }
        fire_volleys();
    }

    void fire_volleys() {
        for (auto& v : volleys_) {
            if (v.left <= 0 || volley_clock_ < v.at) continue;
            for (int n = 0; n < 9 && v.left > 0; ++n, --v.left) {
                const float a = v.a + (unit() - .5f) * v.spread * 2.f, s = v.speed * (.55f + unit() * .75f);
                spawn({v.x - cam_x_ + (unit() - .5f) * 4.f, v.y - cam_y_ + (unit() - .5f) * 4.f, std::cos(a) * s, std::sin(a) * s, 0,
                       int(200 + next() % 120), Bit::Confetti, kConfetti[next() % kConfetti.size()], std::uint8_t(next())});
            }
        }
        volleys_.erase(std::remove_if(volleys_.begin(), volleys_.end(), [](const Volley& v) { return v.left <= 0; }),
                       volleys_.end());
        ++volley_clock_;
    }

    void spawn(Particle p) {   // frame pixels in, world stored
        p.x += cam_x_; p.y += cam_y_;
        if (int(bits_.size()) < kMaxBits) {
            bits_.push_back(p);
        } else {
            bits_[std::size_t(bits_next_)] = p;
            bits_next_ = (bits_next_ + 1) % kMaxBits;
        }
    }

    void age() {
        for (auto& p : bits_) {
            ++p.age;
            if (p.kind == Bit::Confetti) {   // every piece gets its own drag, weight and flutter
                const float drag = .95f + float(p.phase & 7) * .005f, grav = .03f + float((p.phase >> 3) & 3) * .012f;
                const float fall = .6f + float((p.phase >> 5) & 7) * .08f, wob = .2f + float((p.phase >> 2) & 3) * .1f;
                p.vx *= drag; p.vy = std::min(p.vy * (p.vy < 0 ? drag : 1.f) + grav, fall);
                p.x += p.vx + std::sin(float(p.age) * (.12f + float(p.phase & 3) * .05f) + float(p.phase)) * wob;
            } else if (p.kind == Bit::Glint) {
                p.vx *= .93f; p.vy *= .95f; p.vy -= .01f;
                p.x += p.vx;
            } else {
                p.vx *= .96f; p.vy += p.kind == Bit::Bill ? .07f : .1f;
                if (p.kind == Bit::Bill) p.vy = std::min(p.vy, .8f);   // paper flutters down
                p.x += p.vx;
            }
            p.y += p.vy;
        }
        bits_.erase(std::remove_if(bits_.begin(), bits_.end(), [this](const Particle& p) {
                       const float sx = p.x - cam_x_, sy = p.y - cam_y_;
                       return p.age >= p.life || sy > 300 || sy < -400 || sx < -400 || sx > 1200;
                   }),
                    bits_.end());
        if (bits_next_ >= int(bits_.size())) bits_next_ = 0;
        if (!volleys_.empty()) fire_volleys();
        for (auto& cb : combo_) {
            if (cb.pop) --cb.pop;
            ++cb.final_age;
            if (cb.count && ++cb.since > kComboWindow) {
                if (cb.count >= 10) { cb.final = cb.count; cb.final_age = 0; }
                cb.count = 0; cb.tier = -1;
            }
        }
        if (banner_ >= 0 && !holding_ && ++banner_ >= kBannerLife) banner_ = -1;
    }

    static bool blink(int age, int life, int tail) { return age < life - tail || ((age >> 1) & 1) == 0; }

    // Clip individual pixels so even a bill outline or sparkle stays inside
    // the room. Offscreen guns can still fire into it during the scroll.
    struct ParticleCanvas {
        Canvas& canvas;
        Rect bounds;
        void put(int x, int y, std::uint32_t color) {
            if (x >= bounds.x && x < bounds.x + bounds.w && y >= bounds.y && y < bounds.y + bounds.h)
                canvas.put(x, y, color);
        }
        void fill(int x, int y, int w, int h, std::uint32_t color) {
            for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) put(x + i, y + j, color);
        }
    };

    void draw_bit(ParticleCanvas& c, const Particle& p, float cx, float cy) const {
        if (!blink(p.age, p.life, 12)) return;
        const int x = int(std::lround(p.x - cx)), y = int(std::lround(p.y - cy));
        switch (p.kind) {
        case Bit::Bill: {   // 2x1 note; edge-on every few frames = spinning paper
            const int phase = ((p.age >> 2) + p.phase) & 3;
            const int w = phase == 1 || phase == 3 ? 1 : 2;
            c.fill(x - 1, y - 1, w + 2, 3, kInk);
            c.fill(x, y, w, 1, w == 2 ? p.color : 0x1f8f4au);
            break;
        }
        case Bit::Glint: {   // soft gold twinkle: a dot that flares into a small star
            const int t = (p.age + (p.phase & 7)) % 10;
            const std::uint32_t col = p.age > p.life - 10 ? 0xc8902au : p.color;
            c.put(x, y, col);
            if (t < 4) { c.put(x - 1, y, col); c.put(x + 1, y, col); c.put(x, y - 1, col); c.put(x, y + 1, col); }
            if (t == 1 || t == 2) { c.put(x - 2, y, 0xffe9a0u); c.put(x + 2, y, 0xffe9a0u); c.put(x, y - 2, 0xffe9a0u); c.put(x, y + 2, 0xffe9a0u); }
            break;
        }
        case Bit::Sparkle: {   // four-point twinkle
            const bool big = ((p.age + p.phase) >> 2) & 1;
            c.put(x, y, p.color);
            if (big) { c.put(x - 1, y, p.color); c.put(x + 1, y, p.color); c.put(x, y - 1, p.color); c.put(x, y + 1, p.color); }
            break;
        }
        case Bit::Confetti: {
            const int phase = ((p.age >> 2) + p.phase) & 3;
            const int w = phase == 0 ? 2 : phase == 2 ? 1 : 2, h = phase == 0 ? 2 : phase == 2 ? 2 : 1;
            c.fill(x, y, w, h, p.color);
            break;
        }
        }
    }

    void draw_combo(Canvas& c, const Frame& f, int p, const Options& o) const {
        const auto& cb = combo_[std::size_t(p)];
        // Meter: under this player's score panel, else under the HUD corner.
        const Box& b = f.panel[std::size_t(p)];
        const int mx = b.valid ? (p ? b.x + b.w - 34 : b.x + 2) : (p ? f.width - 40 : 6);
        // +22 clears the score digits and the red bar under them (the panel box ends above both).
        const int my = b.valid ? b.y + b.h + 22 : 102;
        if (cb.count >= kTiers[0].kills) {
            const auto& t = kTiers[std::size_t(std::max(0, tier_of(cb.count)))];
            char buf[24];
            const int n = std::snprintf(buf, sizeof buf, "x%d", cb.count);
            text_small(c, std::string_view(buf, n > 0 ? std::size_t(n) : 0), mx, my - (cb.pop >= 3 ? 1 : 0), 2, cb.pop >= 3 && !o.reduce_flashing ? kWhite : t.color, kInk);
            const int len = 32 * std::max(0, kComboWindow - cb.since) / kComboWindow;
            c.fill(mx - 1, my + 12, 34, 4, kInk);
            c.fill(mx, my + 13, len, 2, t.color);
        } else if (cb.final_age < 60 && blink(cb.final_age, 60, 16)) {
            char buf[24];
            const int n = std::snprintf(buf, sizeof buf, "x%d", cb.final);
            text_small(c, std::string_view(buf, n > 0 ? std::size_t(n) : 0), mx, my, 2, kTiers[std::size_t(std::max(0, tier_of(cb.final)))].color, kInk);
        }
    }

    // The one live call-out: rises from its player, or hangs centre-stage for the whole show.
    // Item-name labels: every collected weapon, power-up, variant, key, prize and
    // cash item, independent of the announcer (its own toggle, no gap or
    // cooldown). A boxed plate in the item's colour BELOW the collecting
    // player (call-outs rise ABOVE the player or sit at 30% height), or at the
    // collected prize. A player has one label at a time, the newest: they stand in the fight.
    struct ItemName {
        const char* text = nullptr; int age = 1 << 20; int player = -1; float x = 0, y = 0; std::uint32_t color = 0;
        const char* title = nullptr; int tier = 0; int life = kNameBase;
    };

    void add_name(const char* text, int player, float x, float y, std::uint32_t color, const char* title = nullptr, int tier = 0) {
        ItemName* slot = &names_[0];
        for (auto& n : names_) if (n.age - n.life > slot->age - slot->life) slot = &n;   // reuse the most expired
        if (player >= 0) for (auto& n : names_) if (n.text && n.player == player && n.age < n.life) { slot = &n; break; }
        *slot = {text, 0, player, x, y, color ? color : kGold, title, std::clamp(tier, 0, 4), kNameBase + kNameTierBonus * std::clamp(tier, 0, 4)};
    }
    void step_names(const Frame& f) {
        for (const auto& p : f.prizes) if (p.name && p.key) add_name(p.name, -1, p.x, p.y, kGold);   // no cash/prize labels
        for (auto& n : names_) {
            if (!n.text || n.age >= n.life) continue;
            if (n.player >= 0 && f.player[std::size_t(n.player)]) {   // follow the player, in world pixels
                n.x = float(f.px[std::size_t(n.player)]) + cam_x_; n.y = float(f.py[std::size_t(n.player)]) + cam_y_;
            }
            ++n.age;
        }
    }
    void draw_names(Canvas& c, const Frame& f, const Options& o, float cx, float cy) const {
        std::array<int, 3> stack{};   // per player (0, 1) and prize labels (2)
        for (int p = 0; p < 2; ++p) {   // weapon on its last meter segment: a blinking red plate
            if (!f.live || !f.last_shots[std::size_t(p)] || !f.player[std::size_t(p)]) continue;
            ++stack[std::size_t(p)];
            if (!o.reduce_flashing && ((tick_ >> 3) & 1)) continue;
            plate(c, "LAST SHOTS!", f.px[std::size_t(p)], f.py[std::size_t(p)] + 20, 0xff3b30u, 0xffb0a0u);
        }
        std::array<const ItemName*, kMaxNames> order{};
        int count = 0;
        for (const auto& n : names_) if (n.text && n.age < n.life) order[std::size_t(count++)] = &n;
        std::sort(order.begin(), order.begin() + count, [](const ItemName* a, const ItemName* b) { return a->age > b->age; });
        for (int i = 0; i < count; ++i) {
            const ItemName& n = *order[std::size_t(i)];
            const std::string s = n.text;
            // Variant plate: pips + name in the item's colour on top, the effect below; retail: one line.
            static constexpr std::array<std::uint32_t, 5> kTierInk{0xffffffu, 0xb8c0d8u, 0xffa040u, 0xff4040u, 0xffd23au};
            const std::string title = n.title ? n.title : "";
            const int pips = n.title ? n.tier : 0, pip_w = pips ? pips * 3 + 2 : 0;
            const int pad = n.tier >= 2 ? 1 : 0;   // room for the inner frame
            const int w = std::max(small_width(s, 1), pip_w + small_width(title, 1)) + 6 + 2 * pad, h = (n.title ? 16 : 9) + 2 * pad;
            const int lane = n.player >= 0 ? n.player : 2, row = stack[std::size_t(lane)]++;
            int x = int(std::lround(n.x - cx)) - w / 2;
            int y = int(std::lround(n.y - cy)) + (n.player >= 0 ? 18 : -6 - std::min(n.age, 20) / 2) + row * (h + 1);
            x = std::clamp(x, 2, std::max(2, c.w - w - 2));
            y = std::clamp(y, 2, std::max(2, c.h - h - 2));
            const bool calm = o.reduce_flashing;
            // Tier steps (calm, never busy): Normal a single frame in the item's colour; Strong a
            // heavier two-pixel frame; Powerful a gold inner frame, a drop shadow and a slow spark
            // round the rim; Ultra a gold outer frame over the item's colour, a quicker spark and
            // a small twinkle on each top corner.
            const std::uint32_t outer = n.age < 6 ? kWhite : n.tier >= 4 ? kGold : n.color;
            const std::uint32_t inner = n.tier >= 4 ? n.color : n.tier >= 3 ? kGold : n.tier >= 2 ? n.color : kInk;
            if (n.tier >= 3) c.fill(x + 1, y + 1, w, h, 0x050208u);   // drop shadow
            c.fill(x, y, w, h, kInk);
            c.fill(x, y, w, 1, outer); c.fill(x, y + h - 1, w, 1, outer);
            c.fill(x, y, 1, h, outer); c.fill(x + w - 1, y, 1, h, outer);
            if (n.tier >= 2) {
                c.fill(x + 1, y + 1, w - 2, 1, inner); c.fill(x + 1, y + h - 2, w - 2, 1, inner);
                c.fill(x + 1, y + 1, 1, h - 2, inner); c.fill(x + w - 2, y + 1, 1, h - 2, inner);
            }
            if (n.tier >= 3 && !calm) {   // one short white spark running round the rim
                const int per = 2 * (w + h) - 4, at = (n.age * (n.tier >= 4 ? 3 : 2)) % std::max(1, per);
                for (int k = 0; k < 3; ++k) {
                    const int q = (at + k) % per;
                    int px = 0, py = 0;
                    if (q < w) { px = q; py = 0; } else if (q < w + h - 1) { px = w - 1; py = q - w + 1; }
                    else if (q < 2 * w + h - 2) { px = w - 1 - (q - (w + h - 1)); py = h - 1; } else { px = 0; py = h - 1 - (q - (2 * w + h - 2)); }
                    c.put(x + px, y + py, kWhite);
                }
            }
            if (n.tier >= 4 && !calm) {   // corner twinkles, alternating
                for (int side = 0; side < 2; ++side) {
                    const int t = (n.age / 4 + side * 5) % 10;
                    if (t > 4) continue;
                    const int cx = side ? x + w - 1 : x, cy = y;
                    const std::uint32_t col = t == 2 ? kWhite : kGold;
                    c.put(cx, cy, kWhite);
                    if (t >= 1 && t <= 3) { c.put(cx - 1, cy, col); c.put(cx + 1, cy, col); c.put(cx, cy - 1, col); c.put(cx, cy + 1, col); }
                    if (t == 2) { c.put(cx - 2, cy, kGold); c.put(cx + 2, cy, kGold); c.put(cx, cy - 2, kGold); }
                }
            }
            if (n.title) {
                for (int k = 0; k < pips; ++k) c.fill(x + 3 + pad + k * 3, y + 3 + pad, 2, 3, kTierInk[std::size_t(n.tier)]);
                text_small(c, title, x + 3 + pad + pip_w, y + 2 + pad, 1, n.tier >= 4 ? kGold : n.color ? n.color : kGold, kInk);
                text_small(c, s, x + 3 + pad, y + 9 + pad, 1, kWhite, kInk);
            } else text_small(c, s, x + 3 + pad, y + 2 + pad, 1, n.tier >= 4 ? kGold : n.tier == 3 ? (n.color ? n.color : kGold) : kWhite, kInk);
        }
    }
    // Compact character-name plates under active AI companions (matching pickup-label style).
    static void draw_companion_tags(Canvas& c, const Frame& f) {
        const int n = std::clamp(f.companion_count, 0, int(f.companions.size()));
        if (n <= 0) return;
        std::array<const CompanionTag*, std::tuple_size_v<decltype(Frame::companions)>> order{};
        int count = 0;
        for (int i = 0; i < n; ++i)
            if (f.companions[std::size_t(i)].name && *f.companions[std::size_t(i)].name)
                order[std::size_t(count++)] = &f.companions[std::size_t(i)];
        std::sort(order.begin(), order.begin() + count,
                  [](const CompanionTag* a, const CompanionTag* b) { return a->y < b->y; });
        std::array<Rect, std::tuple_size_v<decltype(Frame::companions)>> placed{};
        int placed_n = 0;
        for (int i = 0; i < count; ++i) {
            const auto& t = *order[std::size_t(i)];
            const int w = small_width(t.name, 1) + 6, h = 9;
            const int x = std::clamp(t.x - w / 2, 2, std::max(2, c.w - w - 2));
            int y = std::clamp(t.y + 3, 2, std::max(2, c.h - h - 2));
            for (int j = 0; j < placed_n; ++j) {
                const auto& r = placed[std::size_t(j)];
                if (x < r.x + r.w + 1 && x + w + 1 > r.x && y < r.y + r.h + 1 && y + h + 1 > r.y)
                    y = std::clamp(r.y + r.h + 1, 2, std::max(2, c.h - h - 2));
            }
            placed[std::size_t(placed_n++)] = {x, y, w, h};
            plate(c, t.name, x + w / 2, y, t.edge, 0xeef2fcu);
        }
    }
    // Centred boxed plate (item-name style) at frame (cx, top).
    static void plate(Canvas& c, const char* s, int cx, int top, std::uint32_t edge, std::uint32_t ink) {
        const int w = small_width(s, 1) + 6, h = 9;
        const int x = std::clamp(cx - w / 2, 2, std::max(2, c.w - w - 2)), y = std::clamp(top, 2, std::max(2, c.h - h - 2));
        c.fill(x, y, w, h, kInk);
        c.fill(x, y, w, 1, edge); c.fill(x, y + h - 1, w, 1, edge);
        c.fill(x, y, 1, h, edge); c.fill(x + w - 1, y, 1, h, edge);
        text_small(c, s, x + 3, y + 2, 1, ink, kInk);
    }
    static std::string money_text(long long v) {
        std::string s = std::to_string(v < 0 ? -v : v);
        for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(std::size_t(i), ",");
        return s;
    }

    // ---- CLOSE CALL, money/season banners, par plate. No chain/score pop-ups beside
    // the player (removed 4 Dec 2026 at the user's request); chains still pay and
    // still count toward the room-clear bonus.
    std::array<std::uint64_t, 2> chain_seen_{}, near_tick_{}, near_ready_{};
    std::array<int, 2> near_lives_{};
    std::uint64_t report_seen_ = 0;
    bool money_ = false; int season_ = 0, banner_kind_ = 0;
    std::array<int, 3> banner_bonus_{};   // no death, fast, chains (all players)
    int banner_par_ = 0;
    long long split_ = 0; bool split_known_ = false, split_set_ = false;
    void step_extras(const Frame& f) {
        for (int p = 0; p < 2; ++p) {   // a paid kill chain
            const std::size_t i = std::size_t(p);
            if (f.chain_frame[i] && f.chain_frame[i] != chain_seen_[i]) {
                chain_seen_[i] = f.chain_frame[i];
            }
        }
        if (!f.live) return;
        // CLOSE CALL: an enemy within 3 px and the player still standing half a second later.
        for (int p = 0; p < 2; ++p) {
            const std::size_t i = std::size_t(p);
            if (near_tick_[i] && tick_ - near_tick_[i] >= 30) {
                if (f.player[i] && f.lives[i] >= near_lives_[i]) say(Ev::CloseCall, p);
                near_tick_[i] = 0;
            } else if (!near_tick_[i] && f.brush[i] && f.player[i] && tick_ >= near_ready_[i]) {
                near_tick_[i] = tick_; near_ready_[i] = tick_ + 1200; near_lives_[i] = f.lives[i];
            }
        }
        // Season and DOUBLE MONEY room banners (never in the first room of a stage).
        if (f.season > season_ && banner_ < 0) { season_ = f.season; banner_ = 0; banner_kind_ = 2; }
        const bool money = f.money && !replay_first_room(f.room);
        if (!money) money_ = false;
        else if (!money_ && (banner_ < 0 || banner_kind_ == 0)) { banner_ = 0; banner_kind_ = 1; money_ = true; }
        if (f.season < season_) season_ = f.season;
    }
    // No on-screen par clock (removed 4 Dec 2026 at the user's request); the
    // fast/par timing still scores the room-clear bonus.
    // Banner box: the clear banner sits above the bottom-centre replay monitor.
    Rect banner_box(const Frame& f) const {
        const int lines = banner_kind_ ? 1 : 2 + (banner_bonus_[0] + banner_bonus_[1] + banner_bonus_[2] > 0) + split_set_;
        const char* title = banner_kind_ == 1 ? "DOUBLE MONEY ROOM!" : banner_kind_ == 2 ? "SEASON " : "ROOM CLEARED";
        const int tw = text_width(title, 2) + (banner_kind_ == 2 ? 16 : 0);
        const int bw = std::max(tw, 8 * 46) + 24, bh = 30 + 11 * lines;
        const int target = banner_kind_ ? std::max(16, f.height / 4 - bh / 2) : std::max(16, f.height - 148 - 22 - bh);
        return {f.width / 2 - bw / 2, target, bw, bh};
    }
    std::array<ItemName, kMaxNames> names_{};

    void draw_call(Canvas& c, const Frame& f, const Options& o) const {
        if (call_.ev < 0 || !call_.text || !blink(call_.age, kCallLife, 14)) return;
        const auto& b = kBanks[std::size_t(call_.ev)];
        const int a = call_.age;
        // Compact 3x5 font for every call-out (8x8 was still too big over play).
        const int scale = 1;
        // Rises briefly into place, then holds still so it can be read.
        const int w = small_width(call_.text, scale), lift = std::min(a, 8);
        int x, y;
        // While the room is fought over, on the wall above the rear door: no words over the enemies.
        if (call_.wall) { x = f.width / 2 - w / 2; y = 6; }
        else if (call_.player >= 0) { x = int(call_.x) - w / 2; y = int(call_.y) - 28 - lift; }
        else { x = f.width / 2 - w / 2; y = f.height * 3 / 10 - lift / 2; }
        if (banner_ >= 0) {   // keep clear of the marquee
            const Rect b = banner_box(f);
            if (x < b.x + b.w && b.x < x + w && y < b.y + b.h + 3 && b.y < y + 8) y = b.y + b.h + 6;
        }
        x = std::clamp(x, 4, std::max(4, f.width - w - 4));
        y = std::max(4, y);
        // Steady colour on a dark plate: readable over any floor, gore or blast.
        const std::uint32_t col = (a & 2) && a < 6 && !o.reduce_flashing ? kWhite : b.color;
        c.fill(x - 3, y - 3, w + 6, 5 * scale + 6, kInk);
        text_small(c, call_.text, x, y, scale, col, kInk);
    }

    void draw_banner(Canvas& c, const Frame& f, const Options& o) const {
        const int a = banner_;
        if (a >= kBannerLife - 16 && (a & 1)) return;   // blink out
        const std::string title = banner_kind_ == 1 ? "DOUBLE MONEY ROOM!"
                                : banner_kind_ == 2 ? "SEASON " + std::to_string(season_ + 1) + "!" : "ROOM CLEARED";
        const Rect box = banner_box(f);
        const int bw = box.w, bh = box.h, bx = box.x, target = box.y;
        const int tw = text_width(title, 2);
        // Drop in with a little overshoot.
        int by = target;
        if (a < 8) by = target - (8 - a) * (8 - a) * 2;
        else if (a < 12) by = target + (12 - a) / 2;
        // Plate with a chasing bulb marquee.
        c.fill(bx - 1, by - 1, bw + 2, bh + 2, kInk);
        c.fill(bx, by, bw, bh, 0x2a0b3cu);
        c.fill(bx + 3, by + 3, bw - 6, bh - 6, 0x1a0726u);
        const int chase = o.reduce_flashing ? 0 : (a >> 2);
        int bulb = 0;
        auto lamp = [&](int x, int y) {
            const bool lit = ((bulb++ + chase) % 3) == 0;
            c.fill(x, y, 2, 2, lit ? kWhite : 0xc8641eu);
        };
        for (int x = bx + 2; x < bx + bw - 2; x += 5) lamp(x, by + 1);
        for (int y = by + 6; y < by + bh - 3; y += 5) lamp(bx + bw - 3, y);
        for (int x = bx + bw - 5; x > bx; x -= 5) lamp(x, by + bh - 3);
        for (int y = by + bh - 8; y > by + 3; y -= 5) lamp(bx + 1, y);
        static constexpr std::array<std::uint32_t, 4> cycle{0xffffffu, 0xffe27au, 0xff9f1au, 0xffe27au};
        const std::uint32_t col = o.reduce_flashing ? 0xffe27au : cycle[std::size_t((a >> 2) & 3)];
        const int tx = f.width / 2 - tw / 2;
        text8(c, title, tx + 2, by + 8 + 2, 2, kInk, kInk, 1);   // drop shadow
        text8(c, title, tx, by + 8, 2, col, kInk, 1);
        // Lines type out one character a frame, one after another.
        std::vector<std::pair<std::string, std::uint32_t>> lines;
        char line[64];
        if (banner_kind_ == 1) lines.push_back({"KILLS PAY DOUBLE IN THIS ROOM!", 0x3ddc84u});
        else if (banner_kind_ == 2) lines.push_back({"MORE CONTESTANTS, TOUGHER BOSSES - SAME SCORE!", 0xffe27au});
        else {
            std::snprintf(line, sizeof line, "KILLS %d  TIME %d:%02d", banner_kills_, banner_seconds_ / 60, banner_seconds_ % 60);
            if (banner_par_ > 0) std::snprintf(line + std::strlen(line), sizeof line - std::strlen(line), "  PAR %d:%02d", banner_par_ / 60 / 60, banner_par_ / 60 % 60);
            lines.push_back({line, kWhite});
            std::string bonus;
            static constexpr const char* kWhat[3] = {"NO DEATH", "FAST CLEAR", "CHAINS"};
            for (int k = 0; k < 3; ++k)
                if (banner_bonus_[std::size_t(k)] > 0)
                    bonus += (bonus.empty() ? "" : "  ") + std::string(kWhat[k]) + " +" + money_text(banner_bonus_[std::size_t(k)]);
            if (!bonus.empty()) lines.push_back({bonus, 0xffe27au});
            if (split_set_) {
                if (!split_known_) lines.push_back({"ROOM RECORD SET!", 0x7ffcffu});
                else if (split_ >= 0) lines.push_back({"+" + money_text(split_) + " AHEAD OF YOUR BEST", 0x3ddc84u});
                else lines.push_back({"-" + money_text(split_) + " BEHIND YOUR BEST", 0xff6f6fu});
            }
        }
        int budget = a - 14;
        for (std::size_t k = 0; k < lines.size() && budget > 0; ++k) {
            const auto& [s, lc] = lines[k];
            const std::string shown = s.substr(0, std::min<std::size_t>(s.size(), std::size_t(budget)));
            text8(c, shown, f.width / 2 - text_width(s, 1) / 2, by + 28 + int(k) * 11, 1, lc, kInk);
            budget -= int(s.size());
        }
    }

    // ---- Post-room / post-replay companion catchphrase comic speech bubbles ----
    static constexpr int kCompQuipLife = 180;   // 3.0 s on screen
    struct CompanionQuip {
        int slot = -1, character = 0, age = 0, life = kCompQuipLife;
        int x = 0, y = 0;
        std::uint32_t edge = 0x38e0ffu;
        const char* text = nullptr;
    };
    void clear_companion_quips() {
        for (auto& q : comp_quips_) q = {};
        comp_post_armed_ = false; comp_had_hold_ = false; comp_delay_ = 0; comp_stage_ = 0;
    }
    const char* pick_companion_line(int slot, int character, bool money_room) {
        std::array<const char*, 20> pool{};
        int count = 0;
        auto push = [&](const char* s) {
            if (!s || !*s || count >= int(pool.size())) return;
            for (int i = 0; i < count; ++i) if (std::strcmp(pool[std::size_t(i)], s) == 0) return;
            pool[std::size_t(count++)] = s;
        };
        if (const auto* cc = character::calls(character)) {
            // Suitable standing-victory lines: Big (screen-clear signatures), Taunt (swagger/banter),
            // Kill (victorious one-liners), plus Money on Double Money rooms. Never Hurt/Weapon/Comeback.
            using K = character::CallKind;
            const auto add_kind = [&](K k) {
                const auto& lines = cc->say[std::size_t(k)];
                const int m = character::call_lines(lines);
                for (int i = 0; i < m; ++i) push(lines[std::size_t(i)]);
            };
            add_kind(K::Big);
            add_kind(K::Taunt);
            add_kind(K::Kill);
            if (money_room) add_kind(K::Money);
        } else {
            static constexpr const char* kContestantLines[] = {
                "BIG MONEY! BIG PRIZES!", "TOTAL CARNAGE! I LOVE IT!",
                "WHAT A SHOW, FOLKS!", "NOT EVEN A SCRATCH!",
                "NEXT ROOM, PLEASE!", "RATINGS THROUGH THE ROOF!"
            };
            for (const char* s : kContestantLines) push(s);
        }
        if (count <= 0) return nullptr;
        const auto s = std::size_t(slot % kMaxQuipSlots);
        if (comp_char_[s] != character) { comp_char_[s] = character; comp_used_[s] = 0u; comp_last_[s] = -1; }
        const std::uint32_t all = count >= 32 ? ~0u : ((1u << count) - 1u);
        const bool fresh = (comp_used_[s] & all) == all;
        if (fresh) comp_used_[s] = 0u;
        int pick = int(next() % std::uint32_t(count));
        for (int tries = 0; tries < count; ++tries) {
            const bool used = (comp_used_[s] & (1u << pick)) != 0u;
            if (!used && (!fresh || count == 1 || pick != comp_last_[s])) break;
            pick = (pick + 1) % count;
        }
        comp_used_[s] |= (1u << pick);
        comp_last_[s] = pick;
        return pool[std::size_t(pick)];
    }
    void step_companion_quips(const Frame& f) {
        // Track live companion positions and expire finished bubbles.
        const int n = std::clamp(f.companion_count, 0, int(f.companions.size()));
        const CompanionTag* by_slot[kMaxQuipSlots]{};
        for (int i = 0; i < n; ++i) {
            const auto& ct = f.companions[std::size_t(i)];
            const int sl = ct.slot >= 0 && ct.slot < kMaxQuipSlots ? ct.slot : i;
            if (sl >= 0 && sl < kMaxQuipSlots && ct.standing) by_slot[sl] = &ct;
        }
        for (int s = 0; s < kMaxQuipSlots; ++s) {
            auto& q = comp_quips_[std::size_t(s)];
            if (!q.text) continue;
            if (by_slot[s]) { q.x = by_slot[s]->x; q.y = by_slot[s]->y; }
            if (++q.age >= q.life) q = {};
        }
        if (!room_cleared_ || holding_ || !f.live || !comp_post_armed_) return;
        int standing_count = 0;
        for (int s = 0; s < kMaxQuipSlots; ++s) if (by_slot[s]) ++standing_count;
        if (standing_count == 0) return;
        if (comp_delay_ > 0) { --comp_delay_; return; }
        auto find_standing = [&](int start, int exclude) {
            for (int k = 0; k < kMaxQuipSlots; ++k) {
                const int sl = (start + k) % kMaxQuipSlots;
                if (sl != exclude && by_slot[sl]) return sl;
            }
            return -1;
        };
        auto launch = [&](int sl) {
            if (sl < 0 || sl >= kMaxQuipSlots) return false;
            const CompanionTag* ct = by_slot[sl];
            if (!ct) return false;
            const char* line = pick_companion_line(sl, ct->character, f.money);
            if (!line) return false;
            static constexpr std::uint32_t kDefaultEdges[kMaxQuipSlots] = {0x38e0ffu, 0x5cff7au, 0xffb838u, 0xff5ce6u, 0xff8c18u, 0xc070ffu};
            auto& q = comp_quips_[std::size_t(sl)];
            q.slot = sl; q.character = ct->character; q.age = 0; q.life = kCompQuipLife;
            q.x = ct->x; q.y = ct->y;
            q.edge = ct->edge ? ct->edge : kDefaultEdges[std::size_t(sl)];
            q.text = line;
            return true;
        };
        if (comp_stage_ == 0) {
            const int first = find_standing(comp_next_slot_ % kMaxQuipSlots, -1);
            if (first < 0) return;
            launch(first);
            const int other = find_standing((first + 1) % kMaxQuipSlots, first);
            if (other >= 0) {
                comp_next_slot_ = other;
                comp_stage_ = 1;
                comp_delay_ = 48;   // 0.8s later, partner chimes in!
            } else {
                comp_next_slot_ = (first + 1) % kMaxQuipSlots;
                comp_stage_ = 2;
                comp_delay_ = 240;  // 4.0s later, idle linger quip if still standing around
            }
        } else if (comp_stage_ == 1) {
            const int second = find_standing(comp_next_slot_ % kMaxQuipSlots, -1);
            if (second >= 0) {
                launch(second);
                comp_next_slot_ = (second + 1) % kMaxQuipSlots;
            }
            comp_stage_ = 2;
            comp_delay_ = 240;
        } else {
            if (companion_quips_live() > 0) return;
            const int pick = find_standing(comp_next_slot_ % kMaxQuipSlots, -1);
            if (pick < 0) return;
            launch(pick);
            comp_next_slot_ = (pick + 1) % kMaxQuipSlots;
            comp_delay_ = 250;
        }
    }
    static std::uint32_t mix_rgb(std::uint32_t a, std::uint32_t b, int t) {
        const int r = int((a >> 16) & 255u) + ((int((b >> 16) & 255u) - int((a >> 16) & 255u)) * t) / 255;
        const int g = int((a >> 8) & 255u) + ((int((b >> 8) & 255u) - int((a >> 8) & 255u)) * t) / 255;
        const int bl = int(a & 255u) + ((int(b & 255u) - int(a & 255u)) * t) / 255;
        return (std::uint32_t(r) << 16) | (std::uint32_t(g) << 8) | std::uint32_t(bl);
    }
    void draw_companion_quips(Canvas& c, const Frame& f, const Options& o) const {
        std::array<Rect, kMaxQuipSlots> placed{};
        int placed_n = 0;
        for (int s = 0; s < kMaxQuipSlots; ++s) {
            const auto& q = comp_quips_[std::size_t(s)];
            if (!q.text || q.age >= q.life || !blink(q.age, q.life, 14)) continue;
            const std::string_view full(q.text);
            const std::size_t shown_n = std::min<std::size_t>(full.size(), std::size_t(1 + q.age / 2));
            const std::string_view shown = full.substr(0, shown_n);
            const int bw = small_width(full, 1) + 8;
            const int bh = 11;
            const int pop = q.age < 5 ? (5 - q.age) : (q.age < 9 ? -1 : 0);
            const int bob = o.reduce_flashing ? 0 : (((q.age / 24) & 1) ? 1 : 0);
            const int bx = std::clamp(q.x - bw / 2, 4, std::max(4, f.width - bw - 4));
            int by = std::clamp(q.y - 46 - bh + pop - bob, 6, std::max(6, f.height - bh - 10));
            if (banner_ >= 0) {
                const Rect bb = banner_box(f);
                if (bx < bb.x + bb.w + 2 && bb.x < bx + bw + 2 && by < bb.y + bb.h + 4 && bb.y < by + bh + 4)
                    by = std::max(6, bb.y - bh - 6);
            }
            for (int j = 0; j < placed_n; ++j) {
                const auto& r = placed[std::size_t(j)];
                if (bx < r.x + r.w + 2 && bx + bw + 2 > r.x && by < r.y + r.h + 5 && by + bh + 5 > r.y)
                    by = std::max(4, r.y - bh - 6);
            }
            placed[std::size_t(placed_n++)] = {bx, by, bw, bh};
            const std::uint32_t rim = q.edge;
            const std::uint32_t hi = mix_rgb(rim, kWhite, 128);
            const std::uint32_t bg = 0x140a24u;
            // Drop shadow
            c.fill(bx + 2, by + 2, bw - 2, bh, kInk);
            // Rounded comic speech bubble body + rim
            c.fill(bx + 1, by, bw - 2, 1, rim);
            c.fill(bx + 1, by + bh - 1, bw - 2, 1, rim);
            c.fill(bx, by + 1, 1, bh - 2, rim);
            c.fill(bx + bw - 1, by + 1, 1, bh - 2, rim);
            c.fill(bx + 1, by + 1, bw - 2, bh - 2, bg);
            c.fill(bx + 2, by + 1, bw - 4, 1, hi);
            // Pointer tail aimed down toward the companion's head
            const int tx = std::clamp(q.x, bx + 5, bx + bw - 6);
            for (int dy = 0; dy < 4; ++dy) {
                const int half = 3 - dy;
                c.put(tx - half, by + bh - 1 + dy, rim);
                c.put(tx + half, by + bh - 1 + dy, rim);
                if (half > 0) c.fill(tx - half + 1, by + bh - 1 + dy, half * 2 - 1, 1, bg);
            }
            c.put(tx, by + bh + 3, rim);
            const std::uint32_t ink = (q.age < 4 && !o.reduce_flashing) ? 0xffe27au : kWhite;
            text_small(c, shown, bx + 4, by + 3, 1, ink, kInk);
        }
    }

    // Announcer state.
    int calls_ = 2;   // Options::callouts of the frame being stepped
    std::array<int, 2> chars_{};   // Options::character of the frame being stepped
    struct Deck { int character = 0; unsigned used = 0; int last = -1; };   // lines already dealt
    std::array<std::array<Deck, character::kCallKinds>, 2> deck_{};
    Call call_{}, pending_{};
    std::uint64_t quiet_until_ = 0, room_tick_ = 0, quiet_since_ = 0;
    std::array<std::uint64_t, std::size_t(Ev::Count)> ready_{};
    std::array<int, std::size_t(Ev::Count)> last_say_ = [] { std::array<int, std::size_t(Ev::Count)> a{}; a.fill(-1); return a; }();
    std::array<int, 2> chain_{}, chain_level_{-1, -1}, lives_{-1, -1}, pickup_variant_{};
    std::array<int, 2> score_level_{-1, -1}, shop_count_{}, drive_kills_{};
    std::array<std::uint64_t, 2> shop_tick_{}, drive_tick_{}, combo_start_{}, camp_tick_{};
    std::array<float, 2> camp_x_{}, camp_y_{};
    std::array<bool, 2> drive_said_{true, true}, marathon_said_{};
    std::uint64_t cash_tick_ = 0, exit_tick_ = 0;
    int cash_count_ = 0, leader_ = -1;
    bool room_death_ = false, survivor_said_ = false, linger_said_ = false;
    std::array<std::uint64_t, 2> chain_tick_{}, death_tick_{};
    std::uint64_t tick_ = 0, room_start_ = 0, last_kill_ = 0, clear_report_ = 0;
    bool room_cleared_ = false;
    float last_kill_x_ = -1, last_kill_y_ = -1;
    float cam_x_ = 0, cam_y_ = 0;   // camera of the frame being stepped
    bool live_ = false, exit_seen_ = false;
    std::uint32_t room_ = 0;
    int room_kills_ = 0, banner_ = -1, banner_kills_ = 0, banner_seconds_ = 0;
    std::array<std::int64_t, 2> score_{-1, -1};
    std::array<Combo, 2> combo_{};
    std::array<bool, 2> pickup_{};
    bool holding_ = false;
    static constexpr int kMaxQuipSlots = 6;
    static_assert(kMaxQuipSlots == std::tuple_size_v<decltype(Frame::companions)>);
    std::array<CompanionQuip, kMaxQuipSlots> comp_quips_{};
    std::array<std::uint32_t, kMaxQuipSlots> comp_used_{};
    std::array<int, kMaxQuipSlots> comp_last_{-1, -1, -1, -1}, comp_char_{-1, -1, -1, -1};
    bool comp_post_armed_ = false, comp_had_hold_ = false;
    int comp_delay_ = 0, comp_stage_ = 0, comp_next_slot_ = 0;
    Rect particle_room_{};            // the live viewport the particles belong to
    std::uint32_t particle_room_id_ = 0;
    std::vector<Particle> bits_;
    int bits_next_ = 0;
    std::array<std::vector<Kill>, 2> attr_mine_{};
    std::vector<Volley> volleys_;
    int volley_clock_ = 0;
};

// ------------------------------------------------------------------ rectangles
inline bool overlaps(const Rect& a, const Rect& b, int margin = 3) {
    return a.w > 0 && b.w > 0 && a.x < b.x + b.w + margin && b.x < a.x + a.w + margin &&
           a.y < b.y + b.h + margin && b.y < a.y + a.h + margin;
}

// ------------------------------------------------------------------ replay
// Studio-monitor instant replay of the round's biggest massacre. Every
// presented live frame is kept at full resolution (RGB555: the arcade palette
// is 5-5-5, so pens are exact) in a short ring. Kills are grouped by time and
// place; whenever a group beats the round's best, its frames are copied (a
// crop around the group) into the clip. When the room clears, the monitor
// plays that clip as a 1:1 game-pixel camera: real time in, slow motion from
// just before the first kill of the group to just after the last, real time
// out. The camera glides between the group's kills and always keeps the whole
// group in shot. Capture pauses while it plays.
class Replay {
public:
    static constexpr int kRing = 256, kAfter = 60, kDelay = 45;
    static constexpr int kGroupSpan = 120;                  // kills of one group happen within 2 s
    static constexpr int kGroupW = 192, kGroupH = 96;       // ...and fit this box (camera minus margins)
    static constexpr int kPre = 60, kPost = 45, kSlowIn = 24, kSlowOut = 24, kLag = 45;
    static constexpr float kSlow = .35f;
    static constexpr int kOpen = 8;
    static constexpr int kViewW = 240, kViewH = 132;        // camera window, game pixels shown 1:1
    static constexpr int kCropW = 300, kCropH = 168;        // stored crop around the group

    int tw = 0, th = 0;   // picture size on screen (camera window)

    void reset() { count_ = 0; head_ = 0; state_ = State::Idle; kills_.clear(); best_ = {}; clip_frames_.clear(); pend_ = {}; }
    bool playing() const { return state_ == State::Playing || state_ == State::Opening || state_ == State::Closing; }
    bool armed() const { return state_ == State::Armed; }
    int group_size() const { return pend_.on ? pend_.g.count : best_.count; }

    // Composite one presented frame: arcade pens plus the show canvas on top.
    // `who` (optional) supplies this frame's kills and room.
    void capture(std::uint64_t frame, const std::uint16_t* src, int stride, int width, int height,
                 std::span<const std::uint32_t> pens, const Canvas& overlay, const Frame* who = nullptr) {
        if (playing()) return;
        if (width != fw_ || height != fh_) {
            fw_ = width; fh_ = height; tw = std::min(kViewW, fw_); th = std::min(kViewH, fh_);
            cw_ = std::min(kCropW, fw_); ch_ = std::min(kCropH, fh_);
            // Uninitialised: only written slots are read, and the OS maps the pages
            // as the ring fills (zero-filling 72 MB here stalled the first live frame).
            ring_.reset(new std::uint16_t[std::size_t(kRing) * fw_ * fh_]); frames_.assign(kRing, 0); count_ = 0; head_ = 0;
            // Full-size clip buffers up front: growing them while a massacre is
            // being staged reallocated and copied up to 13 MB at a time.
            clip_.reserve(std::size_t(kRing) * cw_ * ch_); stage_.reserve(std::size_t(kRing) * cw_ * ch_);
            clip_frames_.reserve(kRing); stage_frames_.reserve(kRing);
            kills_.clear(); best_ = {}; clip_frames_.clear(); pend_ = {};
        }
        if (who && who->room != room_) { room_ = who->room; kills_.clear(); best_ = {}; clip_frames_.clear(); pend_ = {}; }
        // A pending clip copies its oldest frames before the ring overwrites them.
        if (pend_.on && count_ == kRing) {
            const auto evicted = frames_[std::size_t(head_)];
            while (pend_.on && evicted >= pend_.next && evicted <= pend_.to && stage_one()) {}
        }
        std::uint16_t* dst = ring_.get() + std::size_t(head_) * fw_ * fh_;
        // Pens convert once per frame (4096 entries), not once per pixel.
        auto to555 = [](std::uint32_t c) {
            return std::uint16_t(((c >> 9) & 0x7c00u) | ((c >> 6) & 0x03e0u) | ((c >> 3) & 0x001fu));
        };
        for (unsigned pen = 0; pen < pen555_.size(); ++pen) pen555_[pen] = to555(pen < pens.size() ? pens[pen] : 0);
        for (int y = 0; y < fh_; ++y) {
            const std::uint16_t* s = src + std::size_t(y) * stride;
            std::uint16_t* d = dst + std::size_t(y) * fw_;
            const std::uint32_t* o = overlay.px && y < overlay.h ? overlay.px + std::size_t(y) * overlay.w : nullptr;
            const int ow = o ? std::min(fw_, overlay.w) : 0;
            for (int x = 0; x < ow; ++x) d[x] = o[x] == kKey ? pen555_[s[x] & 0x0fffu] : to555(o[x]);
            for (int x = ow; x < fw_; ++x) d[x] = pen555_[s[x] & 0x0fffu];
        }
        frames_[std::size_t(head_)] = frame;
        head_ = (head_ + 1) % kRing;
        count_ = std::min(count_ + 1, kRing);
        if (who)
            for (const auto& k : who->kills)
                if (kills_.size() < 1024) kills_.push_back({frame, k.x - float(who->camera_x), k.y - float(who->camera_y)});
        if (frame > std::uint64_t(kLag)) consider(frame - kLag, frame);
        for (int k = 0; k < kStagePerFrame && pend_.on; ++k) stage_one();
    }

    // Room cleared on `frame`. Plays the best group after a short tail and pause.
    void trigger(std::uint64_t frame) {
        if (playing() || count_ < 60) return;
        state_ = State::Armed; armed_at_ = frame;
    }

    void step(std::uint64_t frame, bool live_room_changed, bool enabled) {
        if (!enabled) { if (state_ != State::Idle) state_ = State::Idle; return; }
        if (state_ == State::Armed && (live_room_changed || frame >= armed_at_ + kAfter + kDelay)) start(frame);
        else if (state_ == State::Opening && ++anim_ >= kOpen) { state_ = State::Playing; anim_ = 0; }
        else if (state_ == State::Playing) {
            cursor_ += slow_motion() ? kSlow : 1.0;
            if (cursor_ >= double(clip_frames_.back())) { state_ = State::Closing; anim_ = 0; }
            follow(.08f);
        } else if (state_ == State::Closing && ++anim_ >= kOpen) reset();
    }

    bool slow_motion() const {
        return state_ == State::Playing && cursor_ > double(best_.first) - kSlowIn && cursor_ < double(best_.last) + kSlowOut;
    }
    // Top-left of the camera window in captured frame pixels.
    int view_x() const { return clamp_view(cam_x_, tw, cx0_, cw_); }
    int view_y() const { return clamp_view(cam_y_, th, cy0_, ch_); }

    // Draw the monitor into the canvas at (x, y) (outer bezel origin).
    void render(Canvas& c, int x, int y, std::uint64_t tick, bool reduce_flashing) const {
        if (!playing() || !tw) return;
        const int bw = tw + 8, bh = th + 8;
        float open = 1.f;   // CRT power-on / power-off: a bright line opens to the picture
        if (state_ == State::Opening) open = float(anim_ + 1) / kOpen;
        if (state_ == State::Closing) open = 1.f - float(anim_ + 1) / kOpen;
        const int vis = std::max(1, int(float(th) * open));
        c.fill(x - 1, y - 1, bw + 2, bh + 2, kInk);
        c.fill(x, y, bw, bh, 0x3a3a46u);
        c.fill(x + 1, y + 1, bw - 2, 1, 0x8a8a9au);
        c.fill(x + 1, y + 1, 1, bh - 2, 0x8a8a9au);
        c.fill(x + 3, y + 3, bw - 6, bh - 6, 0x0b0b10u);
        const int px = x + 4, py = y + 4 + (th - vis) / 2;
        const std::uint16_t* frame = picture();
        const std::uint16_t* next = picture(1);
        const int mix = next && next != frame ? int(blend() * 256.f) : 0;   // slow motion: cross-fade frames
        const int vx = view_x() - cx0_, vy = view_y() - cy0_;
        const int roll = int(tick % std::uint64_t(th + 24)) - 12;
        for (int j = 0; j < vis; ++j) {
            const int sy = state_ == State::Playing ? j : (th / 2 - vis / 2 + j);
            for (int i = 0; i < tw; ++i) {
                std::uint32_t col = 0xe8f0ffu;
                if (state_ == State::Playing && frame) {
                    const std::size_t at = std::size_t(vy + sy) * cw_ + std::size_t(vx + i);
                    std::uint16_t v = frame[at];
                    if (mix) {
                        const std::uint16_t u = next[at];
                        auto lerp5 = [&](int s) { const int a5 = (v >> s) & 31, b5 = (u >> s) & 31; return std::uint16_t(((a5 * (256 - mix) + b5 * mix + 128) >> 8) << s); };
                        v = std::uint16_t(lerp5(10) | lerp5(5) | lerp5(0));
                    }
                    auto ch = [](unsigned f) { return (f << 3) | (f >> 2); };
                    col = (ch((v >> 10) & 31u) << 16) | (ch((v >> 5) & 31u) << 8) | ch(v & 31u);
                    if (std::abs(sy - roll) < 3) col = brighten(col);
                }
                if (col == kKey || col == kGlassKey) col ^= 1;
                c.put(px + i, py + j, col);
            }
        }
        if (state_ != State::Playing) return;
        // On-air tab: "REPLAY" with a blinking tally light, "SLO-MO" through the massacre, then the body count.
        const bool slow = slow_motion();
        const char* label = slow ? "SLO-MO" : "REPLAY";
        const int lw = text_width(label, 1) + 14;
        c.fill(x + 2, y - 11, lw, 11, kInk);
        c.fill(x + 3, y - 10, lw - 2, 10, slow ? 0x8a5a00u : 0xc8102eu);
        if (reduce_flashing || ((tick >> 4) & 1)) c.fill(x + 6, y - 7, 4, 4, slow ? 0xffe27au : kWhite);
        text8(c, label, x + 13, y - 9, 1, slow ? 0xffe27au : kWhite, slow ? 0x8a5a00u : 0xc8102eu, 0);
        if (best_.count > 1 && cursor_ >= double(best_.first)) {
            int dead = 0;
            for (const auto& k : best_.members) dead += double(k.frame) <= cursor_;
            const std::string s = "x" + std::to_string(dead);
            const int sw = small_width(s, 2);
            c.fill(x + bw - sw - 10, y - 13, sw + 8, 14, kInk);
            text_small(c, s, x + bw - sw - 6, y - 11, 2, slow ? 0xffe27au : kWhite, kInk);
        }
    }

private:
    enum class State : std::uint8_t { Idle, Armed, Opening, Playing, Closing };
    struct KillAt { std::uint64_t frame; float x, y; };
    struct Group { int count = 0; std::uint64_t first = 0, last = 0; float x0 = 0, y0 = 0, x1 = 0, y1 = 0; std::vector<KillAt> members; };
    static std::uint32_t brighten(std::uint32_t c) {
        auto ch = [&](int s) { return std::min(255u, ((c >> s) & 255u) + 28u) << s; };
        return ch(16) | ch(8) | ch(0);
    }
    static int clamp_view(float centre, int size, int lo, int span) {
        return std::clamp(int(std::lround(centre)) - size / 2, lo, lo + std::max(0, span - size));
    }
    // Largest group of kills that ended by `hi`, in a window of kGroupSpan frames
    // and a kGroupW x kGroupH box; a new best is copied out of the ring.
    void consider(std::uint64_t hi, std::uint64_t newest) {
        const std::uint64_t lo = hi > std::uint64_t(kGroupSpan) ? hi - kGroupSpan : 0;
        std::vector<const KillAt*> win;
        for (const auto& k : kills_) if (k.frame >= lo && k.frame <= hi) win.push_back(&k);
        const int best = pend_.on ? pend_.g.count : best_.count;
        if (int(win.size()) <= best) return;
        Group g;
        for (const auto* a : win) {
            Group t;
            for (const auto* k : win)
                if (std::fabs(k->x - a->x) <= kGroupW / 2 && std::fabs(k->y - a->y) <= kGroupH / 2) {
                    if (!t.count) { t.first = k->frame; t.x0 = t.x1 = k->x; t.y0 = t.y1 = k->y; }
                    ++t.count; t.members.push_back(*k);
                    t.first = std::min(t.first, k->frame); t.last = std::max(t.last, k->frame);
                    t.x0 = std::min(t.x0, k->x); t.x1 = std::max(t.x1, k->x); t.y0 = std::min(t.y0, k->y); t.y1 = std::max(t.y1, k->y);
                }
            if (t.count > g.count) g = std::move(t);
        }
        if (g.count > best) save(std::move(g), newest);
    }
    // A new best group is copied out of the ring incrementally (kStagePerFrame
    // frames per capture, oldest first, always ahead of eviction). Copying the
    // whole clip at once on every kill of a massacre stalled frames by 3-12 ms.
    void save(Group g, std::uint64_t newest) {
        const std::uint64_t from = g.first > std::uint64_t(kPre) ? g.first - kPre : 0, to = std::min(newest, g.last + kPost);
        pend_.on = true;
        pend_.from = pend_.next = from; pend_.to = to;
        pend_.cx0 = std::clamp(int((g.x0 + g.x1) * .5f) - cw_ / 2, 0, fw_ - cw_);
        pend_.cy0 = std::clamp(int((g.y0 + g.y1) * .5f) - ch_ / 2, 0, fh_ - ch_);
        pend_.g = std::move(g);
        stage_.clear(); stage_frames_.clear();
    }
    // Copy the oldest pending frame; false (and the clip committed) when done.
    bool stage_one() {
        int slot = -1;
        std::uint64_t at = ~std::uint64_t(0);
        for (int k = 0; k < count_; ++k) {
            const int i = (head_ - 1 - k + 2 * kRing) % kRing;
            const auto f = frames_[std::size_t(i)];
            if (f >= pend_.next && f <= pend_.to && f < at) { at = f; slot = i; }
        }
        if (slot < 0) {
            clip_.swap(stage_); clip_frames_.swap(stage_frames_);
            cx0_ = pend_.cx0; cy0_ = pend_.cy0;
            best_ = clip_frames_.empty() ? Group{} : std::move(pend_.g);
            pend_ = {}; stage_.clear(); stage_frames_.clear();
            return false;
        }
        const std::uint16_t* f = ring_.get() + std::size_t(slot) * fw_ * fh_;
        for (int y = 0; y < ch_; ++y)
            stage_.insert(stage_.end(), f + std::size_t(pend_.cy0 + y) * fw_ + pend_.cx0, f + std::size_t(pend_.cy0 + y) * fw_ + pend_.cx0 + cw_);
        stage_frames_.push_back(at);
        pend_.next = at + 1;
        return true;
    }
    void start(std::uint64_t now) {
        consider(now, now);   // the last kills of the room, with the whole tail now in the ring
        while (pend_.on && stage_one()) {}
        if (best_.count < kReplayMinKills || clip_frames_.empty()) { state_ = State::Idle; return; }
        cursor_ = double(clip_frames_.front());
        follow(1.f);
        state_ = State::Opening; anim_ = 0;
    }
    // Camera: a time-weighted centre of the group's kills (the ones dying now
    // count most), pulled so the group's whole box stays in the window.
    void follow(float rate) {
        float sx = 0, sy = 0, sw = 0;
        for (const auto& k : best_.members) {
            const float w = std::exp(-std::fabs(float(double(k.frame) - cursor_)) / 40.f) + .05f;
            sx += k.x * w; sy += k.y * w; sw += w;
        }
        float tx = sw > 0 ? sx / sw : float(cx0_ + cw_ / 2), ty = sw > 0 ? sy / sw : float(cy0_ + ch_ / 2);
        const float mx = 18, my = 14;   // keep the group box this far inside the window
        tx = std::clamp(tx, best_.x1 + mx - tw * .5f, best_.x0 - mx + tw * .5f);
        ty = std::clamp(ty, best_.y1 + my - th * .5f, best_.y0 - my + th * .5f);
        cam_x_ += (tx - cam_x_) * rate; cam_y_ += (ty - cam_y_) * rate;
    }
    std::size_t clip_index() const {
        const auto want = std::uint64_t(cursor_);
        std::size_t i = 0;
        while (i + 1 < clip_frames_.size() && clip_frames_[i + 1] <= want) ++i;
        return i;
    }
    const std::uint16_t* picture(int ahead = 0) const {
        if (clip_frames_.empty()) return nullptr;
        const std::size_t i = std::min(clip_index() + std::size_t(ahead), clip_frames_.size() - 1);
        return clip_.data() + i * std::size_t(cw_) * ch_;
    }
    // Fraction of the way from the current clip frame to the next (slow motion
    // shows every source frame about three times; blending keeps it fluid).
    float blend() const {
        if (clip_frames_.size() < 2) return 0.f;
        const std::size_t i = clip_index();
        if (i + 1 >= clip_frames_.size()) return 0.f;
        const double a = double(clip_frames_[i]), b = double(clip_frames_[i + 1]);
        return b > a ? float(std::clamp((cursor_ - a) / (b - a), 0.0, 1.0)) : 0.f;
    }
    struct Pending { bool on = false; Group g; std::uint64_t from = 0, to = 0, next = 0; int cx0 = 0, cy0 = 0; };
    static constexpr int kStagePerFrame = 16;
    Pending pend_;
    std::array<std::uint16_t, 4096> pen555_{};
    std::unique_ptr<std::uint16_t[]> ring_;
    std::vector<std::uint16_t> clip_, stage_;
    std::vector<std::uint64_t> frames_, clip_frames_, stage_frames_;
    std::vector<KillAt> kills_;
    Group best_;
    int head_ = 0, count_ = 0, anim_ = 0, fw_ = 0, fh_ = 0, cw_ = 0, ch_ = 0, cx0_ = 0, cy0_ = 0;
    std::uint32_t room_ = 0xffffffffu;
    State state_ = State::Idle;
    std::uint64_t armed_at_ = 0;
    double cursor_ = 0;
    float cam_x_ = 0, cam_y_ = 0;
};

// Room-clear replay of the frames the player actually saw (the GPU presenter
// keeps them, every enhancement included). The game pauses; the clip plays in a
// large centre window on host time at the display rate, eases into slow motion
// over the best kill group, blends neighbouring frames, and closes on skip or end.
// This class owns only the timeline, group choice and camera; frames are tags
// (game frame numbers) the presenter resolves.
class BigReplay {
public:
    static constexpr int kKeep = 240;                       // presenter ring (ResidentEffects::kReplaySlots)
    static constexpr int kGroupSpan = 60;                   // 1.0 s of dense action
    static constexpr int kPeakSpan = 20;                    // 0.33 s core kill spike
    static constexpr float kShotW = 200.f, kShotH = 112.f;  // one localized camera shot (isolates one moment with companions)
    // Tight clip margins: straight into the main kill moment, short punchy tail.
    static constexpr int kPre = 18, kPost = 22, kSlowIn = 8, kSlowOut = 14, kMinClip = 18;
    static constexpr std::size_t kMaxKills = 16384;         // whole-room kill history
    static constexpr float kSlow = .25f, kZoom = .44f;
    static constexpr double kOpenMs = 240, kCloseMs = 200;
    static constexpr double kCutFreeze = 0.065, kKillFreeze = 0.028;   // hard cut / crisp per-kill beat
    enum class State { Idle, Opening, Playing, Closing };

    struct View {
        std::uint64_t a = 0, b = 0; float mix = 0;          // frame tags and blend
        float u0 = 0, v0 = 0, u1 = 1, v1 = 1;               // source crop (normalised)
        Rect win;                                           // window in frame pixels
        float open = 0;                                     // 0..1 open/close envelope
        float slow = 0;                                     // 0..1 slow-motion amount
        bool clip = false;                                  // presenter should read its pinned clip
        float flash = 0, chroma = 0;                        // hard-cut punch
        float burst = 0, pulse = 0;                         // zoom-burst energy / kill rim pulse
        double ms = 0;                                      // host time since start
    };

    void reset() { *this = BigReplay{}; }
    // One live arena frame (frame-relative kill positions). The whole room's
    // kills are kept: the winning moment may be long before the clear, but the
    // presenter only holds ~4 s, so the best clip is pinned while presentable.
    void record(const Frame& f) {
        if (f.room != room_) {
            room_ = f.room; kills_.clear(); oldest_ = f.frame; best_ = Group{};
            pin_pending_ = false; clip_ = false; clip_clear_ = true;
        }
        if (!newest_ || f.frame < newest_) {   // reset or rewind
            oldest_ = f.frame; kills_.clear(); best_ = Group{};
            pin_pending_ = false; clip_ = false; clip_clear_ = true;
        }
        newest_ = f.frame;
        if (replay_excluded_room(room_)) return;
        if (f.kills.empty() || kills_.size() >= kMaxKills) return;
        const auto prior = kills_.size();
        for (const auto& k : f.kills) {
            const float x = k.x - float(f.camera_x), y = k.y - float(f.camera_y);
            if (x >= 0 && x < f.width && y >= 0 && y < f.height)
                kills_.push_back({f.frame, x, y});
        }
        if (kills_.size() != prior) update_best();
    }
    // A pin request for the presenter's clip ring: copy these frame tags while
    // they are still in its live ring. `pin_done` commits the request after the
    // presenter confirms it has captured the last frame.
    bool pin_wanted(std::uint64_t& from, std::uint64_t& to, std::uint64_t& first_kill) const {
        if (!pin_pending_) return false;
        from = pin_from_; to = pin_to_; first_kill = best_.first;
        return true;
    }
    void pin_done(std::uint64_t actual_from) {
        pin_pending_ = false;
        clip_from_ = actual_from; clip_to_ = pin_to_; clip_ = true;
        if (std::getenv("STV_REPLAY_DEBUG"))
            std::fprintf(stderr, "BR pin count=%d peak=%d range=%llu..%llu newest=%llu\n",
                         best_.count, best_.peak_count, (unsigned long long)clip_from_, (unsigned long long)pin_to_, (unsigned long long)newest_);
    }
    bool take_clip_clear() { const bool c = clip_clear_; clip_clear_ = false; return c; }
    void set_money(bool m) { money_ = m; }
    bool using_clip() const { return clip_; }
    // Room cleared on `frame`; `available` = oldest frame the presenter still holds.
    bool start(std::uint64_t frame, std::uint64_t available, std::uint64_t captured, int fw, int fh) {
        if (state_ != State::Idle || fw <= 0 || fh <= 0 || replay_excluded_room(room_) ||
            best_.count < kReplayMinKills) return false;
        const auto& g = best_;
        auto from = lead_in(g.first);
        auto to = std::min(frame, g.last + kPost);
        const bool use_clip = clip_ && clip_from_ <= g.first && to <= clip_to_;
        if (!use_clip) {
            if (!available || g.first < available || captured < g.first) return false;
            from = std::max(from, available);
            to = std::min(to, captured);
            if (to < g.last) return false;
        } else from = std::max(from, clip_from_);
        if (to <= from || to - from < std::uint64_t(kMinClip)) return false;
        first_ = g.first; last_ = g.last;
        slow_first_ = g.slow_first;
        from_ = from; to_ = to; clip_ = use_clip;
        fw_ = fw; fh_ = fh;
        cursor_ = double(from_); rate_ = 1; ms_ = 0; t_ = 0; done_ = false;
        // Lock onto ONE fixed shot for the entire replay: start with the whole
        // screen visible, then slowly zoom into the chosen moment as slow-mo progresses.
        shot_x_ = g.peak_x; shot_y_ = g.peak_y;
        box_x0_ = g.x0; box_y0_ = g.y0; box_x1_ = g.x1; box_y1_ = g.y1;
        shot_zoom_ = fit_zoom();
        cam_x_ = fw * .5f;
        cam_y_ = fh * .5f;
        zoom_ = 1.f;
        freeze_ = 0; flash_ = chroma_ = pulse_ = 0; burst_ = .85f; slow_ = false; stamp_ms_ = 0;
        group_ = g.count; state_ = State::Opening;
        if (std::getenv("STV_REPLAY_DEBUG"))
            std::fprintf(stderr, "BR start frame=%llu avail=%llu room_oldest=%llu newest=%llu best=%d peak=%d first=%llu last=%llu from=%llu to=%llu use_clip=%d cf=%llu ct=%llu\n",
                         (unsigned long long)frame, (unsigned long long)available, (unsigned long long)oldest_,
                         (unsigned long long)newest_, best_.count, best_.peak_count, (unsigned long long)first_, (unsigned long long)last_,
                         (unsigned long long)from_, (unsigned long long)to_, int(use_clip),
                         (unsigned long long)clip_from_, (unsigned long long)clip_to_);
        return true;
    }
    // Host milliseconds since the last call; `hz` = game frames per second.
    void advance(double ms, double hz) {
        if (state_ == State::Idle) return;
        ms = std::clamp(ms, 0.0, 50.0);
        ms_ += ms; t_ += ms;
        // Punch envelopes decay on host time, even while a stutter holds the clip.
        flash_ = std::max(0.f, flash_ - float(ms / 210.0));
        chroma_ = std::max(0.f, chroma_ - float(ms / 280.0));
        burst_ = std::max(0.f, burst_ - float(ms / 340.0));
        pulse_ = std::max(0.f, pulse_ - float(ms / 220.0));
        stamp_ms_ = std::max(0.0, stamp_ms_ - ms);
        if (state_ == State::Opening && t_ >= kOpenMs) { state_ = State::Playing; t_ = 0; }
        if (state_ == State::Opening || state_ == State::Playing) {
            const bool slow = in_slow();
            if (slow && !slow_) {   // hard cut into the slow motion
                freeze_ = std::max(freeze_, kCutFreeze);
                flash_ = .85f; chroma_ = 1.f; burst_ = 1.f; stamp_ms_ = 1500;
            }
            slow_ = slow;
            const double want = slow ? kSlow : 1.0;
            rate_ += (want - rate_) * std::min(1.0, ms / 110.0);
            if (freeze_ > 0) freeze_ -= ms / 1000.0;
            else if (state_ == State::Playing) {
                const double prev = cursor_;
                cursor_ += ms * hz / 1000.0 * rate_;
                // Only kills from the ONE chosen shot add crisp beats and subtle rim pulse.
                // No zoom kick, channel split, white flash or per-kill starburst indicator.
                for (const auto& k : best_.members) {
                    if (k.frame <= prev || k.frame > cursor_ || k.frame < from_) continue;
                    freeze_ = std::max(freeze_, kKillFreeze);
                    pulse_ = 1.f;
                }
            }
            // Start with the whole screen visible (Opening + clip start), then slowly
            // and monotonically zoom onto the main action area as slow-mo progresses.
            const double span = std::max(1.0, double(to_ - from_) * 0.90);
            const float p = state_ == State::Opening ? 0.f : float(std::clamp((cursor_ - double(from_)) / span, 0.0, 1.0));
            const float ease = p * p * (3.f - 2.f * p);
            cam_x_ = fw_ * .5f + (shot_x_ - fw_ * .5f) * ease;
            cam_y_ = fh_ * .5f + (shot_y_ - fh_ * .5f) * ease;
            zoom_ = 1.f + (shot_zoom_ - 1.f) * ease;
            if (cursor_ >= double(to_)) { cursor_ = double(to_); state_ = State::Closing; t_ = 0; }
        } else if (state_ == State::Closing && t_ >= kCloseMs) { state_ = State::Idle; done_ = true; }
    }
    void skip() { if (state_ == State::Opening || state_ == State::Playing) { state_ = State::Closing; t_ = 0; } }
    bool active() const { return state_ != State::Idle; }
    State state() const { return state_; }
    // True once, after the window has closed.
    bool finished() { const bool d = done_; done_ = false; return d; }
    int group_size() const { return group_; }
    std::uint64_t from() const { return from_; }
    std::uint64_t to() const { return to_; }
    double cursor() const { return cursor_; }
    bool in_slow() const { return cursor_ > double(slow_first_) - kSlowIn && cursor_ < double(last_) + kSlowOut; }
    // Kills in the chosen shot on frames in (a, b], with their frame-relative x.
    template <class F> void kills_between(double a, double b, F&& f) const {
        for (const auto& k : best_.members)
            if (k.frame >= from_ && k.frame <= to_ && double(k.frame) > a && double(k.frame) <= b) f(k.x, fw_);
    }

    View view() const {
        View v;
        const std::uint64_t a = std::uint64_t(std::floor(cursor_));
        v.a = std::min(a, to_); v.b = std::min(a + 1, to_); v.mix = float(cursor_ - std::floor(cursor_));
        // Frame the ONE chosen shot with breathing room; zoom eases monotonically once.
        const float bx0 = std::max(0.f, box_x0_ - 28.f), bx1 = std::min(float(fw_), box_x1_ + 28.f);
        const float by0 = std::max(0.f, box_y0_ - 20.f), by1 = std::min(float(fh_), box_y1_ + 20.f);
        const float crop = std::clamp(std::max(shot_zoom_, zoom_), kZoom, 1.f);
        const float cw = fw_ * crop, ch = fh_ * crop;
        const float x0 = crop_origin(cam_x_, cw, float(fw_), bx0, bx1);
        const float y0 = crop_origin(cam_y_, ch, float(fh_), by0, by1);
        v.u0 = x0 / fw_; v.v0 = y0 / fh_; v.u1 = (x0 + cw) / fw_; v.v1 = (y0 + ch) / fh_;
        v.win = window(fw_, fh_);
        v.open = state_ == State::Opening ? float(std::min(1.0, t_ / kOpenMs))
               : state_ == State::Closing ? float(1.0 - std::min(1.0, t_ / kCloseMs)) : state_ == State::Playing ? 1.f : 0.f;
        v.slow = float(std::clamp((1.0 - rate_) / (1.0 - kSlow), 0.0, 1.0));
        v.clip = clip_;
        v.flash = flash_; v.chroma = chroma_;
        v.burst = burst_; v.pulse = pulse_;
        v.ms = ms_;
        return v;
    }
    // The window: 78% of the frame width at the frame's aspect, centred.
    static Rect window(int fw, int fh) {
        const int w = fw * 78 / 100, h = fh * 78 / 100;
        return {(fw - w) / 2, (fh - h) / 2 + 4, w, h};
    }
    // Clean replay: no text, tally, timecode, skip prompt, progress bar, body count, stamps,
    // or per-kill flash/starburst indicators (removed at user request).
    void render_labels([[maybe_unused]] Canvas& c, [[maybe_unused]] bool reduce_flashing) const {}

private:
    struct Kill { std::uint64_t frame; float x, y; };
    struct Group {
        int count = 0, peak_count = 0;
        std::uint64_t first = 0, last = 0, slow_first = 0;
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        float peak_x = 0, peak_y = 0;
        float spread = 1e9f;
        std::vector<Kill> members;
    };
    std::uint64_t lead_in(std::uint64_t first) const {
        return std::max(oldest_, first > kPre ? first - kPre : 0);
    }
    float fit_zoom() const {
        if (fw_ <= 0 || fh_ <= 0) return 1.f;
        const float bx0 = std::max(0.f, box_x0_ - 28.f), bx1 = std::min(float(fw_), box_x1_ + 28.f);
        const float by0 = std::max(0.f, box_y0_ - 20.f), by1 = std::min(float(fh_), box_y1_ + 20.f);
        return std::clamp(std::max((bx1 - bx0) / fw_, (by1 - by0) / fh_), kZoom, 1.f);
    }
    static float crop_origin(float centre, float size, float extent, float lo, float hi) {
        const float start = std::max(0.f, hi - size);
        const float end = std::min(extent - size, lo);
        return std::clamp(centre - size * .5f, start, std::max(start, end));
    }
    static bool better_group(const Group& a, const Group& b) {
        if (a.count != b.count) return a.count > b.count;
        if (a.peak_count != b.peak_count) return a.peak_count > b.peak_count;
        const auto span_a = a.last - a.first, span_b = b.last - b.first;
        if (span_a != span_b) return span_a < span_b;
        return a.spread + 1.f < b.spread;
    }
    // Best single moment in the room: most kills in ONE localized spatial shot
    // (kShotW x kShotH) within a 1.0 s window, breaking ties by the sharpest core
    // burst (kPeakSpan), shortest duration and tightest cluster. Isolating a single
    // spatial cluster prevents simultaneous companion kills across the arena from
    // merging into a full-screen box or splitting the camera across multiple shots.
    void update_best() {
        const std::uint64_t newest = kills_.back().frame;
        const auto lo = newest > kGroupSpan ? newest - kGroupSpan : 0;
        const auto first = std::lower_bound(kills_.begin(), kills_.end(), lo,
            [](const Kill& k, std::uint64_t frame) { return k.frame < frame; });
        const int win_count = int(kills_.end() - first);
        if (win_count < kReplayMinKills || win_count < best_.count) return;
        Group best_cand;
        std::vector<Kill> scratch;
        scratch.reserve(std::size_t(win_count));
        for (auto a = first; a != kills_.end(); ++a) {
            if (a != first && a->x == std::prev(a)->x && a->y == std::prev(a)->y) continue;
            scratch.clear();
            float x0 = a->x, x1 = a->x, y0 = a->y, y1 = a->y;
            for (auto k = first; k != kills_.end(); ++k) {
                if (std::fabs(k->x - a->x) <= kShotW * .5f && std::fabs(k->y - a->y) <= kShotH * .5f) {
                    if (scratch.empty()) { x0 = x1 = k->x; y0 = y1 = k->y; }
                    else { x0 = std::min(x0, k->x); x1 = std::max(x1, k->x); y0 = std::min(y0, k->y); y1 = std::max(y1, k->y); }
                    scratch.push_back(*k);
                }
            }
            const int count = int(scratch.size());
            if (count < kReplayMinKills || count < best_.count || count < best_cand.count) continue;
            Group t;
            t.count = count;
            t.first = scratch.front().frame; t.last = scratch.back().frame;
            t.x0 = x0; t.y0 = y0; t.x1 = x1; t.y1 = y1;
            t.spread = (x1 - x0) + (y1 - y0);
            // Densest core spike (<= kPeakSpan) inside this spatial shot.
            std::size_t best_p0 = 0, best_p1 = scratch.size(), j = 0;
            int best_pc = 0;
            std::uint64_t best_pspan = ~std::uint64_t(0);
            for (std::size_t i = 0; i < scratch.size(); ++i) {
                while (j < scratch.size() && scratch[j].frame - scratch[i].frame <= std::uint64_t(kPeakSpan)) ++j;
                const int pc = int(j - i);
                const auto pspan = scratch[j - 1].frame - scratch[i].frame;
                if (pc > best_pc || (pc == best_pc && pspan < best_pspan)) {
                    best_pc = pc; best_pspan = pspan; best_p0 = i; best_p1 = j;
                }
            }
            t.peak_count = best_pc;
            float sx = 0, sy = 0;
            for (std::size_t k = best_p0; k < best_p1; ++k) { sx += scratch[k].x; sy += scratch[k].y; }
            t.peak_x = sx / float(std::max(1, best_pc));
            t.peak_y = sy / float(std::max(1, best_pc));
            // If 1-2 stray kills sit >24 frames ahead of the core spike, start slow-mo
            // at the core spike instead of dragging through dead air.
            t.slow_first = (scratch[best_p0].frame > t.first + 24 && best_p0 <= 2) ? scratch[best_p0].frame : t.first;
            if (better_group(t, best_cand)) {
                t.members = scratch;
                best_cand = std::move(t);
            }
        }
        if (best_cand.count < kReplayMinKills || !better_group(best_cand, best_)) return;
        best_ = std::move(best_cand);
        pin_pending_ = true;
        pin_from_ = lead_in(best_.first);
        pin_to_ = best_.last + kPost;
    }
    std::vector<Kill> kills_;
    Group best_;
    bool pin_pending_ = false, clip_ = false, clip_clear_ = false;
    bool money_ = false;
    double freeze_ = 0, stamp_ms_ = 0;     // host-time punch and stamp hold
    bool slow_ = false;
    float flash_ = 0, chroma_ = 0, burst_ = 0, pulse_ = 0;
    std::uint64_t pin_from_ = 0, pin_to_ = 0, clip_from_ = 0, clip_to_ = 0;
    std::uint32_t room_ = 0xffffffffu;
    std::uint64_t oldest_ = 0, newest_ = 0, from_ = 0, to_ = 0, first_ = 0, last_ = 0, slow_first_ = 0;
    float cam_x_ = 0, cam_y_ = 0, zoom_ = 1;
    float shot_x_ = 0, shot_y_ = 0, shot_zoom_ = 1;
    float box_x0_ = 0, box_y0_ = 0, box_x1_ = 0, box_y1_ = 0;
    int fw_ = 0, fh_ = 0, group_ = 0;
    double cursor_ = 0, rate_ = 1, ms_ = 0, t_ = 0;
    bool done_ = false;
    State state_ = State::Idle;
};

// Monitor placement: the corner farthest from the exit door and both players,
// clear of the HUD score panels.
inline void replay_corner(const Frame& f, int bw, int bh, int& x, int& y, const Rect& keep_clear = {}) {
    int hud = 0;
    for (const auto& b : f.panel) if (b.valid) hud = std::max(hud, b.y + b.h + 20);
    if (!hud) hud = 100;
    const std::array<std::array<int, 2>, 4> corners{{{8, hud}, {f.width - bw - 8, hud},
                                                     {8, f.height - bh - 8}, {f.width - bw - 8, f.height - bh - 8}}};
    float best = -1;
    for (const auto& c : corners) {
        const float cx = float(c[0] + bw / 2), cy = float(c[1] + bh / 2);
        float d = f.exit_open ? std::hypot(cx - f.door_x, cy - f.door_y) : 1e9f;
        if (overlaps({c[0], c[1], bw, bh}, keep_clear)) d -= 1e6f;   // never cover a card on screen
        for (int p = 0; p < 2; ++p)
            if (f.player[std::size_t(p)]) d = std::min(d, std::hypot(cx - float(f.px[std::size_t(p)]), cy - float(f.py[std::size_t(p)])));
        if (d > best) { best = d; x = c[0]; y = c[1]; }
    }
}

// End-of-circuit bonus results skip prompt (shown in both Widescreen 16:9 and Classic 4:3).
// Renders a studio-marquee button badge (`[A] SKIP` / `[X] SKIP` / `[ENTER] SKIP`) using the
// active input device from button_prompts.hpp. In Widescreen (547x256) it sits cleanly inside
// the right studio pillar with zero overlap on the prize monitors or scores; in Classic
// (410x256) it sits centred at the bottom seam between the two podiums, clear of both scores.
inline void render_bonus_skip_prompt(Canvas& c, int width, int height, unsigned age,
                                     prompts::Device dev, bool reduce_flashing) {
    if (!c.px || width <= 0 || height <= 0 || age < 4u) return;
    prompts::Token tok;
    std::size_t end = 0;
    if (!prompts::parse("{A}", 0, tok, end)) return;
    const prompts::Icon ic = prompts::icon(tok, dev, 11);
    constexpr std::string_view kLabel = "SKIP";
    const int label_w = text_width(kLabel, 1);   // 32 px
    const int gap = dev == prompts::Device::Keyboard ? 3 : 4;
    const int pad_x = dev == prompts::Device::Keyboard ? 6 : 7;
    const int bw = pad_x * 2 + ic.w + gap + label_w;
    const int bh = 23;

    int bx = 0;
    if (width >= 500) {
        constexpr int kPillarX = 470;
        bx = kPillarX + ((width - kPillarX) - bw) / 2;
    } else {
        bx = (width - bw) / 2;
    }
    bx = std::clamp(bx, 2, std::max(2, width - bw - 2));
    const int target_y = width >= 500 ? (height - bh - 8) : (height - bh - 5);
    const unsigned slide_age = age - 4u;
    const int slide = slide_age < 10u ? int((10u - slide_age) * (10u - slide_age)) / 3 : 0;
    const int by = target_y + slide;
    if (by >= height) return;

    constexpr std::uint32_t kFrameHi = 0x5c1a74u;
    constexpr std::uint32_t kFrameLo = 0x260936u;
    constexpr std::uint32_t kInner = 0x1a0726u;
    constexpr std::uint32_t kInnerSheen = 0x290e3bu;
    constexpr std::uint32_t kGoldSoft = 0xffe98au;
    constexpr std::uint32_t kAmber = 0xc8641eu;
    constexpr std::uint32_t kLabelInk = 0xfaf8f2u;

    const bool pulse = !reduce_flashing && (((age / 16u) & 1u) != 0);
    const std::uint32_t gold = pulse ? kGoldSoft : kGold;

    c.fill(bx - 1, by - 1, bw + 2, bh + 2, kInk);
    c.fill(bx, by + bh + 1, bw + 1, 1, kInk);
    c.fill(bx, by, bw, bh, kFrameLo);
    c.fill(bx, by, bw, 1, kFrameHi);
    c.fill(bx, by, 1, bh, kFrameHi);
    c.fill(bx + 1, by + 1, bw - 2, 1, gold);
    c.fill(bx + 1, by + bh - 2, bw - 2, 1, kGold);
    c.fill(bx + 1, by + 1, 1, bh - 2, gold);
    c.fill(bx + bw - 2, by + 1, 1, bh - 2, kGold);
    c.fill(bx + 2, by + 2, bw - 4, bh - 4, kInner);
    c.fill(bx + 2, by + 2, bw - 4, 1, kInnerSheen);

    const int phase = reduce_flashing ? 0 : int((age / 10u) & 3u);
    auto lamp = [&](int lx, int ly, int idx) {
        const bool lit = reduce_flashing || ((idx + phase) & 1) == 0;
        c.fill(lx, ly, 2, 2, lit ? kWhite : kAmber);
    };
    lamp(bx, by, 0);
    lamp(bx + bw - 2, by, 1);
    lamp(bx + bw - 2, by + bh - 2, 2);
    lamp(bx, by + bh - 2, 3);

    const int ix = bx + pad_x;
    const int iy = by + (bh - ic.h) / 2;
    for (int y = 0; y < ic.h; ++y)
        for (int x = 0; x < ic.w; ++x)
            if (ic.at(x, y) != prompts::kNone) c.put(ix + x + 1, iy + y + 1, kInk);
    for (int y = 0; y < ic.h; ++y)
        for (int x = 0; x < ic.w; ++x) {
            const std::uint32_t col = ic.at(x, y);
            if (col != prompts::kNone) c.put(ix + x, iy + y, col);
        }

    const int tx = ix + ic.w + gap;
    const int ty = by + (bh - 7) / 2;   // 8x8 font ink sits in rows 0..6 (row 7 is descender padding)
    text8(c, kLabel, tx, ty, 1, kLabelInk, kInk, 1);
}

} // namespace stv::host::show
