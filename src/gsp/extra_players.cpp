// Widescreen-only players 3 and 4: controls, credits, lives, score and HUD text.
// See include/stv/gsp/extra_players.hpp and docs/FOUR_PLAYER.md.
#include "stv/gsp/extra_players.hpp"

#include "stv/gsp/machine.hpp"
#include "stv/gsp/ops.hpp"
#include "stv/gsp/scene.hpp"
#include "stv/host/operator_settings.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace stv::gsp {
namespace {

constexpr u32 kGameState = 0x010865a0u;   // 0x10 INGAME, 0x18 ININTRO, 0x30 ATTRACT, 0x50 GAMEOVER
constexpr u32 kStatus = 0x010ee600u;      // bit 0 P1 in game, bit 1 P2 in game
constexpr u32 kHalt = 0x010eb7f0u;        // BUYINLP / prize intro freeze
constexpr u32 kCircuit = 0x010eb610u, kWorldTL = 0x01000280u, kPlyrObjs = 0x010dd780u;

// Floor items (ICONS.ASM, SHOTS.ASM TCSH/TITM/TPZ, COLL2.ASM ICONTBL).
constexpr u32 kActiveList = 0x01000000u, kObjList = 0x01000040u;
constexpr u32 kIcnFlg = 0x010eeab0u, kPzFlg = 0x010eea40u, kFreeTot = 0x010eea30u;   // taken flags, extra men this circuit
constexpr u32 kKoffc = 0xffe2d580u, kKoffc2 = 0xffe2d720u;   // retire a taken item (KOFFC2: and its floor process)
constexpr u16 kFlyPid = 0x107u;
constexpr u32 kSndCash = 0xffe62df0u, kSndIcon = 0xffe62970u, kSndFree = 0xffe629b0u;   // ONESND tables
constexpr u32 kSoundLatch = 0x01e00000u;
constexpr u32 OXPOS = 0x70u, OYPOS = 0x90u, OFLAGS = 0xb0u, OSIZEX = 0xf0u, OSIZEY = 0x100u, OID = 0x150u, OPLINK = 0x160u;
constexpr u32 kProcPool = 0x01086790u, kProcStride = 0x5a0u;   // MPROC processes
constexpr u32 kChainWindow = 90;   // enhanced.cpp kChainWindow

// AUDIT.EQU adjustments and the LINK.EQU coin block (host words, one CMOS byte each).
constexpr std::size_t kAdjCreditsToStart = 11, kAdjCreditsToContinue = 12, kAdjLives = 15, kAdjFreePlay = 18;
constexpr std::size_t kCmosCredits = 0x1000 + 45 * 6;     // CREDITS
constexpr std::size_t kCmosCoinChecksum = kCmosCredits + 7;   // COIN_CKSUM over CREDITS..+6

inline u16 rw16(const Machine& m, u32 a) {
    if (a - 0x01000000u < 0x00100000u) return m.ram[(a - 0x01000000u) >> 4];
    if (a >= 0xff800000u) {
        const u32 idx = (a - 0xff800000u) >> 4;
        return idx < m.prog.size() ? m.prog[idx] : 0u;
    }
    return 0u;
}
inline u32 rl32(const Machine& m, u32 a) { return u32(rw16(m, a)) | (u32(rw16(m, a + 16u)) << 16); }

u32 adjustment(const Machine& m, std::size_t number, u32 fallback) {
    std::uint32_t v = 0;
    return stv::host::adjustment_value(m.cmos, number, v) ? u32(v) : fallback;
}

// AUDIT.ASM FORM_COIN_CKSUM: complemented byte sum of the coin block.
u8 coin_checksum(const Machine& m) {
    u32 sum = 0;
    for (std::size_t i = kCmosCredits; i < kCmosCoinChecksum; ++i) sum += m.cmos[i] & 0xffu;
    return u8(~sum);
}
bool coin_block_ok(const Machine& m) {
    return m.cmos.size() > kCmosCoinChecksum && u8(m.cmos[kCmosCoinChecksum]) == coin_checksum(m);
}
bool free_play(const Machine& m) { return adjustment(m, kAdjFreePlay, 0) != 0; }
int credits(const Machine& m) { return coin_block_ok(m) ? int(m.cmos[kCmosCredits] & 0xffu) : 0; }

// CR_STRTP / CR_CONTP, then P_START / P_CONT (REMOVE_CREDITS, FORM_COIN_CKSUM_AND_STORE).
bool pay(Machine& m, bool continuing) {
    if (free_play(m)) return true;
    const u32 price = std::max<u32>(1u, adjustment(m, continuing ? kAdjCreditsToContinue : kAdjCreditsToStart, 1));
    const int have = credits(m);
    if (have < int(price)) return false;
    m.cmos[kCmosCredits] = u16((m.cmos[kCmosCredits] & 0xff00u) | u16(have - int(price)));
    m.cmos[kCmosCoinChecksum] = u16((m.cmos[kCmosCoinChecksum] & 0xff00u) | coin_checksum(m));
    return true;
}

// The live game in which players 3 and 4 may stand: Widescreen arena play with P1 or P2 in it.
bool live_game(const Machine& m) {
    if (!m.enhanced || !enhanced_scene(m)) return false;
    const u16 gs = rw16(m, kGameState);
    return (gs == 0x10u || gs == 0x18u) && (rw16(m, kStatus) & 3u) != 0u;
}

// P1's and P2's ten-second continue countdown (ROBO.ASM CNTD, SCORE.ASM DIGIT1/DIGIT2). The room
// runs on meanwhile; when it ends with neither of them playing, the game is over for everyone.
constexpr u32 kPData[2] = {0x01086220u, 0x010863e0u}, kCntd = 0x1a0u, kCntDigit = 0x010de388u;
u32 byte_at(const Machine& m, u32 a) { return (u32(rw16(m, a & ~15u)) >> (a & 8u)) & 0xffu; }
// The seat START can save when nobody but players 3/4 is left standing, or -1.
int rescue_seat(const Machine& m) {
    if (rw16(m, kGameState) != 0x10u) return -1;
    int seat = -1;
    for (int p = 1; p >= 0; --p) {
        // L8 clears the STATUS bit half a second into the countdown.
        if (byte_at(m, kPData[p] + kCntd) == 1u) seat = p;
        else if (rw16(m, kStatus) & (1u << p)) return -1;   // still playing
    }
    return seat;
}

void leave(Machine& m, int k) {
    auto& x = m.xplayers.p[k];
    const int slot = extra_player_slot(k);
    m.companions.config[slot] = {};
    m.companions.actors[slot] = {};
    x.joined = 0;
    x.room_lives = 0;
    x.rapid = x.shield = x.shoes = 0;
    x.life_flash = 0;
    x.bonus_show = x.msg_show = 0;
    x.chain = 0;
}

void message(ExtraPlayer& x, ExtraMessage msg, u32 value = 0) {
    x.msg = u8(msg);
    x.msg_value = value;
    x.msg_show = 100;
}

// The sound code of a retail ONESND table ({priority, time, code}), straight to the latch.
void play(Machine& m, u32 table) {
    if (!m.on_sound_write) return;
    const u16 code = u16(rw16(m, table + 32u) & 0xffu);
    m.on_sound_write(kSoundLatch, u16(0xfd00u | code));   // strobe low: the board latches on this edge
    m.on_sound_write(kSoundLatch, u16(0xff00u | code));
}

void join(Machine& m, int k, int character, int style) {
    auto& x = m.xplayers.p[k];
    const int slot = extra_player_slot(k);
    auto& cfg = m.companions.config[slot];
    cfg.enabled = 1;
    cfg.char_id = u8(std::clamp(character, 0, kCompanionCharacterCount - 1));
    cfg.outfit = u8(cfg.char_id == 0 ? (style & 15) : 0);
    cfg.style = kCompanionHumanStyle;
    auto& a = m.companions.actors[slot];
    a = {};   // Inactive: the companion runtime brings them in through a door
    x.char_id = cfg.char_id;
    x.outfit = cfg.outfit;
    x.joined = 1;
    x.lives = u8(std::clamp<u32>(adjustment(m, kAdjLives, 3), 1u, 9u));
    if (x.played) {
        // A continue keeps the score, less the Widescreen continue price (enhanced.cpp).
        if (x.continues < 0xffu) ++x.continues;
        const u32 bcd = u32_to_bcd(std::min<u32>(x.score, 99999999u));
        const u32 cut = bcd_to_u32(enhanced_continue_penalty_amount(bcd, x.continues, m.difficulty));
        x.score = x.score > cut ? x.score - cut : 0u;
    } else {
        x.score = 0;
        x.kills = 0;
        x.continues = 0;
    }
    const u32 step = 1500000u * std::max<u32>(1u, difficulty_tuning(m.difficulty).life_steps);
    // The continue price never re-opens an extra life already paid.
    x.next_life = std::max(x.played ? x.next_life : 0u, (x.score / step + 1u) * step);
    x.played = 1;
    x.notice = 0;
    m.xplayers.any_joined = 1;
}

constexpr u8 kLifeFlash = 110;     // ~2 s of the HUD lives line flashing after a score extra life
constexpr u16 kBonusShow = 165;    // ~3 s of the room bonus on the HUD

void add_points(Machine& m, int k, u32 points) {
    auto& x = m.xplayers.p[k];
    x.score = std::min<u32>(x.score + points, 99999999u);
    const u32 step = 1500000u * std::max<u32>(1u, difficulty_tuning(m.difficulty).life_steps);
    while (x.score >= x.next_life && x.next_life < 99999999u) {
        if (x.joined && x.lives < 9) { ++x.lives; x.life_flash = kLifeFlash; }
        x.next_life += step;
    }
}

// The kill chain of P1/P2 (enhanced.cpp settle_chain): paid when the chain runs out.
void settle_chain(Machine& m, int k) {
    auto& x = m.xplayers.p[k];
    const u32 bonus = enhanced_skill_bonus(m, bcd_to_u32(enhanced_chain_bonus(x.chain)));
    x.chain = 0;
    if (!bonus) return;
    add_points(m, k, bonus);
    if (!x.msg_show) message(x, ExtraMessage::Chain, bonus);
}

// What a floor item gives player 3/4. Their signature weapon stays, so every weapon pickup
// (blades, helper, spread, pods, grenades, rockets) is rapid fire for it.
u16 shoe_frames(const Machine& m) { return rw16(m, kCircuit) == 2u ? u16(500) : kXpShoeFrames; }
void take_item(Machine& m, int k, unsigned sub) {
    auto& x = m.xplayers.p[k];
    const u32 co = extra_players_team_factor(m, false);
    switch (sub) {
    case 4:   // extra man: FREETOT counts it against the circuit's cap, as EXTRA does
        if (x.lives < 9) ++x.lives;
        wb(m, kFreeTot, rb(m, kFreeTot) + 1u);
        x.life_flash = kLifeFlash;
        message(x, ExtraMessage::ExtraLife);
        play(m, kSndFree);
        break;
    case 6: x.shield = kXpShieldFrames; message(x, ExtraMessage::ForceField); play(m, kSndIcon); break;
    case 8: add_points(m, k, 15000u * co); message(x, ExtraMessage::Key, 15000u * co); play(m, kSndFree); break;   // KEYPT
    case 9:
        x.shoes = shoe_frames(m);
        message(x, ExtraMessage::SpeedShoes);
        play(m, kSndIcon);
        break;
    case 10: {   // SBOMB runs on a retail player's object; its victims are paid to the bomber
        const int owner = rl32(m, kPlyrObjs) ? 0 : 1;
        auto& s = m.variants;
        if (s.spawn_count < s.spawn.size())
            s.spawn[s.spawn_count++] = {u8(VariantSpawnKind::SmartBomb), u8(owner + 1), 0, 0, 0, 1, 0, 0, 0, 0};
        m.xplayers.bomb_by = u8(k + 1);
        m.xplayers.bomb_frame = u32(m.frame_number);
        message(x, ExtraMessage::SmartBomb);
        break;
    }
    case 11: case 12: case 13: {   // prize: PZPT now, and at once the rack-up value P1/P2 get after the boss
        const u32 pay = 5010u * co + (sub == 11 ? 20000u : 25000u);
        add_points(m, k, pay); message(x, ExtraMessage::Prize, pay); play(m, kSndCash); break;
    }
    case 14: case 15: {            // cash (two P1CSH units of 900), floor item (PZPT2 and cash)
        const u32 pay = 1800u + (sub == 15 ? 1250u * co : 0u);
        add_points(m, k, pay); message(x, ExtraMessage::Cash, pay); play(m, kSndCash); break;
    }
    default: x.rapid = kXpRapidFrames; message(x, ExtraMessage::RapidFire); play(m, kSndIcon); break;
    }
}

// ---------------------------------------------------------------- HUD text (retail RD7FONT)
// TEXT.ASM RD7FONT: 93 glyph descriptors (ASCII 33..125) of {width, height, .., source bits}.
constexpr u32 kRd7Font = 0xffe64630u;
struct Glyph { int w = 0, h = 0; std::size_t at = 0; int stride = 0; bool ok = false; };
Glyph glyph(const Machine& m, char c) {
    Glyph g;
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    if (c < 33 || c > 125) return g;
    const u32 d = rl32(m, kRd7Font + 32u * u32(c - 33));
    if (d < 0xffe00000u || d > 0xffffff80u) return g;
    g.w = rw16(m, d);
    g.h = rw16(m, d + 16u);
    const u32 src = rl32(m, d + 64u);
    if (g.w <= 0 || g.h <= 0 || g.w > 16 || g.h > 16 || src < 0x02000000u) return g;
    g.at = std::size_t(src - 0x02000000u) >> 3;
    g.stride = (g.w + 3) & ~3;
    g.ok = g.at + std::size_t(g.stride) * std::size_t(g.h) <= m.gfx.size();
    return g;
}
int text_width(const Machine& m, const char* s) {
    int w = 0;
    for (; *s; ++s) w += *s == ' ' ? 4 : glyph(m, *s).w + 1;
    return w > 0 ? w - 1 : 0;
}
constexpr int kTextH = 7;   // cap height of the RD7FONT digits and capitals

void hud_px(Machine& m, int x, int y, u16 pen) {
    if (x < VIS_MINX || x >= VIS_MINX + 410 + int(m.frame_vis_extra) || y < VIS_MINY || y > VIS_MAXY) return;
    const std::size_t off = std::size_t(y) * m.vram_w + std::size_t(x);
    if (off >= m.frame.size()) return;
    m.frame[off] = pen;
    // HUD ink: the presenter treats it as the retail score panels (no light, shadow or motion).
    const u16 pv = u16(pen | (u16(Machine::overlay_ink) << 12));
    if (!m.presentation_frame.empty()) m.presentation_frame[off] = pv;
    if (!m.presentation_without_blobs.empty()) m.presentation_without_blobs[off] = pv;
    if (!m.presentation_tag.empty()) m.presentation_tag[off] = Machine::static_foreground_tag;
    if (!m.presentation_back.empty()) m.presentation_back[off] = pv;
    if (!m.presentation_depth.empty()) m.presentation_depth[off] = Machine::kDepthHud;
}

// Text with a one-pixel dark outline so it reads on any wall art. Returns the width drawn.
int draw_text(Machine& m, int x, int y, const char* s, u16 ink, u16 edge) {
    for (int pass = 0; pass < 2; ++pass) {
        int cx = x;
        for (const char* p = s; *p; ++p) {
            if (*p == ' ') { cx += 4; continue; }
            const Glyph g = glyph(m, *p);
            if (!g.ok) { cx += 5; continue; }
            const int top = y + kTextH - g.h;   // glyphs sit on the baseline
            for (int gy = 0; gy < g.h; ++gy)
                for (int gx = 0; gx < g.w; ++gx) {
                    if (!m.gfx[g.at + std::size_t(gy) * std::size_t(g.stride) + std::size_t(gx)]) continue;
                    if (pass == 0) {
                        for (int oy = -1; oy <= 1; ++oy)
                            for (int ox = -1; ox <= 1; ++ox) hud_px(m, cx + gx + ox, top + gy + oy, edge);
                    } else {
                        hud_px(m, cx + gx, top + gy, ink);
                    }
                }
            cx += g.w + 1;
        }
    }
    return text_width(m, s);
}

}  // namespace

// ---------------------------------------------------------------- public API
void extra_players_apply_input(Machine& m, u32 p3, u32 p4) {
    if (!m.enhanced) { if (!m.xplayers.empty()) m.xplayers = {}; return; }
    m.xplayers.p[0].input = p3;
    m.xplayers.p[1].input = p4;
}

bool extra_player_slot_human(const Machine& m, int slot) {
    const int k = slot - kExtraPlayerFirstSlot;
    return k >= 0 && k < kExtraPlayers && m.xplayers.p[k].joined &&
           m.companions.config[slot].style == kCompanionHumanStyle;
}

int extra_players_humans(const Machine& m, u16 status) {
    const int retail = int((status & 1u) != 0) + int((status & 2u) != 0);
    return std::clamp(retail + m.xplayers.joined_count(), 1, 4);
}

int extra_players_credits(const Machine& m) { return free_play(m) ? -1 : credits(m); }

void extra_players_tick(Machine& m) {
    auto& xs = m.xplayers;
    if (!m.enhanced) return;
    const u16 gs = rw16(m, kGameState);
    // A new game (intro after attract) starts every extra player clean; attract ends the game.
    if (gs == 0x30u || gs == 0x40u) {
        if (!xs.empty()) {
            for (int k = 0; k < kExtraPlayers; ++k) if (xs.p[k].joined) leave(m, k);
            const u32 in3 = xs.p[0].input, in4 = xs.p[1].input;
            xs = {};
            xs.p[0].input = xs.p[0].prev_input = in3;
            xs.p[1].input = xs.p[1].prev_input = in4;
        }
        return;
    }
    // START on the GAME OVER page begins a new game without passing attract: a clean one for P3/P4 too.
    if (gs == 0x50u) {
        xs.game = 2;
        xs.team_start = 0;
        for (int k = 0; k < kExtraPlayers; ++k) if (xs.p[k].joined) leave(m, k);
    } else if (xs.game == 2) {
        const u32 in3 = xs.p[0].input, in4 = xs.p[1].input;
        xs = {};
        xs.p[0].input = xs.p[0].prev_input = in3;
        xs.p[1].input = xs.p[1].prev_input = in4;
    }
    if (!xs.game && gs == 0x18u) xs.game = 1;
    // Only players 3/4 left standing: their START buys the counting-down player back in from the
    // shared credits, so nobody with lives left loses the run to an empty seat.
    if (const int seat = rescue_seat(m); seat >= 0 && !xs.team_start) {
        for (int k = 0; k < kExtraPlayers; ++k)
            if (xs.p[k].joined && (xs.p[k].input & kXpStart) && !(xs.p[k].prev_input & kXpStart)) {
                xs.team_start = 8;
                xs.team_seat = u8(seat);
            }
    }
    if (xs.team_start) {
        --xs.team_start;
        m.ports[1] &= u16(~(xs.team_seat ? 0x0020u : 0x0004u));
    }
    // Keep the companion slots consistent with the players (a reset, a load or a roster change).
    for (int k = 0; k < kExtraPlayers; ++k) {
        const int slot = extra_player_slot(k);
        auto& cfg = m.companions.config[slot];
        if (cfg.enabled && !xs.p[k].joined) { cfg = {}; m.companions.actors[slot] = {}; }
        if (xs.p[k].joined && cfg.style != kCompanionHumanStyle) xs.p[k].joined = 0;
    }
    const bool live = live_game(m) && rw16(m, kHalt) == 0u;
    for (int k = 0; k < kExtraPlayers; ++k) {
        auto& x = xs.p[k];
        const u32 now = x.input, before = x.prev_input;
        x.prev_input = now;
        if (x.notice) --x.notice;
        if (x.life_flash) --x.life_flash;
        if (x.bonus_show) --x.bonus_show;
        if (x.msg_show) --x.msg_show;
        if (x.chain && u32(m.frame_number) - x.last_kill > kChainWindow) settle_chain(m, k);
        if (live && m.companions.actors[extra_player_slot(k)].state == u8(CompanionPhase::Active)) {
            if (x.rapid) --x.rapid;
            if (x.shield) --x.shield;
            if (x.shoes) --x.shoes;
        }
        if (x.joined) continue;
        // A fresh touch of the pad shows how to join for 4 s; a stick held or resting off-centre does not keep it up.
        if (now & ~before & 0x3ffu) x.notice = std::max<u16>(x.notice, 240);
        const bool start = (now & kXpStart) && !(before & kXpStart);
        if (!start || !live) continue;
        if (!pay(m, x.played != 0)) continue;
        join(m, k, int((now >> 16) & 0xffu), int((now >> 24) & 0x0fu));
    }
}

bool extra_players_lose_life(Machine& m, int slot) {
    const int k = slot - kExtraPlayerFirstSlot;
    if (k < 0 || k >= kExtraPlayers || !m.xplayers.p[k].joined) return false;
    auto& x = m.xplayers.p[k];
    if (x.lives) --x.lives;
    x.rapid = x.shield = x.shoes = 0;   // a death costs the pickups, as in retail
    if (x.lives) return true;
    leave(m, k);
    x.notice = 330;   // GAME OVER, then the START prompt
    return false;
}

void extra_players_note_hit(Machine& m, int slot, u32 obj) {
    const int k = slot - kExtraPlayerFirstSlot;
    if (k < 0 || k >= kExtraPlayers || !extra_player_slot_human(m, slot)) return;
    if (obj < object_pool_base || obj >= object_pool_base + object_slots * object_stride) return;
    const u16 id = u16(1u + (obj - object_pool_base) / object_stride);
    auto& xs = m.xplayers;
    for (auto& mk : xs.marks)
        if (mk.obj == id) { mk.player = u8(k); mk.frame = u32(m.frame_number); return; }
    auto& mk = xs.marks[xs.next_mark];
    xs.next_mark = u8((xs.next_mark + 1) % ExtraPlayerState::kMarks);
    mk.obj = id;
    mk.player = u8(k);
    mk.frame = u32(m.frame_number);
}

u32 extra_players_team_factor(const Machine& m, bool retail_player) {
    if (!m.xplayers.joined_count()) return 1u;
    return retail_player && (rw16(m, kStatus) & 3u) == 3u ? 1u : 2u;
}

void extra_players_collect(Machine& m) {
    auto& xs = m.xplayers;
    if (!xs.joined_count() || !m.enhanced || rw16(m, kGameState) != 0x10u || rw16(m, kHalt) != 0u) return;
    for (int k = 0; k < kExtraPlayers; ++k) {
        const auto& a = m.companions.actors[extra_player_slot(k)];
        if (!xs.p[k].joined || a.state != u8(CompanionPhase::Active)) continue;
        // The standing body, head to boots (the retail contestants touch with theirs).
        const s32 x0 = (a.wx_q8 >> 8) - 9, x1 = x0 + 18, y1 = a.wy_q8 >> 8, y0 = y1 - 30;
        for (u32 o = rl32(m, kObjList), guard = 0; o && guard < object_slots; o = rl32(m, o), ++guard) {
            if (o < object_pool_base || (o - object_pool_base) % object_stride ||
                (o - object_pool_base) / object_stride >= object_slots) break;
            const u16 id = rw16(m, o + OID), flags = rw16(m, o + OFLAGS);
            if ((id & 0xff00u) != 0x0c00u || !(flags & 0x8000u) || (flags & 0x0100u)) continue;
            const unsigned sub = id & 0x3fu;
            if (sub > 15u) continue;
            const s32 ox = s16(rw16(m, o + OXPOS)), oy = s16(rw16(m, o + OYPOS));
            if (ox > x1 || ox + s32(rw16(m, o + OSIZEX)) < x0 || oy > y1 || oy + s32(rw16(m, o + OSIZEY)) < y0) continue;
            // Don't retire a bomb until it has a retail body and a place in the spawn queue.
            if (sub == 10u && ((!rl32(m, kPlyrObjs) && !rl32(m, kPlyrObjs + 32u)) ||
                               m.variants.spawn_count >= m.variants.spawn.size())) continue;
            // Retire it the retail way; with no process free, leave it on the floor.
            if (!m.variant_spawn(kActiveList, kFlyPid, sub == 15u ? kKoffc2 : kKoffc, o, 0, 0, 0)) continue;
            m.ww(o + OID, 0);
            m.ww(o + OFLAGS, u16(flags | 0x0100u));
            m.variants.icon[(o - object_pool_base) / object_stride] = 0;
            if (sub <= 10u) wb(m, kIcnFlg, 1u);
            else if (sub <= 13u) wb(m, kPzFlg, 1u);
            take_item(m, k, sub);
        }
    }
}

void extra_players_seek(Machine& m) {
    if (!m.xplayers.joined_count() || rw16(m, kGameState) != 0x10u) return;
    const CompanionActor* extras[kExtraPlayers]{};
    u32 n = 0;
    for (int k = 0; k < kExtraPlayers; ++k) {
        const auto& a = m.companions.actors[extra_player_slot(k)];
        if (extra_player_slot_human(m, extra_player_slot(k)) && a.state == u8(CompanionPhase::Active)) extras[n++] = &a;
    }
    const u32 proc = m.c.a[13] - kProcPool;
    if (!n || proc % kProcStride) return;
    const u32 retail = std::max<u32>(1u, u32(rl32(m, kPlyrObjs) != 0u) + u32(rl32(m, kPlyrObjs + 32u) != 0u));
    const u32 seat = (proc / kProcStride) % (retail + n);   // fixed for the enemy's life, as SKPLYR is
    if (seat < retail) return;
    // Where a retail torso of the same body would stand: 16 wide, its top 24 above the boots.
    const auto& a = *extras[seat - retail];
    m.c.a[0] = (u32((a.wy_q8 >> 8) - 24) << 16) | (u32((a.wx_q8 >> 8) - 8) & 0xffffu);
}

void extra_players_bomb_victim(Machine& m, u32 obj) {
    auto& xs = m.xplayers;
    if (!xs.bomb_by) return;
    if (u32(m.frame_number) - xs.bomb_frame > 120u) { xs.bomb_by = 0; return; }
    extra_players_note_hit(m, extra_player_slot(xs.bomb_by - 1), obj);
}

void extra_players_room_start(Machine& m) {
    for (auto& x : m.xplayers.p) x.room_lives = x.joined ? u8(std::min<u32>(x.lives, 254u) + 1u) : 0u;
}

void extra_players_room_clear(Machine& m, u32 nodeath_points, u32 fast_points) {
    for (int k = 0; k < kExtraPlayers; ++k) {
        auto& x = m.xplayers.p[k];
        if (x.chain) settle_chain(m, k);
        const unsigned start = x.room_lives;
        x.room_lives = 0;
        if (!x.joined || !start) continue;   // the same rule as P1/P2: in the room from its start
        const u32 bonus = (u32(x.lives) + 1u >= start ? nodeath_points : 0u) + fast_points;
        if (!bonus) continue;
        add_points(m, k, bonus);
        x.bonus = bonus;
        x.bonus_show = kBonusShow;
    }
}

bool extra_players_take_award(Machine& m, u32 a8, u32 paid_bcd) {
    auto& xs = m.xplayers;
    if (!xs.joined_count() || a8 < object_pool_base || a8 >= object_pool_base + object_slots * object_stride) return false;
    const u16 id = u16(1u + (a8 - object_pool_base) / object_stride);
    for (auto& mk : xs.marks) {
        // The award follows the hit within a few frames (KILL_* transfers the enemy's process).
        if (mk.obj != id || u32(m.frame_number) - mk.frame > 8u) continue;
        const int k = mk.player;
        mk = {};
        if (!xs.p[k].joined) return false;
        add_points(m, k, bcd_to_u32(paid_bcd));
        auto& x = xs.p[k];
        ++x.kills;
        if (x.chain && u32(m.frame_number) - x.last_kill > kChainWindow) settle_chain(m, k);
        if (x.chain < 0xffffu) ++x.chain;
        x.last_kill = u32(m.frame_number);
        return true;
    }
    return false;
}

namespace {
// The two HUD lines of player 3/4 (index k) this frame; false when nothing is shown.
bool hud_lines(const Machine& m, int k, char (&line1)[24], char (&line2)[24]) {
    const auto& x = m.xplayers.p[k];
    if (rw16(m, kGameState) == 0x50u) {   // the final score stays up with the GAME OVER page
        if (!x.played) return false;
        std::snprintf(line1, sizeof line1, "P%d GAME OVER", 3 + k);
        std::snprintf(line2, sizeof line2, "%08u", unsigned(x.score));
        return true;
    }
    if (!x.joined && !x.notice && !x.played) return false;
    const char tag[3] = {'P', char('3' + k), 0};
    line2[0] = 0;
    if (x.joined) {
        if (x.bonus_show && x.bonus) std::snprintf(line1, sizeof line1, "%s BONUS %u", tag, unsigned(x.bonus));
        else if (x.life_flash) std::snprintf(line1, sizeof line1, "%s EXTRA LIFE", tag);
        else std::snprintf(line1, sizeof line1, "%s LIVES %u", tag, unsigned(x.lives ? x.lives - 1u : 0u));   // in reserve, as P1/P2's boxes count
        std::snprintf(line2, sizeof line2, "%08u", unsigned(x.score));
    } else if (x.notice > 240) {
        std::snprintf(line1, sizeof line1, "%s GAME OVER", tag);
        std::snprintf(line2, sizeof line2, "%08u", unsigned(x.score));
    } else if (x.notice) {
        // Blinks: the prompt shows every other 32 frames (its width is reserved throughout).
        const int c = extra_players_credits(m);
        const bool can = c < 0 || c >= int(std::max<u32>(1u, adjustment(m, x.played ? kAdjCreditsToContinue : kAdjCreditsToStart, 1)));
        std::snprintf(line1, sizeof line1, "%s %s", tag, can ? "PRESS START" : "INSERT COIN");
        if (x.played) std::snprintf(line2, sizeof line2, "%08u", unsigned(x.score));
    } else {
        std::snprintf(line1, sizeof line1, "%s", tag);
        std::snprintf(line2, sizeof line2, "%08u", unsigned(x.score));
    }
    return true;
}
// Third line: the pickup or chain just scored, else the power-up running out. frac: 0..256 of
// its time left, or -1 for text without a bar.
bool hud_effect(const Machine& m, int k, char (&line)[24], int& frac) {
    static constexpr const char* kName[] = {"", "RAPID FIRE", "FORCE FIELD", "SPEED SHOES", "SMART BOMB",
                                            "EXTRA LIFE", "CASH", "PRIZE", "KEY", "CHAIN"};
    static_assert(std::size(kName) == std::size_t(ExtraMessage::Count));
    const auto& x = m.xplayers.p[k];
    frac = -1;
    if (!x.joined || rw16(m, kGameState) == 0x50u) return false;
    if (const int seat = rescue_seat(m); seat >= 0) {   // the team's last chance, with the seconds left
        const int c = extra_players_credits(m);
        const bool can = c < 0 || c >= int(std::max<u32>(1u, adjustment(m, kAdjCreditsToContinue, 1)));
        const unsigned digit = byte_at(m, kCntDigit + 8u * u32(seat)) & 15u, left = digit ? digit - 1u : 9u;   // as drawn in the lives box (NUMBS); 0: not started
        std::snprintf(line, sizeof line, can ? "START SAVES P%d: %u" : "COIN SAVES P%d: %u", seat + 1, left > 9u ? 9u : left);
        return true;
    }
    const bool power = x.msg >= u8(ExtraMessage::RapidFire) && x.msg <= u8(ExtraMessage::SpeedShoes);
    if (x.msg_show && x.msg && !power && !(x.life_flash && x.msg == u8(ExtraMessage::ExtraLife))) {   // line 1 has that one
        if (x.msg_value) std::snprintf(line, sizeof line, "%s +%u", kName[x.msg], unsigned(x.msg_value));
        else std::snprintf(line, sizeof line, "%s", kName[x.msg]);
        return true;
    }
    // Several at once: the one that ends first.
    const struct { u16 left; int full; ExtraMessage what; } e[] = {
        {x.shield, kXpShieldFrames, ExtraMessage::ForceField},
        {x.rapid, kXpRapidFrames, ExtraMessage::RapidFire},
        {x.shoes, shoe_frames(m), ExtraMessage::SpeedShoes}};
    int best = -1;
    for (int i = 0; i < 3; ++i) if (e[i].left && (best < 0 || e[i].left < e[best].left)) best = i;
    if (best < 0) return false;
    std::snprintf(line, sizeof line, "%s", kName[std::size_t(e[best].what)]);
    frac = std::min(256, int(e[best].left) * 256 / e[best].full);
    return true;
}
bool hud_visible(const Machine& m) {
    if (!m.enhanced || !enhanced_scene(m) || m.frame_vis_extra == 0) return false;
    const u16 gs = rw16(m, kGameState);
    return gs == 0x10u || gs == 0x18u || gs == 0x50u;
}
constexpr int kHudInset = 64, kHudRow1 = 13, kHudRow2 = 23, kHudRow3 = 33;
}  // namespace

int extra_players_hud_extent(const Machine& m, int k) {
    if (k < 0 || k >= kExtraPlayers || !hud_visible(m) || m.gfx.empty()) return 0;
    char line1[24], line2[24];
    if (!hud_lines(m, k, line1, line2)) return 0;
    int w = std::max(text_width(m, line1), text_width(m, line2)), frac;
    char line3[24];
    if (hud_effect(m, k, line3, frac)) w = std::max(w, text_width(m, line3));
    return kHudInset + w;
}

void extra_players_render(Machine& m) {
    if (!hud_visible(m)) return;
    if (m.skip_presentation_pixels && m.skip_frame_pixels) return;
    bool any = false;
    for (const auto& x : m.xplayers.p) any |= x.joined || x.notice || x.played;
    if (!any || m.pens.size() < 4096 || m.gfx.empty()) return;
    // Ink from the companion FX bank (companions_install_fx_palette): slot colours P3 amber, P4 magenta.
    const u16 bank = u16(kCompanionFxBank << 6);
    if (m.pens[std::size_t(bank) + 1] != 0x080A10u) companions_install_fx_palette(m);
    const u16 edge = u16(bank | 1u), white = u16(bank | 3u);
    // Top wall beside each retail lives box: P3 right of P1's, P4 left of P2's (mirrored),
    // on the wall above the score panels. kHudInset is the box's outer edge.
    const int view_w = 410 + int(m.frame_vis_extra);
    for (int k = 0; k < kExtraPlayers; ++k) {
        const auto& x = m.xplayers.p[k];
        char line1[24], line2[24];
        if (!hud_lines(m, k, line1, line2)) continue;
        const int w = std::max(text_width(m, line1), text_width(m, line2));
        const int left = k == 0 ? VIS_MINX + kHudInset : VIS_MINX + view_w - kHudInset - w;
        const u16 ink = u16(bank | companion_fx_slot_pen(extra_player_slot(k)));
        const bool prompt = !x.joined && x.notice && x.notice <= 240;
        if (!prompt || ((m.frame_number >> 5) & 1u) == 0u) {
            // Tag in the player's colour, the rest white; the score line right under it.
            const char tag[3] = {'P', char('3' + k), 0};
            const int tw = draw_text(m, left, VIS_MINY + kHudRow1, tag, ink, edge);
            // An extra life flashes the line in the player's colour; a room bonus shows in it.
            const bool hot = x.joined && ((x.life_flash && !x.bonus_show && ((x.life_flash >> 3) & 1u)) || x.bonus_show);
            if (line1[2]) draw_text(m, left + tw + 4, VIS_MINY + kHudRow1, line1 + 3, hot ? ink : white, edge);
        }
        if (line2[0]) draw_text(m, left, VIS_MINY + kHudRow2, line2, ink, edge);
        char line3[24];
        int frac;
        if (!hud_effect(m, k, line3, frac)) continue;
        const int w3 = text_width(m, line3);
        const int left3 = k == 0 ? left : VIS_MINX + view_w - kHudInset - w3;
        draw_text(m, left3, VIS_MINY + kHudRow3, line3, white, edge);
        if (frac < 0) continue;
        // Time left: a bar under the name, emptying toward the player's lives box.
        const int fill = std::max(1, w3 * frac / 256);
        for (int by = 0; by < 4; ++by)
            for (int bx = -1; bx <= w3; ++bx) {
                const bool in = by > 0 && by < 3 && bx >= 0 && bx < w3 && (k == 0 ? bx < fill : bx >= w3 - fill);
                hud_px(m, left3 + bx, VIS_MINY + kHudRow3 + kTextH + 1 + by, in ? ink : edge);
            }
    }
}

bool extra_players_drop(Machine& m, int index) {
    if (index < 0 || index > 1 || !m.xplayers.p[index].joined) return false;
    leave(m, index);
    auto& x = m.xplayers.p[index];
    x.lives = 0;
    x.input = x.prev_input = 0;
    // A disconnected seat cannot finish a pending team buy-in after the
    // host has resumed solo. Keep the seat's score for an arcade continue.
    if (!m.xplayers.joined_count()) m.xplayers.team_start = 0;
    return true;
}

}  // namespace stv::gsp
