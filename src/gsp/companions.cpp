// Widescreen-only Local AI Companions runtime (src/gsp/companions.cpp).
// Smart, unscripted 16-direction Context-Steering AI + 360-degree analog aiming +
// 100 custom balanced signature weapons + seamless Room 1 TOP-door entrance +
// zero-new-art rendering from imported L8 ROM frames & existing character packs.
#include "stv/gsp/companions.hpp"
#include "stv/gsp/companion_weapons.hpp"
#include "stv/gsp/machine.hpp"
#include "stv/gsp/ops.hpp"
#include "stv/gsp/scene.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>

namespace stv::gsp {
namespace {

// Verified L8 RAM addresses (matching src/gsp/enhanced.cpp, src/gsp/variants.cpp, src/host/enhance.cpp)
constexpr u32 kObjLst         = 0x01000040u; // OBJLST: live foreground object list head
constexpr u32 kWorldTL        = 0x01000280u; // [Y:X] packed 16-bit camera origin
constexpr u32 kGameState      = 0x010865a0u; // 0x10 INGAME, 0x18 ININTRO, 0x30 ATTRACT, 0x50 GAMEOVER
constexpr u32 kPlyrObjs       = 0x010dd780u; // P1, P2 torso object pointers
constexpr u32 kEndOn          = 0x010dd7d0u; // ENDON: 1 during Mutoid/MasterMC/Cobra death lockout
constexpr u32 kGateKeepLeft   = 0x010dd810u; // KEEP_LFT_GATE object pointer
constexpr u32 kGateKeepRight  = 0x010dd830u; // KEEP_RGT_GATE object pointer
constexpr u32 kGateKeepTopL   = 0x010dd850u; // KEEP_TOPL_GATE object pointer
constexpr u32 kGateKeepTopR   = 0x010dd870u; // KEEP_TOPR_GATE object pointer
constexpr u32 kPlyrPrcs       = 0x010de2b0u; // P1, P2 torso process pointers
constexpr u32 kBossOn         = 0x010de430u; // non-zero in boss fights
constexpr u32 kBound          = 0x010eb490u; // BOUND: Circuit 2 pit layout (0=none, 1..3=STX index)
constexpr u32 kCant           = 0x010eb600u; // CANT: 1 during REDREG pre-scroll + SET_WAVE transition, 0 in live play
constexpr u32 kCant2          = 0x010eb608u; // CANT2: 1 during end-of-circuit bonus results rack-up
constexpr u32 kCircuitWord    = 0x010eb610u;
constexpr u32 kWaveWord       = 0x010eb630u;
constexpr u32 kHaltWord       = 0x010eb7f0u; // HALT: non-zero during Wave 2 TV-monitor intro / BUYINLP freeze
constexpr u32 kWaveYX         = 0x010ee080u; // [Y:X] destination room origin
constexpr u32 kStatus         = 0x010ee600u; // STATUS: bit 0 = P1 in game, bit 1 = P2 in game
constexpr u32 kFromDr         = 0x010ee988u; // FROMDR: 0=TV studio, 1=L, 2=R, 3=T, 4=B outgoing exit
constexpr u32 kGateViewTop    = 0x010ee9b0u; // LTVW: top door animation frame (0=shut..8/9=open)
constexpr u32 kGateLeft       = 0x010ee9b8u; // KP_LS: left gate open timer (0xFF = exit held open)
constexpr u32 kGateRight      = 0x010ee9c0u; // KP_RS: right gate open timer
constexpr u32 kGateTop        = 0x010ee9c8u; // KP_TS: top gate open timer
constexpr u32 kGateViewLeft   = 0x010ee9d0u; // LSIDEVW: left door animation frame (1=shut..5=open)
constexpr u32 kGateViewRight  = 0x010ee9d8u; // RSIDEVW: right door animation frame (0=shut..4=open)
constexpr u32 kGateWideFlg    = 0x010f2da8u; // TOID_ON: wider top gate opening flag
constexpr u32 kRbFlg          = 0x010f31e0u; // RBFLG: Scarface 0=face, 1=transforming, 2=skull, 3=dead
constexpr u32 kFaceOn         = 0x010f31f0u; // FACEON: non-zero during Scarface fight
constexpr u32 kCobFlg         = 0x010f49f0u; // COBFLG: non-zero when Twin Cobras are dying/dead
constexpr u32 kPitLimitsAddr  = 0xffe7c550u; // STX: 3 packed [left:right] pit floor intervals
constexpr u32 kSoundLatch     = 0x01e00000u;

// CompanionState::room_flags bit definitions
constexpr u8 kRoomSeasonMask     = 0x0fu;
constexpr u8 kRoomBossAlive      = 0x10u;
constexpr u8 kRoomBossCelebrated = 0x20u;
constexpr u8 kRoomBonusExited    = 0x40u;
constexpr u8 kRoomInTransit      = 0x80u;

// Object fields (DISP.EQU)
constexpr u32 OXVEL = 0x20u, OYVEL = 0x40u, OXVAL = 0x60u, OXPOS = 0x70u, OYVAL = 0x80u, OYPOS = 0x90u;
constexpr u32 OFLAGS = 0xb0u, OSIZEX = 0xf0u, OSIZEY = 0x100u, OIMG = 0x130u, OID = 0x150u;

// Verified Williams SOUNDS.ASM command bytes
constexpr u8 kSfxGate    = 0x9Au; // TING2: metallic gate / mechanical snap
constexpr u8 kSfxExp1    = 0xC2u; // EXP1: grenade / rocket / blast
constexpr u8 kSfxZap     = 0xCFu; // SHKSND: electric / proton / beam
constexpr u8 kSfxHurt    = 0x95u; // subtle hit/death cue

inline u16 rw16(const Machine& m, u32 a) {
    if (a - 0x01000000u < 0x00100000u) return m.ram[(a - 0x01000000u) >> 4];
    if (a >= 0xff800000u) {
        const u32 idx = (a - 0xff800000u) >> 4;
        return idx < m.prog.size() ? m.prog[idx] : 0u;
    }
    if (m.enhanced && a >= ENHANCED_DATA_BASE && a < ENHANCED_DATA_END) {
        const std::size_t idx = std::size_t((a - ENHANCED_DATA_BASE) >> 4);
        return idx < m.enhanced_data.size() ? m.enhanced_data[idx] : 0u;
    }
    return 0u;
}
inline bool valid_obj_addr(u32 o) {
    return o >= object_pool_base && o < object_pool_base + object_slots * object_stride &&
           ((o - object_pool_base) % object_stride) == 0u;
}
inline bool is_bonus_wave_num(u16 circuit, u16 wave) {
    return (circuit == 0u && wave >= 11u) ||
           (circuit == 1u && wave >= 19u) ||
           (circuit == 2u && wave >= 23u);
}
inline u32 rl32(const Machine& m, u32 a) { return u32(rw16(m, a)) | (u32(rw16(m, a + 16u)) << 16); }
inline u8 rb8(const Machine& m, u32 a) {
    const u16 w = rw16(m, a & ~15u);
    return u8((a & 8u) ? (w >> 8) : (w & 0xffu));
}
inline u16 read_fromdr(const Machine& m) {
    // FROMDR (0x010ee988) is byte-aligned at bit offset 8 (not word-aligned); read as unaligned 16-bit field.
    return u16(rb8(m, kFromDr)) | (u16(rb8(m, kFromDr + 8u)) << 8);
}
inline s32 obj_cx(const Machine& m, u32 o) { return s16(rw16(m, o + OXPOS)) + s32(rw16(m, o + OSIZEX)) / 2; }
inline s32 obj_cy(const Machine& m, u32 o) { return s16(rw16(m, o + OYPOS)) + s32(rw16(m, o + OSIZEY)) / 2; }
inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

inline u32 next_rng(CompanionState& st) {
    u32 x = st.rng_state ? st.rng_state : 0x434d5031u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    st.rng_state = x;
    return x;
}

inline s32 sin_q15(int deg) {
    deg %= 360;
    if (deg < 0) deg += 360;
    if (deg <= 90) return kSinQ15[deg];
    if (deg <= 180) return kSinQ15[180 - deg];
    if (deg <= 270) return -kSinQ15[deg - 180];
    return -kSinQ15[360 - deg];
}
inline s32 cos_q15(int deg) { return sin_q15(deg + 90); }

// Deterministic integer Q4-degree atan2: 0..5759 (0 = East, 1440 = South, 2880 = West, 4320 = North)
int iatan2_q4(s32 dy, s32 dx) {
    if (dx == 0 && dy == 0) return 0;
    const s32 ax = std::abs(dx), ay = std::abs(dy);
    int q4 = 0;
    if (ax >= ay) {
        const s64 t = (s64(ay) << 12) / std::max<s32>(1, ax);
        const s64 inv = (1 << 12) - t;
        q4 = int((720 * t + ((224 * t * inv) >> 12)) >> 12);
    } else {
        const s64 t = (s64(ax) << 12) / std::max<s32>(1, ay);
        const s64 inv = (1 << 12) - t;
        q4 = 1440 - int((720 * t + ((224 * t * inv) >> 12)) >> 12);
    }
    if (dx < 0 && dy >= 0) q4 = 2880 - q4;
    else if (dx < 0 && dy < 0) q4 = 2880 + q4;
    else if (dx >= 0 && dy < 0) q4 = 5760 - q4;
    return (q4 % 5760 + 5760) % 5760;
}

u32 isqrt32(u64 n) {
    if (!n) return 0;
    u64 r = 0, b = 1ull << ((std::bit_width(n) - 1) & ~1);
    while (b) {
        if (n >= r + b) { n -= r + b; r = (r >> 1) + b; }
        else r >>= 1;
        b >>= 2;
    }
    return u32(r);
}

// 24 evenly spaced context-steering directions (15 deg steps: 0=E, 6=S, 12=W, 18=N), Q15 unit vectors
constexpr int kSteerDirs = 24;
constexpr s32 kDir24Cos[kSteerDirs] = {
    32767,  31650,  28377,  23170,  16384,   8481,
        0,  -8481, -16384, -23170, -28377, -31650,
   -32767, -31650, -28377, -23170, -16384,  -8481,
        0,   8481,  16384,  23170,  28377,  31650
};
constexpr s32 kDir24Sin[kSteerDirs] = {
        0,   8481,  16384,  23170,  28377,  31650,
    32767,  31650,  28377,  23170,  16384,   8481,
        0,  -8481, -16384, -23170, -28377, -31650,
   -32767, -31650, -28377, -23170, -16384,  -8481
};

inline int angle_diff_q4(int target_q4, int cur_q4) {
    int d = (target_q4 - cur_q4) % 5760;
    if (d > 2880) d -= 5760;
    if (d < -2880) d += 5760;
    return d;
}

// Map Q4 angle (0=E, 1440=S, 2880=W, 4320=N) -> dir8 (0=S, 1=SW, 2=W, 3=NW, 4=N, 5=NE, 6=E, 7=SE)
u8 q4_to_dir8(int q4) {
    const int sec = (((q4 % 5760) + 5760 + 360) % 5760) / 720; // 0=E,1=SE,2=S,3=SW,4=W,5=NW,6=N,7=NE
    static constexpr u8 kMap[8] = {6, 7, 0, 1, 2, 3, 4, 5};
    return kMap[sec & 7];
}

// Octant conversion with subtle angular deadband so 8-way sprites never flicker on diagonal seams
// while underlying 360-degree analog aim/movement remains pure continuous Q4!
u8 q4_to_dir8_hyst(int q4, u8 prev_dir8, int deadband_q4) {
    static constexpr int kCenterQ4[8] = {1440, 2160, 2880, 3600, 4320, 5040, 0, 720};
    if (prev_dir8 < 8) {
        if (std::abs(angle_diff_q4(q4, kCenterQ4[prev_dir8])) <= 360 + deadband_q4)
            return prev_dir8;
    }
    return q4_to_dir8(q4);
}

// 8-way dir8 -> stored clock direction index (0=6/S, 1=8/SW, 2=9/W, 3=10/NW, 4=12/N) + mirror flag
struct DirArt { u8 idx; bool mirror; };
constexpr DirArt kDirArt[8] = {
    {0, false}, // 0: S  (6)
    {1, false}, // 1: SW (8)
    {2, false}, // 2: W  (9)
    {3, false}, // 3: NW (10)
    {4, false}, // 4: N  (12)
    {3, true},  // 5: NE (2)
    {2, true},  // 6: E  (3)
    {1, true}   // 7: SE (4)
};

// ------------------------------------------------------------------ Retail ROM sprite header tables (zero ROM pixels!)
// Stored direction order: 0=6(S), 1=8(SW), 2=9(W), 3=10(NW), 4=12(N)
constexpr u32 kRunLegsHdr[5][10] = {
    {0xfffab4e0u,0xfffab540u,0xfffab5a0u,0xfffab600u,0xfffab660u,0xfffab6c0u,0xfffab720u,0xfffab780u,0xfffab7e0u,0xfffab840u}, // 6 (S)
    {0xfffab8a0u,0xfffab900u,0xfffab960u,0xfffab9c0u,0xfffaba20u,0xfffaba80u,0xfffabae0u,0xfffabb40u,0xfffabba0u,0xfffabc00u}, // 8 (SW)
    {0xfffabc60u,0xfffabcc0u,0xfffabd20u,0xfffabd80u,0xfffabde0u,0xfffabe40u,0xfffabea0u,0xfffabf00u,0xfffabf60u,0xfffabfc0u}, // 9 (W)
    {0xfffac020u,0xfffac080u,0xfffac0e0u,0xfffac140u,0xfffac1a0u,0xfffac200u,0xfffac260u,0xfffac2c0u,0xfffac320u,0xfffac380u}, // 10 (NW)
    {0xfffac3e0u,0xfffac440u,0xfffac4a0u,0xfffac500u,0xfffac560u,0xfffac5c0u,0xfffac620u,0xfffac680u,0xfffac6e0u,0xfffac740u}, // 12 (N)
};
constexpr u32 kStanceLegsHdr[5] = {
    0xfffaa540u, 0xfffaa5a0u, 0xfffaa600u, 0xfffaa660u, 0xfffaa6c0u
};
// [weapon_block 0..5][dir 0..4][0=rest T1, 1=recoil T2]
constexpr u32 kTorsoHdr[6][5][2] = {
    // 0: MACHINE GUN (P1WG*)
    {{0xfffab2c0u,0xfffab2c0u},{0xfffa9ac0u,0xfffa9ac0u},{0xfffa9a60u,0xfffa9a60u},{0xfffa9b20u,0xfffa9b20u},{0xfffa9b80u,0xfffa9b80u}},
    // 1: STANDARD GUN (P1SH*)
    {{0xfffaa720u,0xfffab3c0u},{0xfffaa9c0u,0xfffaaa20u},{0xfffaa840u,0xfffaa8a0u},{0xfffaa780u,0xfffab420u},{0xfffaa7e0u,0xfffab480u}},
    // 2: SPREAD GUN (P1SG*)
    {{0xfffa9be0u,0xfffaab40u},{0xfffa9ca0u,0xfffa9dc0u},{0xfffa9c40u,0xfffaacc0u},{0xfffa9d00u,0xfffa9e20u},{0xfffa9d60u,0xfffa9e80u}},
    // 3: GRENADE LAUNCHER (P1GL*)
    {{0xfffaafc0u,0xfffab080u},{0xfffaa120u,0xfffaa120u},{0xfffab020u,0xfffab0e0u},{0xfffaa180u,0xfffaa180u},{0xfffaa1e0u,0xfffaa1e0u}},
    // 4: HEAVY GUN (P1GG*)
    {{0xfffaa240u,0xfffaa3c0u},{0xfffaa2a0u,0xfffaa420u},{0xfffab140u,0xfffab1a0u},{0xfffaa300u,0xfffaa480u},{0xfffaa360u,0xfffaa4e0u}},
    // 5: BUZZ SAW (P1B*)
    {{0xfffaae40u,0xfffaaf00u},{0xfffaa000u,0xfffaa000u},{0xfffaaea0u,0xfffaaf60u},{0xfffaa060u,0xfffaa060u},{0xfffaa0c0u,0xfffaa0c0u}},
};
// Full 24-frame retail player death sequence (PDTH1..PDTH24)
constexpr u32 kDeathHdr[24] = {
    0xfffad7a0u,0xfffad820u,0xfffad8a0u,0xfffad920u,0xfffad9a0u,0xfffada20u,0xfffadaa0u,0xfffadb20u,
    0xfffadba0u,0xfffadc20u,0xfffadca0u,0xfffadd20u,0xfffadda0u,0xfffade20u,0xfffadea0u,0xfffadf20u,
    0xfffadfa0u,0xfffae020u,0xfffae0a0u,0xfffae120u,0xfffae1a0u,0xfffae220u,0xfffae2a0u,0xfffae320u
};

// ------------------------------------------------------------------ Helpers
void play_cmp_sfx(Machine& m, u8 cmd, u32 min_gap = 10) {
    if (!m.on_sound_write) return;
    const u32 fn = u32(m.frame_number);
    if (fn >= m.companions.last_sfx_frame && fn - m.companions.last_sfx_frame < min_gap) return;
    m.companions.last_sfx_frame = fn;
    m.on_sound_write(kSoundLatch, u16(0xff00u | cmd));
}

bool queue_cmp_spawn(Machine& m, VariantSpawnKind kind, u16 var_tag, int owner,
                     s32 x, s32 y, u16 life, s32 vx, s32 vy, u8 flags, u8 pad) {
    auto& s = m.variants;
    if (s.spawn_count >= s.spawn.size()) return false;
    s.spawn[s.spawn_count++] = {u8(kind), u8((owner & 1) + 1), flags, pad, var_tag, life, x, y, vx, vy};
    return true;
}

// Retail gate helpers (door index: 0=Left, 1=Right, 2=Top).
int retail_gate_idx(CompanionDoor door) {
    switch (door) {
    case CompanionDoor::Left:  return 0;
    case CompanionDoor::Right: return 1;
    case CompanionDoor::Top:   return 2;
    default:                   return -1;
    }
}

bool retail_gate_exists_near(const Machine& m, CompanionDoor door, s32 near_x, s32 near_y) {
    const int idx = retail_gate_idx(door);
    if (idx < 0) return false;
    static constexpr u32 kKeep[3] = {kGateKeepLeft, kGateKeepRight, kGateKeepTopL};
    const u32 obj = rl32(m, kKeep[idx]);
    if (!valid_obj_addr(obj) || !(rw16(m, obj + OFLAGS) & 0x8000u)) return false;
    if (idx == 2) {
        const u32 obj_r = rl32(m, kGateKeepTopR);
        if (!valid_obj_addr(obj_r) || !(rw16(m, obj_r + OFLAGS) & 0x8000u)) return false;
    }
    const s32 gx = obj_cx(m, obj), gy = obj_cy(m, obj);
    return std::abs(gx - near_x) <= 140 && std::abs(gy - near_y) <= 140;
}

bool is_retail_gate_open(const Machine& m, CompanionDoor door, s32 near_x, s32 near_y) {
    const int idx = retail_gate_idx(door);
    if (idx < 0) return true; // Bottom doorway has no steel gate
    if (!retail_gate_exists_near(m, door, near_x, near_y)) return true; // No gate object in scene (e.g. unit rig)
    if (idx == 2) {
        const u8 kp = rb8(m, kGateTop);
        const u8 vw = rb8(m, kGateViewTop);
        return kp >= 2u && vw >= 7u;
    }
    if (idx == 0) {
        const u8 kp = rb8(m, kGateLeft);
        const u8 vw = rb8(m, kGateViewLeft);
        const u32 obj = rl32(m, kGateKeepLeft);
        return kp >= 2u && (vw >= 4u || rw16(m, obj + OSIZEX) <= 8u);
    }
    const u8 kp = rb8(m, kGateRight);
    const u8 vw = rb8(m, kGateViewRight);
    const u32 obj = rl32(m, kGateKeepRight);
    return kp >= 2u && (vw >= 3u || rw16(m, obj + OSIZEX) <= 8u);
}

void queue_retail_gate_open(Machine& m, CompanionDoor door, u8 hold_5ticks, s32 near_x, s32 near_y) {
    const int idx = retail_gate_idx(door);
    if (idx < 0) return;
    if (!retail_gate_exists_near(m, door, near_x, near_y)) return;
    // Deduplicate same-door requests within a single frame.
    auto& s = m.variants;
    for (u16 i = 0; i < s.spawn_count; ++i) {
        if (s.spawn[i].kind == u8(VariantSpawnKind::OpenGate) && s.spawn[i].pad == u8(idx)) {
            if (hold_5ticks > s.spawn[i].age) s.spawn[i].age = hold_5ticks;
            return;
        }
    }
    if (s.spawn_count >= s.spawn.size()) return;
    s.spawn[s.spawn_count++] = {u8(VariantSpawnKind::OpenGate), 1u, 0u, u8(idx), 0u, hold_5ticks, near_x, near_y, 0, 0};
}

void spawn_cmp_beam(CompanionState& st, u8 kind, u8 slot, u32 rgb,
                    s16 x0, s16 y0, s16 x1, s16 y1, u8 life, u8 width) {
    for (auto& b : st.beams) {
        if (!b.active) {
            b = {};
            b.active = 1; b.kind = kind; b.slot = slot; b.rgb = rgb;
            b.life = life; b.max_life = life; b.width = width;
            b.x0 = x0; b.y0 = y0; b.x1 = x1; b.y1 = y1;
            return;
        }
    }
}

void spawn_cmp_lob(CompanionState& st, u8 kind, u8 slot, u8 char_id, u8 owner, u32 rgb,
                   s32 sx, s32 sy, s32 tx, s32 ty, u8 max_ticks) {
    for (auto& l : st.lobs) {
        if (!l.active) {
            l = {};
            l.active = 1; l.kind = kind; l.slot = slot; l.char_id = char_id;
            l.owner = owner; l.rgb = rgb; l.tick = 0; l.max_ticks = max_ticks;
            l.sx_q8 = sx << 8; l.sy_q8 = sy << 8;
            l.tx_q8 = tx << 8; l.ty_q8 = ty << 8;
            l.wx_q8 = l.sx_q8; l.wy_q8 = l.sy_q8;
            return;
        }
    }
}

bool is_boss_type(unsigned type) { return type == 0x0au || type == 0x18u || type == 0x19u; }

// Authoritative Smash TV L8 enemy taxonomy (ROBO.EQU + COLL2.ASM):
// 0x03 TYPRBTA (Small Robot), 0x04 TYPORB (Jarvis Orb), 0x05 TYPORBL (Orb/Mutoid Laser - shot),
// 0x06 TYPHULK (Classic Hulk/Grunt), 0x08 TYPWLMN (Wall Man turret), 0x09 TYPGAL (Galaga/Chain),
// 0x0a TYPCOB (Cobra boss; sub 0x30 head, sub 0x40 flame shot), 0x0b TYPCHSR (Spinning Razor),
// 0x0e TYPTANK (Tank; can be CLSNEUT 0x0e00 or CLSENMY 0x8e00!), 0x10 TYPFAT (Mr. Shrapnel!),
// 0x11 TYPTORSO (Tank turret), 0x12 TYPSNK (Jack Snake), 0x15 TYPCBALL (Cannonball/Shrapnel),
// 0x16 TYPCBL2 (Exploding shootable cannonball), 0x17 TYPMINE (Unkillable mine),
// 0x18 TYPMUT (Mutoid Man), 0x19 TYPFACE (Scarface), 0x1a TYPPILE (Floor bullet blocker).
int enemy_priority_weight(unsigned type) {
    if (is_boss_type(type)) return 5;
    if (type == 0x10u || type == 0x0eu || type == 0x11u) return 4; // Mr. Shrapnel, Tank, Tank Torso
    if (type == 0x04u || type == 0x12u || type == 0x16u) return 3; // Jarvis Orb, Snake, Exploding Cannonball
    if (type == 0x08u || type == 0x09u) return 2;                  // Wall Man, Galaga/Chain
    if (type == 0x03u) return 1;                                   // Small Robot
    return 0;                                                      // Hulk/Grunt
}

int enemy_body_radius(unsigned type) {
    if (is_boss_type(type)) return 32;
    if (type == 0x0eu || type == 0x10u || type == 0x11u) return 19;
    if (type == 0x04u || type == 0x12u || type == 0x09u) return 13;
    if (type == 0x06u) return 11;
    return 10;
}

// ------------------------------------------------------------------ Per-Frame Shared Arena Perception
struct HumanInfo {
    bool alive{};
    bool firing{};
    s32 x{}, y{};
    s32 vx_q8{}, vy_q8{};     // exact Q8.8 px/frame velocity
    s32 aim_cos_q15{};        // live 360-deg firing unit vector (from Machine::aim_inputs)
    s32 aim_sin_q15{};
};

struct EnemyInfo {
    u16 obj_slot{};
    u8 type{};                // retail type 0x00..0x19, or 0x1e for Spinning Razor (CHASER)
    u8 weight{};
    u8 radius{};
    u8 is_boss{};
    u8 contact_lethal{};      // 1 if body contact kills (COLL2.ASM); 0 for WallMan / TankTorso / Cobra high neck
    u8 weakspot{};            // 1 for Cobra head (0x30) / Mutoid weak parts / Exploding Cball
    s32 x{}, y{};
    s32 vx_q8{}, vy_q8{};     // exact Q8.8 px/frame velocity (256x more accurate than >> 16!)
    s32 bx0{}, by0{}, bx1{}, by1{}; // fair contact box
    int cluster{};            // nearby enemies within 44px
    int intercept[2]{};       // shared urgency of a projected collision with each human
    s32 player_dist[2]{};
};

struct ShotInfo {
    s32 x{}, y{};
    s32 vx_q8{}, vy_q8{};     // exact Q8.8 px/frame velocity
    s32 bx0{}, by0{}, bx1{}, by1{};
    u8 kind{};                // 0 = cannonball/shrapnel, 1 = fast Orb/Mutoid laser, 2 = Cobra flame, 3 = exploding cball
};

struct Box2 { s32 x0{}, y0{}, x1{}, y1{}; };
struct Point2 { s32 x{}, y{}; };

struct ArenaIntel {
    static constexpr int kGridW = 10, kGridH = 6;
    static constexpr int kGridN = kGridW * kGridH;
    s32 tlx{}, tly{};
    s32 floor_x0{}, floor_y0{}, floor_x1{}, floor_y1{};
    s32 gate_top_x{}, gate_top_y{}, gate_top_x0{}, gate_top_x1{};
    s32 left_door_y{}, right_door_y{};
    u8 open_gates{}; // bit0=left, bit1=right, bit2=top
    bool boss_on{};
    bool boss_dying{};      // ENDON / Scarface Skull dead / Twin Cobras dead
    bool boss_phase_wait{}; // Scarface Face->Skull transform (RBFLG == 1, invulnerable)
    bool has_dead_boss{};
    s32 dead_boss_x{}, dead_boss_y{};
    bool has_pit{};
    s32 pit_y{}, pit_safe_x0{}, pit_safe_x1{};
    bool exit_arrow{};
    s32 exit_x{}, exit_y{};
    Point2 exits[4]{};
    int exit_count{};

    HumanInfo humans[2]{};
    int human_count{};

    // What the runtime perceives each frame. The AI roster keeps the limits it was tuned with; with
    // players 3/4 in the game every hostile object counts, since these lists are also what can hurt
    // them (four-human crowds pass 96, and the rest walked straight through P3/P4).
    static constexpr int kMaxEnemies = 256, kMaxShots = 128, kMaxMines = 64;
    int enemy_cap = 96, shot_cap = 64, mine_cap = 24;
    EnemyInfo enemies[kMaxEnemies]{};
    int enemy_count{};

    ShotInfo shots[kMaxShots]{};
    int shot_count{};

    Point2 mines[kMaxMines]{};
    int mine_count{};

    Box2 piles[16]{}; // TYPPILE floor obstacles that block bullets
    int pile_count{};

    Point2 pickups[24]{};
    int pickup_count{};

    int raw_threat[kGridN]{};
    int cell_threat[kGridN]{}; // diffused 10x6 tactical flow & safety field
    s32 enemy_cx{}, enemy_cy{};

    int cell_of(s32 x, s32 y) const {
        const s32 w = std::max<s32>(1, floor_x1 - floor_x0);
        const s32 h = std::max<s32>(1, floor_y1 - floor_y0);
        const int gx = clampi(int((x - floor_x0) * kGridW / w), 0, kGridW - 1);
        const int gy = clampi(int((y - floor_y0) * kGridH / h), 0, kGridH - 1);
        return gy * kGridW + gx;
    }

    int sample_threat(s32 x, s32 y) const {
        return cell_threat[cell_of(x, y)];
    }

    // Check corridor threat along the path between two points so bots don't walk through enemy walls
    int path_threat(s32 x0, s32 y0, s32 x1, s32 y1) const {
        const s32 mx1 = (x0 * 2 + x1) / 3, my1 = (y0 * 2 + y1) / 3;
        const s32 mx2 = (x0 + x1 * 2) / 3, my2 = (y0 + y1 * 2) / 3;
        return (sample_threat(mx1, my1) + sample_threat(mx2, my2)) / 2;
    }

    s32 cell_center_x(int gx) const {
        return floor_x0 + (floor_x1 - floor_x0) * (2 * gx + 1) / (2 * kGridW);
    }
    s32 cell_center_y(int gy) const {
        return floor_y0 + (floor_y1 - floor_y0) * (2 * gy + 1) / (2 * kGridH);
    }

    // Fast line-of-sight test against TYPPILE floor bullet blockers
    bool los_blocked(s32 x0, s32 y0, s32 x1, s32 y1) const {
        if (pile_count == 0) return false;
        const s32 dx = x1 - x0, dy = y1 - y0;
        for (int i = 0; i < pile_count; ++i) {
            const auto& b = piles[i];
            if (std::max(x0, x1) < b.x0 || std::min(x0, x1) > b.x1 ||
                std::max(y0, y1) < b.y0 || std::min(y0, y1) > b.y1) continue;
            // Sample 5 interior points along the segment (zero division, handles all obstacle shapes)
            for (int k = 1; k <= 5; ++k) {
                const s32 sx = x0 + (dx * k) / 6;
                const s32 sy = y0 + (dy * k) / 6;
                if (sx >= b.x0 && sx <= b.x1 && sy >= b.y0 && sy <= b.y1) return true;
            }
        }
        return false;
    }

    // Circuit 2 bottomless pit test (WAVES.ASM STOPME / STX table)
    bool in_pit(s32 x, s32 y, int pad = 6) const {
        if (!has_pit) return false;
        return y >= pit_y - pad && (x < pit_safe_x0 + pad || x > pit_safe_x1 - pad);
    }

    void clamp_out_of_pit(s32& x, s32& y, int pad = 6) const {
        if (!in_pit(x, y, pad)) return;
        const s32 up_y = pit_y - pad - 1;
        const s32 safe_x = clampi(x, pit_safe_x0 + pad, pit_safe_x1 - pad);
        if (std::abs(y - up_y) <= std::abs(x - safe_x)) y = up_y;
        else x = safe_x;
    }

    void door_world_pos(CompanionDoor d, s32& out_x, s32& out_y) const {
        switch (d) {
        case CompanionDoor::Top:    out_x = gate_top_x; out_y = gate_top_y; break;
        case CompanionDoor::Left:   out_x = floor_x0 - 8; out_y = left_door_y; break;
        case CompanionDoor::Right:  out_x = floor_x1 + 8; out_y = right_door_y; break;
        case CompanionDoor::Bottom: out_x = gate_top_x; out_y = floor_y1 + 8; break;
        }
    }
};

void build_arena_intel(const Machine& m, ArenaIntel& in) {
    in = {};
    if (m.xplayers.joined_count()) {
        in.enemy_cap = ArenaIntel::kMaxEnemies; in.shot_cap = ArenaIntel::kMaxShots; in.mine_cap = ArenaIntel::kMaxMines;
    }
    const u32 tl = rl32(m, kWorldTL);
    in.tlx = s16(tl & 0xffffu);
    in.tly = s16((tl >> 16) & 0xffffu);
    in.boss_on = rb8(m, kBossOn) != 0;

    // Default Widescreen arena floor bounds (upgraded below from live player PDATA when available)
    in.floor_x0 = in.tlx + 48;
    in.floor_x1 = in.tlx + (enhanced_scene(m) ? 488 : 352);
    in.floor_y0 = in.tly + 50;
    in.floor_y1 = in.tly + 214;

    // Top doorway center from WAVEYX + live gate leaf objects when present
    const u32 wyx = rl32(m, kWaveYX);
    const s32 oy = s16((wyx >> 16) & 0xffffu);
    const s32 gate_margin = rb8(m, kGateWideFlg) ? 45 : 0;
    const s32 local_gl = (enhanced_scene(m) ? 237 : 165) - gate_margin;
    const s32 local_gr = local_gl + 72 + 2 * gate_margin;
    in.gate_top_x0 = in.tlx + local_gl;
    in.gate_top_x1 = in.tlx + local_gr;
    in.gate_top_x  = (in.gate_top_x0 + in.gate_top_x1) / 2;
    in.gate_top_y  = (oy > in.tly - 40 && oy < in.tly + 80) ? (oy + 48) : (in.tly + 48);

    const s32 def_mid_y = (in.floor_y0 + in.floor_y1) / 2;
    in.left_door_y = def_mid_y;
    in.right_door_y = def_mid_y;
    if (const u32 lg = rl32(m, kGateKeepLeft); valid_obj_addr(lg) && (rw16(m, lg + OFLAGS) & 0x8000u)) {
        const s32 gx = obj_cx(m, lg), gy = obj_cy(m, lg);
        if (std::abs(gx - in.floor_x0) <= 64 && gy >= in.tly + 70 && gy <= in.tly + 190) in.left_door_y = gy;
    }
    if (const u32 rg = rl32(m, kGateKeepRight); valid_obj_addr(rg) && (rw16(m, rg + OFLAGS) & 0x8000u)) {
        const s32 gx = obj_cx(m, rg), gy = obj_cy(m, rg);
        if (std::abs(gx - in.floor_x1) <= 64 && gy >= in.tly + 70 && gy <= in.tly + 190) in.right_door_y = gy;
    }

    in.open_gates = u8((rb8(m, kGateLeft) != 0 ? 1 : 0) |
                       (rb8(m, kGateRight) != 0 ? 2 : 0) |
                       (rb8(m, kGateTop) != 0 ? 4 : 0));

    // Exact Circuit 2 pit geometry from WAVES.ASM BOUND + STX
    const u8 bound = rb8(m, kBound);
    if (bound >= 1u && bound <= 3u) {
        const u32 tbl = (m.enhanced && !m.enhanced_data.empty()) ? enhanced_data_address(kPitLimitsAddr) : kPitLimitsAddr;
        const u32 lim = rl32(m, tbl + u32(bound - 1u) * 32u);
        const s32 pl = s16(lim >> 16);
        const s32 pr = s16(lim & 0xffffu);
        if (pr > pl && pr - pl < 700) {
            in.has_pit = true;
            in.pit_y = in.tly + 183;
            in.pit_safe_x0 = in.tlx + pl;
            in.pit_safe_x1 = in.tlx + pr;
        }
    }

    // Exact L8 boss death & phase-transition detection across ALL 4 bosses:
    // Mutoid Man & Master MC (ENDON=1), Scarface (FACEON & RBFLG==1 transforming / RBFLG==3 dead),
    // Twin Cobras (ENDON=1 and COBFLG!=0, which persists even after ENDON clears if remnants linger).
    const u16 circuit = rw16(m, kCircuitWord);
    const u16 wave = rw16(m, kWaveWord);
    const bool endon = rb8(m, kEndOn) != 0;
    const bool face_on = rw16(m, kFaceOn) != 0;
    const u16 rbflg = rw16(m, kRbFlg);
    const bool scarface_transform = face_on && rbflg == 1u;
    const bool scarface_dead = face_on && rbflg == 3u;
    const bool cobra_dead = in.boss_on && circuit == 2u && wave == 7u && rw16(m, kCobFlg) != 0u;
    in.boss_phase_wait = scarface_transform;
    in.boss_dying = endon || scarface_dead || cobra_dead;

    // Read live human players, exact room bounds from PDATA (+0x240..0x2a0), and live 360-deg aim vector!
    static constexpr int kAimSectorByBits[16] = {0, 0, 4, 0, 6, 7, 5, 0, 2, 1, 3, 0, 0, 0, 0, 0};
    for (int p = 0; p < 2; ++p) {
        const u32 obj = rl32(m, kPlyrObjs + u32(p) * 32u);
        const u32 proc = rl32(m, kPlyrPrcs + u32(p) * 32u);
        const u32 off_p = proc - 0x01086790u;
        const u32 off_o = obj - object_pool_base;
        if (off_p >= 240u * 0x5a0u || (off_p % 0x5a0u) != 0) continue;
        if (off_o >= object_slots * object_stride || (off_o % object_stride) != 0) continue;
        const s32 l0 = s16(rl32(m, proc + 0x280u) >> 16) + 8;
        const s32 l1 = s16(rl32(m, proc + 0x2a0u) >> 16) + 8;
        const s32 u0 = s16(rl32(m, proc + 0x240u) >> 16) + 18;
        const s32 u1 = s16(rl32(m, proc + 0x260u) >> 16) + 18;
        if (l1 - l0 >= 120 && l1 - l0 < 600) { in.floor_x0 = l0; in.floor_x1 = l1; }
        if (u1 - u0 >= 80 && u1 - u0 < 300)  { in.floor_y0 = u0; in.floor_y1 = u1; }
        const bool dead = ((rw16(m, proc + 0x200u) >> 8) | (rw16(m, proc + 0x210u) & 255u)) != 0;
        if (dead) continue;
        const s32 hx = obj_cx(m, obj);
        const s32 hy = obj_cy(m, obj) + 12;
        if (hx < in.tlx - 40 || hx > in.tlx + 580 || hy < in.tly - 40 || hy > in.tly + 290) continue;
        auto& h = in.humans[p];
        h.alive = true;
        h.x = hx;
        h.y = hy;
        h.vx_q8 = s32(rl32(m, obj + OXVEL)) >> 8;
        h.vy_q8 = s32(rl32(m, obj + OYVEL)) >> 8;
        const u16 aim_in = m.aim_inputs[std::size_t(p)];
        const unsigned aim_nib = (aim_in >> 4) & 15u;
        if (aim_nib != 0) {
            const int sec = kAimSectorByBits[aim_nib]; // 0=N clockwise
            int q4 = (sec * 720 + 4320) % 5760;        // convert to 0=E clockwise
            if (aim_in >> 10) q4 = (q4 + ((int(aim_in >> 10) - 32) * 720) / 62 + 5760) % 5760;
            const int deg = (q4 / 16) % 360;
            h.firing = true;
            h.aim_cos_q15 = cos_q15(deg);
            h.aim_sin_q15 = sin_q15(deg);
        }
        ++in.human_count;
    }

    s64 sum_ex = 0, sum_ey = 0;
    s64 dead_boss_sx = 0, dead_boss_sy = 0;
    int dead_boss_n = 0;
    // Walk live OBJLST only: BAKLST background tiles retain stale OIDs (e.g. 0x9000) with M_INUSE set,
    // and KILOBJ returns objects to OFREE without clearing M_INUSE.
    for (u32 n = rl32(m, kObjLst), guard = 0; n && guard < object_slots; n = rl32(m, n), ++guard) {
        if (!valid_obj_addr(n)) break;
        const int slot = int((n - object_pool_base) / object_stride);
        const u16 fl = rw16(m, n + OFLAGS);
        if (!(fl & 0x8000u) || (fl & 0x0900u)) continue;
        const u16 id = rw16(m, n + OID);

        // Exit arrow (ROBO SUBARW) — rooms can have 1 or 2 branching exit doors!
        if (id == 1u) {
            const s32 ax = obj_cx(m, n), ay = obj_cy(m, n);
            in.exit_arrow = true;
            in.exit_x = ax; in.exit_y = ay;
            if (in.exit_count < 4) in.exits[in.exit_count++] = {ax, ay};
            continue;
        }
        // Floor mine (CLSNEUT | TYPMINE) — lethal floor hazard, NEVER shootable!
        if (id == 0x1700u) {
            if (in.mine_count < in.mine_cap) {
                const s32 mx = obj_cx(m, n), my = obj_cy(m, n);
                in.mines[in.mine_count++] = {mx, my};
                in.raw_threat[in.cell_of(mx, my)] += 55;
            }
            continue;
        }
        // Floor obstacle / pillar / wall edge (TYPPILE) — blocks bullets!
        if ((id & 0x1f00u) == 0x1a00u) {
            if (in.pile_count < 16) {
                const s32 ox = s16(rw16(m, n + OXPOS));
                const s32 oy_o = s16(rw16(m, n + OYPOS));
                const s32 ow = std::max<s32>(4, s32(rw16(m, n + OSIZEX)));
                const s32 oh = std::max<s32>(4, s32(rw16(m, n + OSIZEY)));
                in.piles[in.pile_count++] = {ox, oy_o, ox + ow, oy_o + oh};
                in.raw_threat[in.cell_of(ox + ow / 2, oy_o + oh / 2)] += 40;
            }
            continue;
        }
        // Floor pickup icon (keep clear so we never clutter drops for humans)
        if ((id & 0x1f00u) == 0x0c00u) {
            if (in.pickup_count < 24) in.pickups[in.pickup_count++] = {obj_cx(m, n), obj_cy(m, n)};
            continue;
        }

        // Enemies, hostile shots (CLSENMY), solo neutral Tanks (CLSNEUT|TYPTANK = 0x0e00), and Spinning Razors (0x0b00)!
        const bool is_chaser = (id == 0x0b00u);
        const bool is_neut_tank = (id == 0x0e00u);
        const bool is_enemy_cls = ((id & 0xe000u) == 0x8000u);
        if (!is_chaser && !is_neut_tank && !is_enemy_cls) continue;

        const unsigned type = is_chaser ? 0x1eu : is_neut_tank ? 0x0eu : ((id >> 8) & 0x1fu);
        const unsigned sub = id & 0xffu;
        const s32 ox = s16(rw16(m, n + OXPOS));
        const s32 oy_obj = s16(rw16(m, n + OYPOS));
        const s32 ow = std::max<s32>(4, s32(rw16(m, n + OSIZEX)));
        const s32 oh = std::max<s32>(4, s32(rw16(m, n + OSIZEY)));
        const s32 cx = ox + ow / 2;
        const s32 cy = oy_obj + oh / 2;
        if (cx < in.tlx - 32 || cx > in.tlx + 568 || cy < in.tly - 32 || cy > in.tly + 288) continue;

        const s32 ins_x = (fl & 0x400u) ? 0 : std::max<s32>(1, ow / 8);
        const s32 ins_y = (fl & 0x400u) ? 0 : std::max<s32>(1, oh / 8);
        const s32 vx_q8 = s32(rl32(m, n + OXVEL)) >> 8;
        const s32 vy_q8 = s32(rl32(m, n + OYVEL)) >> 8;

        // Non-shootable hostile projectiles: Cannonball/Shrapnel (0x15), Orb/Mutoid Laser (0x05), Cobra Flame (0x0a|0x40)
        const bool is_cobra_flame = (type == 0x0au && sub == 0x40u);
        if (type == 0x15u || type == 0x05u || is_cobra_flame) {
            if (in.boss_dying && (type == 0x05u || is_cobra_flame)) continue;
            if (in.shot_count < in.shot_cap) {
                const u8 skind = (type == 0x05u) ? 1u : is_cobra_flame ? 2u : 0u;
                in.shots[in.shot_count++] = {cx, cy, vx_q8, vy_q8,
                                             ox + ins_x, oy_obj + ins_y, ox + ow - ins_x, oy_obj + oh - ins_y, skind};
            }
            continue;
        }
        // Dying / transforming boss objects: record blast centroid, NEVER shoot or treat as lethal!
        if (!is_chaser && is_boss_type(type) &&
            (in.boss_dying || (in.boss_phase_wait && type == 0x19u))) {
            dead_boss_sx += cx;
            dead_boss_sy += cy;
            ++dead_boss_n;
            continue;
        }
        // Exploding shootable cannonball (TYPCBL2 = 0x16): BOTH a deadly shot to dodge AND a shootable threat!
        const bool is_exp_cball = (type == 0x16u);
        if (is_exp_cball && in.shot_count < in.shot_cap) {
            in.shots[in.shot_count++] = {cx, cy, vx_q8, vy_q8,
                                         ox + ins_x, oy_obj + ins_y, ox + ow - ins_x, oy_obj + oh - ins_y, 3u};
        }

        if (in.enemy_count < in.enemy_cap) {
            auto& e = in.enemies[in.enemy_count++];
            e.obj_slot = u16(slot);
            e.type = u8(type);
            e.weight = is_chaser ? 9u : u8(enemy_priority_weight(type));
            e.radius = is_chaser ? 22u : u8(enemy_body_radius(type));
            e.is_boss = (!is_chaser && is_boss_type(type)) ? 1u : 0u;
            // Exact COLL2.ASM body-contact lethality
            if (is_exp_cball || type == 0x08u || type == 0x11u) e.contact_lethal = 0u;
            else if (type == 0x0au) e.contact_lethal = (sub <= 3u) ? 1u : 0u;
            else if (type == 0x18u) e.contact_lethal = (sub == 0x07u) ? 0u : 1u;
            else e.contact_lethal = 1u;
            // Boss weakspots & interceptable exploding cannonballs
            e.weakspot = ((type == 0x0au && sub == 0x30u) ||
                          (type == 0x18u && (sub == 0x05u || sub == 0x06u || sub == 0x07u || sub == 0x08u)) ||
                          is_exp_cball) ? 1u : 0u;
            e.x = cx; e.y = cy;
            e.vx_q8 = vx_q8; e.vy_q8 = vy_q8;
            e.bx0 = ox + ins_x; e.by0 = oy_obj + ins_y;
            e.bx1 = ox + ow - ins_x; e.by1 = oy_obj + oh - ins_y;
            sum_ex += cx; sum_ey += cy;

            const int cell = in.cell_of(cx, cy);
            const int extra_thr = (type == 0x10u) ? 45 : is_chaser ? 70 : e.is_boss ? 50 : 0;
            in.raw_threat[cell] += 22 + int(e.weight) * 18 + extra_thr;

            for (int p = 0; p < 2; ++p) {
                if (!in.humans[p].alive) continue;
                const s32 dx = cx - in.humans[p].x, dy = cy - in.humans[p].y;
                e.player_dist[p] = s32(isqrt32(u64(s64(dx) * dx + s64(dy) * dy)));
                // Closest approach in the player's moving frame. A fast pass across
                // the player's field of view is not necessarily a collision.
                if ((e.contact_lethal || is_exp_cball) && std::abs(dx) < 180 && std::abs(dy) < 180) {
                    const s64 vx = s64(e.vx_q8) - in.humans[p].vx_q8;
                    const s64 vy = s64(e.vy_q8) - in.humans[p].vy_q8;
                    const s64 closing = -(dx * vx + dy * vy);
                    if (closing > 0) {
                        const s64 speed2 = vx * vx + vy * vy;
                        const s64 t = std::min<s64>(22, (closing * 256 + speed2 / 2) / speed2);
                        const s64 mx = dx + vx * t / 256, my = dy + vy * t / 256;
                        const int reach = 18 + std::min<int>(e.radius, 16);
                        if (mx * mx + my * my < reach * reach)
                            e.intercept[p] = 880 - int(t) * 20;
                    }
                }
            }
        }
    }

    // Mark active open enemy spawn chutes as hot danger cones in the tactical grid
    if (in.open_gates & 1u) in.raw_threat[in.cell_of(in.floor_x0 + 18, (in.floor_y0 + in.floor_y1) / 2)] += 70;
    if (in.open_gates & 2u) in.raw_threat[in.cell_of(in.floor_x1 - 18, (in.floor_y0 + in.floor_y1) / 2)] += 70;
    if (in.open_gates & 4u) in.raw_threat[in.cell_of(in.gate_top_x, in.floor_y0 + 14)] += 70;

    // 1-hop diffused 10x6 safety/threat field (fast smooth spatial gradient across whole arena)
    for (int gy = 0; gy < ArenaIntel::kGridH; ++gy) {
        for (int gx = 0; gx < ArenaIntel::kGridW; ++gx) {
            const int idx = gy * ArenaIntel::kGridW + gx;
            int nb = 0;
            if (gx > 0) nb += in.raw_threat[idx - 1];
            if (gx + 1 < ArenaIntel::kGridW) nb += in.raw_threat[idx + 1];
            if (gy > 0) nb += in.raw_threat[idx - ArenaIntel::kGridW];
            if (gy + 1 < ArenaIntel::kGridH) nb += in.raw_threat[idx + ArenaIntel::kGridW];
            const bool edge_x = (gx == 0 || gx == ArenaIntel::kGridW - 1);
            const bool edge_y = (gy == 0 || gy == ArenaIntel::kGridH - 1);
            // With enemies on the floor a wall is a trap (half of all companion deaths were within
            // 14 px of one), so edge and corner cells cost far more than in a quiet room.
            const int geo_pen = in.enemy_count > 0 ? ((edge_x && edge_y) ? 120 : (edge_x || edge_y) ? 38 : 0)
                                                   : ((edge_x && edge_y) ? 45 : (edge_x || edge_y) ? 14 : 0);
            in.cell_threat[idx] = in.raw_threat[idx] + nb / 3 + geo_pen;
        }
    }

    if (in.enemy_count > 0) {
        in.enemy_cx = s32(sum_ex / in.enemy_count);
        in.enemy_cy = s32(sum_ey / in.enemy_count);
        // Symmetric O(N^2/2) cluster density with fast AABB reject (3x faster on dense waves!)
        for (int i = 0; i < in.enemy_count; ++i) {
            const s32 xi = in.enemies[i].x, yi = in.enemies[i].y;
            for (int j = i + 1; j < in.enemy_count; ++j) {
                const s32 dx = in.enemies[j].x - xi;
                if (dx < -44 || dx > 44) continue;
                const s32 dy = in.enemies[j].y - yi;
                if (dy < -44 || dy > 44) continue;
                if (dx * dx + dy * dy <= 44 * 44) {
                    ++in.enemies[i].cluster;
                    ++in.enemies[j].cluster;
                }
            }
        }
    } else {
        in.enemy_cx = (in.floor_x0 + in.floor_x1) / 2;
        in.enemy_cy = (in.floor_y0 + in.floor_y1) / 2;
    }
    if (dead_boss_n > 0) {
        in.has_dead_boss = true;
        in.dead_boss_x = s32(dead_boss_sx / dead_boss_n);
        in.dead_boss_y = s32(dead_boss_sy / dead_boss_n);
    }
}

// Compute exact barrel-tip world coordinates matching enhanced.cpp place_player_shot()!
void companion_barrel_tip(const Machine& m, int slot, const CompanionActor& a,
                          const CompanionWeaponSpec& w, s32 cos_a, s32 sin_a,
                          s32& out_mx, s32& out_my) {
    const s32 wx = a.wx_q8 >> 8, wy = a.wy_q8 >> 8;
    const int blk = clampi(int(w.torso_block), 0, 5);
    const DirArt tdir = kDirArt[a.aim_dir8 & 7];
    const u32 torso_hdr = kTorsoHdr[blk][tdir.idx][1]; // firing/recoil cel matches retail barrel tip
    const std::size_t gfx_sz = (slot >= 0 && slot < kCompanionSlots && m.companion_gfx[std::size_t(slot)])
                                   ? m.companion_gfx[std::size_t(slot)]->size()
                                   : m.gfx.size();
    // Measured unmirrored barrel tips from enhanced.cpp place_player_shot (0=N, 1=NW, 2=W, 3=SW, 4=S)
    struct Tip { int x, y; };
    static constexpr Tip kTips[6][5] = {
        {{6,0},{0,0},{0,4},{0,17},{6,21}},    // 0: Machine Gun
        {{6,0},{0,0},{0,4},{0,17},{6,21}},    // 1: Standard Gun
        {{13,0},{0,0},{0,6},{0,17},{4,24}},   // 2: Spread Gun
        {{6,0},{3,4},{0,6},{1,12},{1,12}},    // 3: Grenade Launcher
        {{12,0},{11,0},{0,1},{0,2},{2,11}},   // 4: Heavy Gun
        {{14,0},{5,0},{0,2},{0,14},{1,12}},   // 5: Buzz Saw / Special
    };
    const int tip_dir = clampi(4 - tdir.idx, 0, 4);
    if (torso_hdr >= 0xff800000u && gfx_sz > 0) {
        const int rw = int(rw16(m, torso_hdr));
        const int rh = int(rw16(m, torso_hdr + 0x10u));
        const int rax = s16(rw16(m, torso_hdr + 0x20u));
        const int ray = s16(rw16(m, torso_hdr + 0x30u));
        if (rw > 0 && rh > 0 && rw <= 64 && rh <= 64) {
            const int ti = clampi(kTips[blk][tip_dir].x, 0, rw - 1);
            const int tj = clampi(kTips[blk][tip_dir].y, 0, rh - 1);
            const s32 bx = tdir.mirror ? (wx + rax - ti) : (wx - rax + ti);
            const s32 by = (wy - 54) - ray + tj;
            // Small +3px forward step along the analog ray so the round clears the muzzle cleanly
            out_mx = bx + s32((s64(cos_a) * 3) / 32767);
            out_my = by + s32((s64(sin_a) * 3) / 32767);
            return;
        }
    }
    // Fallback if ROM headers unavailable: chest height (wy - 24) + barrel length along aim ray
    out_mx = wx + s32((s64(cos_a) * 14) / 32767);
    out_my = (wy - 24) + s32((s64(sin_a) * 12) / 32767);
}

inline bool player_in_game(const Machine& m, int p, const ArenaIntel& in) {
    const int idx = p & 1;
    const u16 status = rw16(m, kStatus);
    if (status != 0u) return (status & (1u << idx)) != 0u;
    if (in.humans[idx].alive) return true;
    const u32 obj = rl32(m, kPlyrObjs + u32(idx) * 32u);
    const u32 proc = rl32(m, kPlyrPrcs + u32(idx) * 32u);
    const u32 off_p = proc - 0x01086790u;
    const u32 off_o = obj - object_pool_base;
    return (off_p < 240u * 0x5a0u && (off_p % 0x5a0u) == 0u &&
            off_o < object_slots * object_stride && (off_o % object_stride) == 0u);
}

// ------------------------------------------------------------------ Signature Weapon Firing Engine
void fire_companion_shot(Machine& m, CompanionState& st, int slot, CompanionActor& a,
                         const CompanionSlotConfig& cfg, const ArenaIntel& in,
                         s32 target_x, s32 target_y, int active_companions) {
    const CompanionWeaponSpec& w = companion_weapon(cfg.char_id);
    const u16 var_tag = u16(kCompanionWeaponTagBase | (cfg.char_id & 0x7fu));
    // Credit shots/kills to this slot's player when both are active, or to whichever human player is in game.
    int owner = slot & 1;
    if (!player_in_game(m, owner, in) && player_in_game(m, owner ^ 1, in)) {
        owner ^= 1;
    }

    const int deg = (int(a.aim_deg_q4) / 16) % 360;
    const s32 cos_a = cos_q15(deg), sin_a = sin_q15(deg);
    const s32 wx = a.wx_q8 >> 8, wy = a.wy_q8 >> 8;
    s32 mx = wx, my = wy - 24;
    companion_barrel_tip(m, slot, a, w, cos_a, sin_a, mx, my);

    a.recoil = 7;
    a.muzzle_flash = 3;
    a.muzzle_lx = s16(mx - in.tlx);
    a.muzzle_ly = s16(my - in.tly);
    a.aim_dx_q8 = s16(cos_a >> 7);
    a.aim_dy_q8 = s16(sin_a >> 7);
    ++a.phase;

    const u8 base_flags = u8(kVarShot | kVarCompanionFlag);
    const u8 base_pad = u8(slot & 7);   // body slot 0..5 (bits 0-2; 0x80 = mirror)
    const s32 speed16 = s32(w.speed_qpx ? w.speed_qpx : 28) << 14;
    const u16 life = w.life ? w.life : 32;

    auto emit_proj = [&](VariantSpawnKind kind, s32 sx, s32 sy, int angle_deg, s32 spd16, u16 plife, u8 extra_pad = 0) {
        const s32 vx = s32((s64(cos_q15(angle_deg)) * spd16) / 32767);
        const s32 vy = s32((s64(sin_q15(angle_deg)) * spd16) / 32767);
        queue_cmp_spawn(m, kind, var_tag, owner, sx, sy, plife, vx, vy, base_flags, u8(base_pad | extra_pad));
    };

    auto fire_volley = [&](VariantSpawnKind kind, int count, int spread, u8 pat, s32 spd16, u16 plife) {
        for (int i = 0; i < count; ++i) {
            int aoff = 0;
            s32 lx = 0, ly = 0;
            u8 mirror_bit = (i & 1) ? 0x80u : 0u;
            if (pat == kCmpPatParallel) {
                const int lane = (i - (count - 1) / 2) * std::max(4, spread);
                const int off = (count == 2) ? ((i == 0 ? -spread : spread) / 2) : lane;
                lx = s32((-s64(sin_a) * off) / 32767);
                ly = s32((s64(cos_a) * off) / 32767);
            } else if (pat == kCmpPatJitter) {
                const int j = int(next_rng(st) % u32(std::max(1, spread * 2 + 1))) - spread;
                aoff = j;
                if (w.kind == CompanionWeaponKind::Shotgun) {
                    const int spd_pct = 84 + int(next_rng(st) % 33);
                    emit_proj(kind, mx, my, deg + aoff, s32(s64(spd16) * spd_pct / 100), plife, mirror_bit);
                    continue;
                }
            } else if (pat == kCmpPatAltTwin) {
                const int side = (a.phase & 1) ? 1 : -1;
                lx = s32((-s64(sin_a) * side * 4) / 32767);
                ly = s32((s64(cos_a) * side * 4) / 32767);
                aoff = side * (spread / 2);
            } else if (count > 1) {
                aoff = -spread * (count - 1) / 2 + spread * i;
            }
            emit_proj(kind, mx + lx, my + ly, deg + aoff, spd16, plife, mirror_bit);
        }
    };

    switch (w.kind) {
    case CompanionWeaponKind::Rifle:
        fire_volley(VariantSpawnKind::CompanionRifle, w.pellets, w.spread_deg, w.pattern, speed16, life);
        break;
    case CompanionWeaponKind::Spread:
    case CompanionWeaponKind::Flame:
        fire_volley(VariantSpawnKind::Fragment, w.pellets, w.spread_deg, w.pattern, speed16, life);
        break;
    case CompanionWeaponKind::Shotgun:
        fire_volley(VariantSpawnKind::Fragment, w.pellets, w.spread_deg, w.pattern, speed16, life);
        if (w.blast_blasts) {
            const s32 bx = mx + s32((s64(cos_a) * 14) / 32767);
            const s32 by = my + s32((s64(sin_a) * 14) / 32767);
            queue_cmp_spawn(m, VariantSpawnKind::Blast, var_tag, owner, bx, by, 1, 0, 0, u8(kVarSecondary | kVarCompanionFlag), base_pad);
        }
        play_cmp_sfx(m, kSfxExp1, 14);
        break;
    case CompanionWeaponKind::Rocket:
        fire_volley(VariantSpawnKind::CompanionRocket, w.pellets, w.spread_deg, w.pattern, speed16, life);
        play_cmp_sfx(m, kSfxExp1, 16);
        break;
    case CompanionWeaponKind::Pod:
        fire_volley(VariantSpawnKind::PodShot, w.pellets, w.spread_deg, w.pattern, speed16, life);
        break;
    case CompanionWeaponKind::Lobber: {
        const s32 ay = wy - 20;
        const s32 dx = target_x - wx, dy = target_y - ay;
        const s32 dist = std::max<s32>(40, std::min<s32>(220, s32(isqrt32(u64(s64(dx) * dx + s64(dy) * dy)))));
        const s32 lx = clampi(wx + s32(s64(cos_a) * dist / 32767), in.floor_x0 + 8, in.floor_x1 - 8);
        const s32 ly = clampi(ay + s32(s64(sin_a) * dist / 32767), in.floor_y0 + 8, in.floor_y1 - 8);
        spawn_cmp_lob(st, 0, u8(slot), cfg.char_id, u8(owner), w.tint, mx, my, lx, ly, std::max<u8>(18, w.life));
        play_cmp_sfx(m, kSfxGate, 14);
        break;
    }
    case CompanionWeaponKind::Blade:
        if (w.boomerang) {
            const s32 ay = wy - 20;
            const s32 reach = 115;
            const s32 lx = clampi(wx + s32(s64(cos_a) * reach / 32767), in.floor_x0 + 4, in.floor_x1 - 4);
            const s32 ly = clampi(ay + s32(s64(sin_a) * reach / 32767), in.floor_y0 + 4, in.floor_y1 - 4);
            spawn_cmp_lob(st, 1, u8(slot), cfg.char_id, u8(owner), w.tint, mx, my, lx, ly, std::max<u8>(26, w.life));
            // Also fire a fast piercing boomerang Fragment so retail COLL2 resolves hits reliably
            emit_proj(VariantSpawnKind::Fragment, mx, my, deg, speed16, life);
        } else {
            fire_volley(VariantSpawnKind::Fragment, w.pellets, w.spread_deg, w.pattern, speed16, life);
        }
        break;
    case CompanionWeaponKind::Beam: {
        const s32 beam_len = 260;
        const s32 ex = clampi(mx + s32(s64(cos_a) * beam_len / 32767), in.floor_x0 - 10, in.floor_x1 + 10);
        const s32 ey = clampi(my + s32(s64(sin_a) * beam_len / 32767), in.floor_y0 - 10, in.floor_y1 + 10);
        const u8 bwidth = (w.beam_kind == 4) ? 3u : 2u;
        spawn_cmp_beam(st, w.beam_kind ? w.beam_kind : 1u, u8(slot), w.tint,
                       s16(mx - in.tlx), s16(my - in.tly), s16(ex - in.tlx), s16(ey - in.tly), 7, bwidth);
        fire_volley(VariantSpawnKind::Fragment, w.pellets, w.spread_deg, w.pattern, speed16, life);
        play_cmp_sfx(m, kSfxZap, 14);
        break;
    }
    case CompanionWeaponKind::Hybrid: {
        const unsigned p = a.phase;
        if (w.hybrid_mode == kHybMegaBuster) {
            if ((p % 4u) == 0u) {
                const s32 ex = clampi(mx + s32(s64(cos_a) * 240 / 32767), in.floor_x0 - 8, in.floor_x1 + 8);
                const s32 ey = clampi(my + s32(s64(sin_a) * 240 / 32767), in.floor_y0 - 8, in.floor_y1 + 8);
                spawn_cmp_beam(st, 4, u8(slot), 0x48E8FFu, s16(mx - in.tlx), s16(my - in.tly), s16(ex - in.tlx), s16(ey - in.tly), 7, 3);
                emit_proj(VariantSpawnKind::Fragment, mx, my, deg, speed16 + (8 << 14), life);
                play_cmp_sfx(m, kSfxZap, 14);
            } else {
                emit_proj(VariantSpawnKind::Fragment, mx, my, deg, speed16, 26);
            }
        } else if (w.hybrid_mode == kHybM203) {
            if ((p % 4u) == 0u) {
                const s32 ay = wy - 20;
                const s32 dx = target_x - wx, dy = target_y - ay;
                const s32 dist = std::max<s32>(50, std::min<s32>(200, s32(isqrt32(u64(s64(dx) * dx + s64(dy) * dy)))));
                const s32 lx = clampi(wx + s32(s64(cos_a) * dist / 32767), in.floor_x0 + 8, in.floor_x1 - 8);
                const s32 ly = clampi(ay + s32(s64(sin_a) * dist / 32767), in.floor_y0 + 8, in.floor_y1 - 8);
                spawn_cmp_lob(st, 0, u8(slot), cfg.char_id, u8(owner), 0xFF7020u, mx, my, lx, ly, 24);
                play_cmp_sfx(m, kSfxExp1, 16);
            } else {
                emit_proj(VariantSpawnKind::CompanionRifle, mx, my, deg, speed16, life);
            }
        } else if (w.hybrid_mode == kHybLink) {
            const s32 ay = wy - 20;
            if ((p & 1u) == 0u) {
                const s32 lx = clampi(wx + s32(s64(cos_a) * 115 / 32767), in.floor_x0 + 6, in.floor_x1 - 6);
                const s32 ly = clampi(ay + s32(s64(sin_a) * 115 / 32767), in.floor_y0 + 6, in.floor_y1 - 6);
                spawn_cmp_lob(st, 1, u8(slot), cfg.char_id, u8(owner), 0x48D8FFu, mx, my, lx, ly, 30);
                emit_proj(VariantSpawnKind::Fragment, mx, my, deg, speed16, life);
            } else {
                const s32 dx = target_x - wx, dy = target_y - ay;
                const s32 dist = std::max<s32>(45, std::min<s32>(185, s32(isqrt32(u64(s64(dx) * dx + s64(dy) * dy)))));
                const s32 lx = clampi(wx + s32(s64(cos_a) * dist / 32767), in.floor_x0 + 8, in.floor_x1 - 8);
                const s32 ly = clampi(ay + s32(s64(sin_a) * dist / 32767), in.floor_y0 + 8, in.floor_y1 - 8);
                spawn_cmp_lob(st, 0, u8(slot), cfg.char_id, u8(owner), 0x58B0FFu, mx, my, lx, ly, 24);
            }
        } else if (w.hybrid_mode == kHybGeralt) {
            if ((p & 1u) == 0u) {
                fire_volley(VariantSpawnKind::Fragment, 2, 12, kCmpPatFan, speed16, 22);
            } else {
                fire_volley(VariantSpawnKind::Fragment, 3, 16, kCmpPatFan, 22 << 14, 15);
            }
        } else { // Lawgiver: cycles Ricochet -> Incendiary Flame -> Precision Mini-Blast!
            const unsigned mode = p % 3u;
            if (mode == 0u) {
                emit_proj(VariantSpawnKind::CompanionRifle, mx, my, deg, speed16, life + 8);
            } else if (mode == 1u) {
                fire_volley(VariantSpawnKind::Fragment, 2, 10, kCmpPatFan, 24 << 14, 18);
            } else {
                emit_proj(VariantSpawnKind::CompanionRifle, mx, my, deg, speed16 + (6 << 14), life);
                const s32 bx = mx + s32((s64(cos_a) * 14) / 32767);
                const s32 by = my + s32((s64(sin_a) * 14) / 32767);
                queue_cmp_spawn(m, VariantSpawnKind::Blast, var_tag, owner, bx, by, 1, 0, 0, u8(kVarSecondary | kVarCompanionFlag), base_pad);
                play_cmp_sfx(m, kSfxExp1, 14);
            }
        }
        break;
    }
    }

    // Dynamic squad cadence scaling so 3-4 simultaneous companions stay fun & never starve the pool
    static constexpr int kSquadScalePct[5] = {100, 100, 107, 116, 128};
    // A trial steering a human seat must fire at the same cadence as a real pad.
    const int scale = extra_player_slot_human(m, slot) ? 100 : kSquadScalePct[clampi(active_companions, 1, 4)];
    const int base_cd = std::max<int>(6, int(w.cooldown) * scale / 100);
    if (w.burst_count > 1 && a.burst_rem == 0) {
        a.burst_rem = u8(w.burst_count - 1);
        a.burst_cd = std::max<u8>(2, w.burst_gap);
        a.fire_cd = u16(base_cd);
    } else if (a.burst_rem > 0) {
        --a.burst_rem;
        a.burst_cd = a.burst_rem ? std::max<u8>(2, w.burst_gap) : 0;
    } else {
        a.fire_cd = u16(base_cd);
    }
}

// ------------------------------------------------------------------ Shared Human-Like Target Acquisition & Firing
// Used in Active combat AND during late Entering (guns blazing as soon as boots hit the floor!).
struct AimResult {
    int best_idx{-1};
    bool has_target{};
    bool urgent_enemy{};
    s32 aim_tx{};
    s32 aim_ty{};
};

AimResult step_companion_aim_and_fire(Machine& m, CompanionState& st, int slot, CompanionActor& a,
                                      const CompanionSlotConfig& cfg, const ArenaIntel& in,
                                      int active_companions, bool allow_idle_scan) {
    AimResult res{};
    const CompanionWeaponSpec& w = companion_weapon(cfg.char_id);
    const s32 wx = a.wx_q8 >> 8;
    const s32 wy = a.wy_q8 >> 8;
    // Barrel/shoulder vertical pivot (~20px above feet) eliminates close-range vertical parallax overshoot!
    const s32 ax = wx;
    const s32 ay = wy - 20;

    // Strict 1-to-1 bodyguard binding: slot 0 guards P1, slot 1 guards P2.
    // Only fall back to the other human if our own player is temporarily respawning.
    int guard_p = slot & 1;
    if (!in.humans[guard_p].alive && in.humans[guard_p ^ 1].alive) {
        guard_p = guard_p ^ 1;
    }
    a.aggro_guard = u8(guard_p);

    // Boss death lockout (matches retail ENDON / Scarface SKBLO / Cobra death):
    // immediately cease fire so we never shoot exploding corpses or starve explosion pools.
    if (in.boss_dying) {
        a.burst_rem = 0;
        a.burst_cd = 0;
        a.target_slot = 0;
        a.acquire_cd = 0;
        if (allow_idle_scan) {
            if (in.exit_arrow) {
                a.target_deg_q4 = u16(iatan2_q4(in.exit_y - ay, in.exit_x - ax));
            } else if (in.has_dead_boss) {
                a.target_deg_q4 = u16(iatan2_q4(in.dead_boss_y - ay, in.dead_boss_x - ax));
            } else if (std::abs(a.vx_q8) + std::abs(a.vy_q8) > 52) {
                a.target_deg_q4 = u16(iatan2_q4(a.vy_q8, a.vx_q8));
            } else if (in.humans[guard_p].alive) {
                a.target_deg_q4 = u16(iatan2_q4(in.humans[guard_p].y - ay, in.humans[guard_p].x - ax));
            }
            const int diff = angle_diff_q4(int(a.target_deg_q4), int(a.aim_deg_q4));
            const int turn_q4 = 160;
            if (std::abs(diff) <= turn_q4) a.aim_deg_q4 = a.target_deg_q4;
            else a.aim_deg_q4 = u16((int(a.aim_deg_q4) + (diff > 0 ? turn_q4 : -turn_q4) + 5760) % 5760);
            a.aim_dir8 = q4_to_dir8_hyst(int(a.aim_deg_q4), a.aim_dir8, 112);
        }
        return res;
    }

    const bool prefers_pierce = (w.pierce > 0 || w.kind == CompanionWeaponKind::Beam || w.kind == CompanionWeaponKind::Rocket);
    const bool prefers_cluster = (w.kind == CompanionWeaponKind::Lobber || w.kind == CompanionWeaponKind::Pod ||
                                  w.kind == CompanionWeaponKind::Shotgun || w.kind == CompanionWeaponKind::Spread);
    const bool short_range_wpn = (w.kind == CompanionWeaponKind::Shotgun || w.kind == CompanionWeaponKind::Flame);

    // Pre-cache squad current target slots for O(1) focus-fire de-duplication
    u16 squad_targets[kCompanionSlots]{};
    for (int o = 0; o < kCompanionSlots; ++o) {
        if (o != slot && st.config[o].enabled && st.actors[o].state == u8(CompanionPhase::Active))
            squad_targets[o] = st.actors[o].target_slot;
    }

    int best_idx = -1;
    int best_score = -1000000;
    bool best_emergency_switch = false;
    bool best_clear = false;

    for (int i = 0; i < in.enemy_count; ++i) {
        const auto& e = in.enemies[i];
        // Don't waste rounds on ordinary enemies still deep behind wall/gate lips (WallMan & Bosses always valid)
        if (!e.is_boss && e.type != 0x08u && e.type != 0x16u &&
            (e.x < in.floor_x0 - 14 || e.x > in.floor_x1 + 14 || e.y < in.floor_y0 - 14 || e.y > in.floor_y1 + 14))
            continue;

        const s32 dx = e.x - ax, dy = e.y - ay;
        const s32 dist = std::max<s32>(1, s32(isqrt32(u64(s64(dx) * dx + s64(dy) * dy))));

        // Base proximity utility
        int sc = 620 - dist * 2;

        // Check TYPPILE obstacle line-of-sight: humans never fire blindly into a concrete pillar!
        const bool blocked_los = in.los_blocked(ax, ay, e.x, e.y);
        // Keep a blocked target as a flanking objective only when no shot is open.
        if (blocked_los && best_clear) continue;

        // Immediate self-defense reflex (exact Q8.8 closing rate!)
        const s32 closing_q8 = s32((s64(e.vx_q8) * (-dx) + s64(e.vy_q8) * (-dy)) / dist);
        bool urgent_for_me = false;
        if (dist < 76 && e.contact_lethal) {
            sc += (76 - dist) * 16 + std::max<s32>(0, closing_q8 >> 4) * 5;
            urgent_for_me = true;
        }

        // "Got Your Back!" bodyguard rescue + Blind-Spot / Six-O'Clock coverage!
        // Prioritize threats to THIS companion's own player first, while still helping the partner if close.
        bool urgent_for_human = false;
        for (int p = 0; p < 2; ++p) {
            if (!in.humans[p].alive) continue;
            const bool is_my_player = (p == guard_p);
            const auto& h = in.humans[p];
            const s32 hdx = e.x - h.x, hdy = e.y - h.y;
            const s32 hdist = std::max<s32>(1, e.player_dist[p]);
            const s32 rescue_r = is_my_player ? 82 : 56;
            if (e.intercept[p] && dist < 260 && !blocked_los) {
                sc += is_my_player ? e.intercept[p] : e.intercept[p] * 3 / 4;
                urgent_for_human = true;
            }
            if (hdist < rescue_r && dist < 245) {
                sc += (rescue_r - hdist) * (is_my_player ? 18 : 10);
                if (is_my_player) urgent_for_human = true;
            }
            // Blind-spot instinct: if our player is actively firing one way, cover threats sneaking behind their back!
            if (h.firing && hdist < 165 && dist < 250) {
                const s64 aim_dot = s64(hdx) * h.aim_cos_q15 + s64(hdy) * h.aim_sin_q15;
                if (aim_dot < 0) {
                    const int bonus = is_my_player ? 130 : 60;
                    sc += bonus + std::max<int>(0, (165 - int(hdist)) / 2);
                } else if (aim_dot > s64(hdist) * 31000 && !urgent_for_me && !urgent_for_human && !e.is_boss) {
                    sc -= 155; // let a human finish a covered lane
                }
            }
        }

        // Authoritative Smash TV threat priorities (ROBO.EQU):
        // Spinning Razor (0x1e), Mr. Shrapnel (0x10!), Exploding Cannonball (0x16), Jarvis Orb (0x04),
        // Tanks (0x0e / 0x11), Boss weakspots (Cobra Head 0x30 / Mutoid parts)
        if (e.type == 0x1eu) sc += 290;
        else if (e.type == 0x16u && dist < 130) sc += 210; // intercept exploding cannonballs!
        else if (e.type == 0x10u && dist < 165) sc += 175; // Mr. Shrapnel (TYPFAT)!
        else if (e.type == 0x04u && dist < 170) sc += 125; // Jarvis Orb (laser shooter)
        if (e.weakspot) sc += 140;                         // Cobra head / Mutoid weak parts

        sc += int(e.weight) * 95;
        if (e.is_boss) sc += 180;
        if (e.x < in.floor_x0 + 58 || e.x > in.floor_x1 - 58 || e.y < in.floor_y0 + 48) sc += 65;
        sc += e.cluster * 42;

        // Squad focus-fire discipline: spread fire across regular mobs (Hulks, Robots, Galagas, Snakes),
        // while converging decisively on high-HP Tanks (0x0e/0x11), Mr. Shrapnel (0x10), Razors (0x1e) & Bosses!
        const bool high_hp_focus = e.is_boss || e.type == 0x0eu || e.type == 0x11u ||
                                   e.type == 0x10u || e.type == 0x1eu || e.type == 0x16u;
        if (!high_hp_focus && dist > 64) {
            int squad_on_target = 0;
            for (int o = 0; o < kCompanionSlots; ++o) {
                if (squad_targets[o] == u16(e.obj_slot + 1)) ++squad_on_target;
            }
            // Split ordinary targets, but double up for imminent rescues.
            const int claim_cost = urgent_for_me || e.intercept[guard_p] ? 90 : 430;
            sc -= squad_on_target * claim_cost;
        }

        if (prefers_cluster) sc += e.cluster * 48;
        if (short_range_wpn && dist > int(w.range_max) + 36)
            sc -= (dist - int(w.range_max)) * 5;

        // Horde-sweep angular continuity: humans sweep smoothly across adjacent enemies in front of their
        // barrel rather than whipping 180 deg back and forth between distant grunts!
        if (!urgent_for_me && !urgent_for_human && !blocked_los) {
            const int ang_to = iatan2_q4(dy, dx);
            const int adiff = std::abs(angle_diff_q4(ang_to, int(a.aim_deg_q4)));
            if (adiff < 1440) sc += ((1440 - adiff) * 85) / 1440; // up to +85 along barrel arc
        }

        // Skill-shot collinearity check for piercing / beam / rocket weapons
        if (prefers_pierce && !blocked_los && dist < 250) {
            int lined = 0;
            for (int j = 0; j < in.enemy_count && lined < 3; ++j) {
                if (j == i) continue;
                const s32 jx = in.enemies[j].x - ax, jy = in.enemies[j].y - ay;
                const s64 dot = s64(dx) * jx + s64(dy) * jy;
                if (dot <= 0) continue;
                if (std::abs(s64(dx) * jy - s64(dy) * jx) < 16LL * dist) ++lined;
            }
            sc += lined * 88;
        }

        // Shoot the way out: while evading or breaking out, the enemies standing in the escape
        // heading are the ones worth killing first.
        if ((a.tactics_mode == 3u || a.tactics_mode == 4u) && dist < 96 && e.contact_lethal && !blocked_los) {
            const int esc = (int(a.steer_deg_q4) / 16) % 360;
            const s64 along = (s64(dx) * cos_q15(esc) + s64(dy) * sin_q15(esc)) / dist; // Q15 cosine to the heading
            if (along > 16384) sc += int(((along - 16384) * 170) >> 14);                 // up to +170 dead ahead
        }

        // Sticky target hysteresis so aim commits smoothly without flickering between equal enemies
        if (a.target_slot == u16(e.obj_slot + 1) && a.target_hold > 0) sc += 135;

        if ((!blocked_los && !best_clear) || sc > best_score) {
            best_clear = !blocked_los;
            best_score = sc;
            best_idx = i;
            best_emergency_switch = urgent_for_me || urgent_for_human || (e.type == 0x1eu) || (e.type == 0x16u);
        }
    }

    res.best_idx = best_idx;
    if (best_idx >= 0) {
        const auto& t = in.enemies[best_idx];
        const s32 tdx = t.x - wx, tdy = t.y - wy;
        res.urgent_enemy = (s64(tdx) * tdx + s64(tdy) * tdy < 76LL * 76LL);

        // Track target switch + subtle 2-3 frame human visual acquisition beat on far non-urgent switches
        if (a.target_slot != u16(t.obj_slot + 1)) {
            const int new_ang = iatan2_q4(t.y - ay, t.x - ax);
            const int swing = std::abs(angle_diff_q4(new_ang, int(a.aim_deg_q4)));
            a.target_slot = u16(t.obj_slot + 1);
            a.target_hold = 20;
            if (!best_emergency_switch && swing > 720)
                a.acquire_cd = (swing > 1600) ? 3u : 2u;
            else
                a.acquire_cd = 0u;
        } else {
            if (a.target_hold > 0) --a.target_hold;
            if (best_emergency_switch) a.acquire_cd = 0;
            else if (a.acquire_cd > 0) --a.acquire_cd;
        }

        // Exact Q8.8 2-pass iterative 360-deg velocity leading from true barrel-pivot height!
        s32 base_tx = t.x, base_ty = t.y;
        // For AoE Lobbers, bias aim gently toward the local cluster centroid around the primary target!
        if (w.kind == CompanionWeaponKind::Lobber && t.cluster > 0) {
            s64 csx = t.x * 2, csy = t.y * 2;
            int cn = 2;
            for (int j = 0; j < in.enemy_count; ++j) {
                if (j == best_idx) continue;
                const s32 jx = in.enemies[j].x - t.x, jy = in.enemies[j].y - t.y;
                if (std::abs(jx) <= 36 && std::abs(jy) <= 36 && jx * jx + jy * jy <= 36 * 36) {
                    csx += in.enemies[j].x; csy += in.enemies[j].y; ++cn;
                }
            }
            base_tx = s32(csx / cn);
            base_ty = s32(csy / cn);
        }

        const s32 vproj_q2 = std::max<s32>(12, s32(w.speed_qpx ? w.speed_qpx : 28)); // quarter-px/frame
        s32 lx = base_tx, ly = base_ty;
        if (w.kind == CompanionWeaponKind::Lobber) {
            // Exact parabolic flight time lead (75% damped so reversing targets aren't overshot)
            const int f = (std::max<int>(18, w.life) * 3) / 4;
            lx = clampi(base_tx + ((t.vx_q8 * f) >> 8), in.floor_x0 + 6, in.floor_x1 - 6);
            ly = clampi(base_ty + ((t.vy_q8 * f) >> 8), in.floor_y0 + 6, in.floor_y1 - 6);
        } else {
            for (int pass = 0; pass < 2; ++pass) {
                const s32 dx = lx - ax, dy = ly - ay;
                const s32 dist = s32(isqrt32(u64(s64(dx) * dx + s64(dy) * dy)));
                const int frames = clampi(int((dist * 4) / vproj_q2), 0, 20);
                lx = clampi(base_tx + ((t.vx_q8 * frames) >> 8), in.floor_x0 + 4, in.floor_x1 - 4);
                ly = clampi(base_ty + ((t.vy_q8 * frames) >> 8), in.floor_y0 + 4, in.floor_y1 - 4);
            }
        }
        res.has_target = true;
        res.aim_tx = lx;
        res.aim_ty = ly;
    } else {
        a.target_slot = 0;
        a.acquire_cd = 0;
    }

    // --------------------------------------------------- Human-Like S-Curve Thumbstick Aim Slew & Trigger Discipline
    if (res.has_target) {
        // Compute angle from true barrel pivot (eliminates vertical parallax miss!)
        a.target_deg_q4 = u16(iatan2_q4(res.aim_ty - ay, res.aim_tx - ax));
        const int diff = angle_diff_q4(int(a.target_deg_q4), int(a.aim_deg_q4));
        const int adiff = std::abs(diff);

        // Organic thumbstick S-curve: brisk swing when snapping far, fine smooth micro-tracking near lock
        const int max_turn = (w.torso_block == 4 || w.torso_block == 3) ? 350 : 460;
        const int prop_turn = std::max<int>(85, (adiff * 5) / 11);
        const int turn_q4 = std::min<int>(max_turn, prop_turn);
        if (adiff <= turn_q4) a.aim_deg_q4 = a.target_deg_q4;
        else a.aim_deg_q4 = u16((int(a.aim_deg_q4) + (diff > 0 ? turn_q4 : -turn_q4) + 5760) % 5760);

        // Barrel-accurate laser sightline cue for Sniper / Leon / Gaster Blaster
        if (w.beam_kind == 3 && (m.frame_number & 1u) == 0u) {
            const int bdeg = (int(a.aim_deg_q4) / 16) % 360;
            s32 bmx = ax, bmy = ay;
            companion_barrel_tip(m, slot, a, w, cos_q15(bdeg), sin_q15(bdeg), bmx, bmy);
            spawn_cmp_beam(st, 3, u8(slot), w.tint,
                           s16(bmx - in.tlx), s16(bmy - in.tly), s16(res.aim_tx - in.tlx), s16(res.aim_ty - in.tly), 2, 1);
        }

        // Trigger discipline: hold fire if LOS is blocked by a TYPPILE obstacle, during acquisition beat,
        // or if a short-range Flame/Shotgun target is way out of effective reach!
        const s32 rdx = res.aim_tx - ax, rdy = res.aim_ty - ay;
        const s64 rd2 = s64(rdx) * rdx + s64(rdy) * rdy;
        const auto& tgt = in.enemies[best_idx];
        const bool in_effective_reach = !short_range_wpn || tgt.is_boss || tgt.type == 0x1eu ||
                                        rd2 <= s64(w.range_max + 42) * (w.range_max + 42);
        const bool clear_shot = !in.los_blocked(ax, ay, res.aim_tx, res.aim_ty);
        const int fire_cone_q4 = short_range_wpn ? 360 : (w.kind == CompanionWeaponKind::Beam ? 190 : 250);

        if (clear_shot && in_effective_reach && a.acquire_cd == 0 && adiff <= fire_cone_q4) {
            if (a.burst_rem > 0) {
                if (a.burst_cd > 0) --a.burst_cd;
                if (a.burst_cd == 0) fire_companion_shot(m, st, slot, a, cfg, in, res.aim_tx, res.aim_ty, active_companions);
            } else if (a.fire_cd == 0) {
                fire_companion_shot(m, st, slot, a, cfg, in, res.aim_tx, res.aim_ty, active_companions);
            }
        }
    } else if (allow_idle_scan) {
        if (in.boss_phase_wait && in.has_dead_boss) {
            // Scarface transforming Face -> Skull: keep barrel locked on him without wasting shots!
            a.target_deg_q4 = u16(iatan2_q4(in.dead_boss_y - ay, in.dead_boss_x - ax));
            const int diff = angle_diff_q4(int(a.target_deg_q4), int(a.aim_deg_q4));
            const int turn_q4 = 240;
            if (std::abs(diff) <= turn_q4) a.aim_deg_q4 = a.target_deg_q4;
            else a.aim_deg_q4 = u16((int(a.aim_deg_q4) + (diff > 0 ? turn_q4 : -turn_q4) + 5760) % 5760);
        } else if (std::abs(a.vx_q8) + std::abs(a.vy_q8) > 52) {
            // Look naturally where we're walking when room is clear
            a.target_deg_q4 = u16(iatan2_q4(a.vy_q8, a.vx_q8));
            const int diff = angle_diff_q4(int(a.target_deg_q4), int(a.aim_deg_q4));
            const int turn_q4 = 185;
            if (std::abs(diff) <= turn_q4) a.aim_deg_q4 = a.target_deg_q4;
            else a.aim_deg_q4 = u16((int(a.aim_deg_q4) + (diff > 0 ? turn_q4 : -turn_q4) + 5760) % 5760);
        } else if (in.exit_arrow) {
            // Grouped cleanly in the center: calmly watch the human player (or exit arrow) while they leave
            const int watch_p = in.humans[guard_p].alive ? guard_p : (in.humans[0].alive ? 0 : (in.humans[1].alive ? 1 : -1));
            const s32 lx = (watch_p >= 0) ? in.humans[watch_p].x : in.exit_x;
            const s32 ly = (watch_p >= 0) ? in.humans[watch_p].y : in.exit_y;
            a.target_deg_q4 = u16(iatan2_q4(ly - ay, lx - ax));
            const int diff = angle_diff_q4(int(a.target_deg_q4), int(a.aim_deg_q4));
            const int turn_q4 = 140;
            if (std::abs(diff) <= turn_q4) a.aim_deg_q4 = a.target_deg_q4;
            else a.aim_deg_q4 = u16((int(a.aim_deg_q4) + (diff > 0 ? turn_q4 : -turn_q4) + 5760) % 5760);
        } else {
            // Staggered human perimeter-watch scanning: each companion watches a distinct gate/sector
            // and shifts gaze calmly every ~1.6 - 3.2s instead of staring dead-frozen!
            if (a.idle_glance_cd > 0) --a.idle_glance_cd;
            if (a.idle_glance_cd == 0) {
                a.idle_glance_cd = u8(88 + (next_rng(st) % 88));
                s32 look_x = (in.floor_x0 + in.floor_x1) / 2;
                s32 look_y = (in.floor_y0 + in.floor_y1) / 2;
                const u32 pick = next_rng(st) & 3u;
                if (in.open_gates & 4u) { look_x = in.gate_top_x; look_y = in.floor_y0; }
                else if (in.open_gates & 1u) { look_x = in.floor_x0; look_y = (in.floor_y0 + in.floor_y1) / 2; }
                else if (in.open_gates & 2u) { look_x = in.floor_x1; look_y = (in.floor_y0 + in.floor_y1) / 2; }
                else if (pick == 0u && in.humans[guard_p].alive) {
                    look_x = in.humans[guard_p].x; look_y = in.humans[guard_p].y;
                } else {
                    // Squad sector watch: slots 0..3 cover Top, Left, Right, Bottom approaches naturally
                    static constexpr int kWatchPts[4][2] = {{0, -1}, {-1, 0}, {1, 0}, {0, 1}};
                    const int wi = (slot + int(pick)) & 3;
                    look_x = (in.floor_x0 + in.floor_x1) / 2 + kWatchPts[wi][0] * 180;
                    look_y = (in.floor_y0 + in.floor_y1) / 2 + kWatchPts[wi][1] * 85;
                }
                a.idle_look_q4 = u16(iatan2_q4(look_y - ay, look_x - ax));
            }
            a.target_deg_q4 = a.idle_look_q4;
            const int diff = angle_diff_q4(int(a.target_deg_q4), int(a.aim_deg_q4));
            const int turn_q4 = 85;
            if (std::abs(diff) <= turn_q4) a.aim_deg_q4 = a.target_deg_q4;
            else a.aim_deg_q4 = u16((int(a.aim_deg_q4) + (diff > 0 ? turn_q4 : -turn_q4) + 5760) % 5760);
        }
    }
    // Gentle 7-degree octant deadband prevents rapid sprite flicker on diagonal seams while aim_deg_q4 stays pure 360-deg!
    a.aim_dir8 = q4_to_dir8_hyst(int(a.aim_deg_q4), a.aim_dir8, 112);
    return res;
}

// Compute a neat, symmetric center-arena rally formation slot for 1..2 companions.
void center_rally_slot_pos(const CompanionState& st, int slot, const ArenaIntel& in,
                           s32& out_x, s32& out_y) {
    int total = 0, rank = 0;
    for (int i = 0; i < kCompanionSlots; ++i) {
        if (!st.config[i].enabled || st.config[i].style == kCompanionHumanStyle) continue;   // players 3/4 keep no formation
        if (i == slot) rank = total;
        ++total;
    }
    const s32 mid_x = (in.floor_x0 + in.floor_x1) / 2;
    const s32 mid_y = (in.floor_y0 + in.floor_y1) / 2;
    s32 ox = 0, oy = 0;
    if (total <= 1) {
        ox = 0; oy = 0;
    } else if (total == 2) {
        static constexpr s32 kOx2[2] = {-32, 32};
        ox = kOx2[rank & 1];
        oy = 0;
    } else if (total == 3) {
        static constexpr s32 kOx3[3] = {-36, 0, 36};
        static constexpr s32 kOy3[3] = {14, -18, 14};
        ox = kOx3[rank % 3];
        oy = kOy3[rank % 3];
    } else {
        static constexpr s32 kOx4[4] = {-36, 36, -36, 36};
        static constexpr s32 kOy4[4] = {-18, -18, 18, 18};
        ox = kOx4[rank & 3];
        oy = kOy4[rank & 3];
    }
    const s32 safe_x0 = in.floor_x0 + 16, safe_x1 = in.floor_x1 - 16;
    const s32 safe_y0 = in.floor_y0 + 16, safe_y1 = in.floor_y1 - 16;
    out_x = clampi(mid_x + ox, safe_x0, safe_x1);
    out_y = clampi(mid_y + oy, safe_y0, safe_y1);
    in.clamp_out_of_pit(out_x, out_y, 12);
}

// ------------------------------------------------------------------ Deep Human-Like Tactical AI
// 24-direction (15-deg) context steering + true relative-velocity kinematic CPA projectile/charger weaving +
// 10x6 diffused safety/flow field + corridor reachability + anticipatory wall-slide + Mr. Shrapnel 8-spoke
// avoidance + 24-sector encirclement breakout + dodge-side commitment + smooth analog stick feathering.
void step_companion_ai(Machine& m, CompanionState& st, int slot, CompanionActor& a,
                       const CompanionSlotConfig& cfg, const ArenaIntel& in, int active_companions) {
    const CompanionWeaponSpec& w = companion_weapon(cfg.char_id);
    const s32 wx = a.wx_q8 >> 8;
    const s32 wy = a.wy_q8 >> 8;
    const s32 body_cy = wy - 8; // true fair-hitbox center for exact kinematic dodging!

    // --------------------------------------------------- 1 & 2. Target Selection, Barrel-Pivot Aim & Firing
    const AimResult aim = step_companion_aim_and_fire(m, st, slot, a, cfg, in, active_companions, true);
    const int best_idx = aim.best_idx;
    const bool has_target = aim.has_target;

    // --------------------------------------------------- 3. Precompute 24-Direction Kinematics & Probes Once
    constexpr s32 kMaxSpeedQ8 = 456; // ~1.78 px/frame (authentic Widescreen analog player pace)
    s32 cvx_q8[kSteerDirs], cvy_q8[kSteerDirs];
    s32 px_near[kSteerDirs], py_near[kSteerDirs];
    s32 px_mid[kSteerDirs],  py_mid[kSteerDirs];
    s32 px_far[kSteerDirs],  py_far[kSteerDirs];
    for (int d = 0; d < kSteerDirs; ++d) {
        const s64 c = kDir24Cos[d], s = kDir24Sin[d];
        cvx_q8[d]  = s32((c * kMaxSpeedQ8) / 32767);
        cvy_q8[d]  = s32((s * kMaxSpeedQ8) / 32767);
        // The body is clamped 4 px inside the floor edge. A heading into a wall it already touches
        // only produces the along-wall part of the motion, so the shot and contact predictions must
        // use that: scoring the phantom motion rewarded "dodging" into the wall and the companion
        // stood still against it until something reached it.
        if ((wx <= in.floor_x0 + 5 && cvx_q8[d] < 0) || (wx >= in.floor_x1 - 5 && cvx_q8[d] > 0)) cvx_q8[d] = 0;
        if ((wy <= in.floor_y0 + 5 && cvy_q8[d] < 0) || (wy >= in.floor_y1 - 5 && cvy_q8[d] > 0)) cvy_q8[d] = 0;
        px_near[d] = wx + s32((c * 20) / 32767);
        py_near[d] = wy + s32((s * 20) / 32767);
        px_mid[d]  = wx + s32((c * 38) / 32767);
        py_mid[d]  = wy + s32((s * 38) / 32767);
        px_far[d]  = wx + s32((c * 60) / 32767);
        py_far[d]  = wy + s32((s * 60) / 32767);
    }

    int danger[kSteerDirs]{};
    int interest[kSteerDirs]{};
    int standing_danger = 0;

    const int margin = 12;
    const s32 safe_x0 = in.floor_x0 + margin, safe_x1 = in.floor_x1 - margin;
    const s32 safe_y0 = in.floor_y0 + margin, safe_y1 = in.floor_y1 - margin;
    const bool enemies_present = in.enemy_count > 0;
    const s32 mid_x = (in.floor_x0 + in.floor_x1) / 2;
    const s32 mid_y = (in.floor_y0 + in.floor_y1) / 2;

    // 3a. Wall Anticipation, Smooth Perimeter Curve, Corner Trap & Open Spawn-Chute Avoidance
    const bool near_left = (wx < safe_x0 + 48), near_right = (wx > safe_x1 - 48);
    const bool near_top  = (wy < safe_y0 + 38), near_bot   = (wy > safe_y1 - 38);
    u32 wall_sectors = 0; // 24-bit mask of directions that run into a wall or the pit within 38 px
    for (int d = 0; d < kSteerDirs; ++d) {
        const s32 x1 = px_near[d], y1 = py_near[d];
        const s32 x2 = px_mid[d],  y2 = py_mid[d];
        const s32 x3 = px_far[d],  y3 = py_far[d];

        // A probe only counts as "into the wall" when it lies further out than the body already is.
        // Inside the 12 px margin every direction along the wall used to cost the same as walking
        // into it, so the only free moves pointed back at the crowd.
        const auto outward = [&](s32 x, s32 y) {
            return (x < safe_x0 && x < wx) || (x > safe_x1 && x > wx) || (y < safe_y0 && y < wy) || (y > safe_y1 && y > wy);
        };
        if (outward(x1, y1)) { danger[d] += 760; wall_sectors |= 1u << d; }
        else if (outward(x2, y2)) { danger[d] += 210; wall_sectors |= 1u << d; }
        else if (outward(x3, y3)) danger[d] += 75;

        // Circuit 2 bottomless pit avoidance (matches retail STOPME / STX exact pit lips!)
        if (in.has_pit) {
            if (in.in_pit(x1, y1, 8)) { danger[d] += 920; wall_sectors |= 1u << d; }
            else if (in.in_pit(x2, y2, 6)) { danger[d] += 300; wall_sectors |= 1u << d; }
            else if (in.in_pit(x3, y3, 4)) danger[d] += 95;
        }

        if (enemies_present) {
            const int near_w = (x3 < safe_x0 + 38 || x3 > safe_x1 - 38) ? 1 : 0;
            const int near_h = (y3 < safe_y0 + 32 || y3 > safe_y1 - 32) ? 1 : 0;
            if (near_w && near_h) danger[d] += 410;
            // Diffused 10x6 spatial flow field lookahead: naturally curves into open lanes!
            danger[d] += (in.sample_threat(clampi(x2, safe_x0, safe_x1), clampi(y2, safe_y0, safe_y1)) * 3 +
                          in.sample_threat(clampi(x3, safe_x0, safe_x1), clampi(y3, safe_y0, safe_y1)) * 2) / 2;
        }

        // Active enemy spawn gate mouth avoidance (step clear BEFORE waves spill out!)
        if ((in.open_gates & 1u) && x2 < safe_x0 + 44 && std::abs(y2 - mid_y) < 44) danger[d] += 360;
        if ((in.open_gates & 2u) && x2 > safe_x1 - 44 && std::abs(y2 - mid_y) < 44) danger[d] += 360;
        if ((in.open_gates & 4u) && y2 < safe_y0 + 40 && std::abs(x2 - in.gate_top_x) < 52) danger[d] += 360;

        // Anticipatory wall-slide: when approaching a wall in combat, reward smooth tangential glide
        // in the companion's kite direction so they bend organically around the arena like a pro!
        if (enemies_present && (near_left || near_right || near_top || near_bot)) {
            const s32 rx = wx - mid_x, ry = wy - mid_y;
            const s32 tang_x = a.strafe_sign ? -ry : ry;
            const s32 tang_y = a.strafe_sign ? rx : -rx;
            if (s64(kDir24Cos[d]) * tang_x + s64(kDir24Sin[d]) * tang_y > 0) interest[d] += 65;
        }
    }

    // 3b. True Relative-Velocity Kinematic Swept Projectile Weaving (Cannonballs, Orb Lasers, Cobra Flame, Exp CBalls!)
    bool bullet_emergency = false;
    for (int i = 0; i < in.shot_count; ++i) {
        const auto& s = in.shots[i];
        const s32 rx = wx - s.x, ry = body_cy - s.y;
        const s32 max_rng = (s.kind == 1u) ? 230 : 185; // wider anticipation for fast Orb/Mutoid lasers!
        if (std::abs(rx) > max_rng || std::abs(ry) > max_rng) continue;
        const s64 d2 = s64(rx) * rx + s64(ry) * ry;
        if (d2 > s64(max_rng) * max_rng) continue;

        const s32 rx_q8 = rx << 8, ry_q8 = ry << 8;
        const s64 sv2 = s64(s.vx_q8) * s.vx_q8 + s64(s.vy_q8) * s.vy_q8;
        const int horizon_q2 = (s.kind == 1u) ? 112 : 104; // 28 or 26 frames at 0.25-frame precision
        const int t_stand_q2 = (sv2 > 16)
                                   ? clampi(int(((s64(rx_q8) * s.vx_q8 + s64(ry_q8) * s.vy_q8) * 4) / sv2), 0, horizon_q2)
                                   : 0;
        const s64 smx_q8 = rx_q8 - (s64(s.vx_q8) * t_stand_q2) / 4;
        const s64 smy_q8 = ry_q8 - (s64(s.vy_q8) * t_stand_q2) / 4;
        const s64 smiss_d2 = (smx_q8 * smx_q8 + smy_q8 * smy_q8) >> 16;
        const int threat_r = (s.kind == 1u) ? 34 : (s.kind == 2u) ? 36 : 30;
        // A shot can miss a stationary bot and still cross its escape route.
        // Cull only beyond the distance we could travel during this forecast.
        const int reach = threat_r + (kMaxSpeedQ8 * horizon_q2 + 1023) / 1024;
        if (smiss_d2 >= s64(reach) * reach) continue;
        const bool threatens_standing = smiss_d2 < s64(threat_r) * threat_r;

        const int miss_d = int(isqrt32(u64(smiss_d2)));
        if (threatens_standing) {
            standing_danger += (threat_r + 2 - miss_d) * ((s.kind == 1u || s.kind == 2u) ? 38 : 34);
            if (t_stand_q2 <= 72) bullet_emergency = true;
        }

        const int safe_clear = (s.kind == 1u || s.kind == 2u) ? 28 : 24;
        for (int d = 0; d < kSteerDirs; ++d) {
            // Exact relative motion: bullet velocity minus companion dodge velocity along direction d!
            const s32 rvx = s.vx_q8 - cvx_q8[d];
            const s32 rvy = s.vy_q8 - cvy_q8[d];
            const s64 rv2 = s64(rvx) * rvx + s64(rvy) * rvy;
            const int t_q2 = (rv2 > 16)
                                 ? clampi(int(((s64(rx_q8) * rvx + s64(ry_q8) * rvy) * 4) / rv2), 0, horizon_q2)
                                 : 0;
            const s64 mx_q8 = rx_q8 - (s64(rvx) * t_q2) / 4;
            const s64 my_q8 = ry_q8 - (s64(rvy) * t_q2) / 4;
            const s64 nd2 = (mx_q8 * mx_q8 + my_q8 * my_q8) >> 16;

            // Also verify immediate 4-frame step so we never step right into an adjacent bullet
            const s64 m4x_q8 = rx_q8 - s64(rvx) * 4;
            const s64 m4y_q8 = ry_q8 - s64(rvy) * 4;
            const s64 nd4_sq = (m4x_q8 * m4x_q8 + m4y_q8 * m4y_q8) >> 16;

            if (nd2 < s64(safe_clear) * safe_clear) {
                const int nd = int(isqrt32(u64(nd2)));
                // Preserve a close escape lane over a comfortable distant one.
                danger[d] += (safe_clear + 2 - nd) * 50;
                if (nd < 14 && t_q2 <= 48) danger[d] += (14 - nd) * 100;
            } else if (nd4_sq < 18LL * 18LL && nd4_sq < smiss_d2) {
                const int nd4 = int(isqrt32(u64(nd4_sq)));
                danger[d] += (20 - nd4) * 38;
            } else if (threatens_standing && nd2 >= s64(miss_d + 7) * (miss_d + 7)) {
                const int nd = int(isqrt32(u64(nd2)));
                interest[d] += std::min<int>(360, 240 + (nd - miss_d) * 5);
            }
        }
    }

    // 3c. Enemy Proximity, Early Backpedal-Kite Cushion, Mr. Shrapnel (0x10) 8-Way Blast Spokes, Fast Chargers & 24-Sector Pinch Breakout
    s32 reachable_x[kSteerDirs], reachable_y[kSteerDirs];
    for (int d = 0; d < kSteerDirs; ++d) {
        reachable_x[d] = clampi(px_near[d], in.floor_x0 + 4, in.floor_x1 - 4);
        reachable_y[d] = clampi(py_near[d], in.floor_y0 + 4, in.floor_y1 - 4);
    }
    u32 blocked_sectors = 0; // 24-bit mask of pinched directions
    int close_enemies = 0;
    bool kiting_pressure = false;
    for (int i = 0; i < in.enemy_count; ++i) {
        const auto& e = in.enemies[i];
        if (!e.contact_lethal) continue;
        const s32 ex = e.x, ey = e.y;
        const s32 dx = wx - ex, dy = wy - ey;
        const bool is_shrapnel = (e.type == 0x10u); // FIXED: TYPFAT = 0x10!
        const bool is_razor = (e.type == 0x1eu);
        const bool is_orb = (e.type == 0x04u);
        const bool is_snake = (e.type == 0x12u);
        const s32 danger_r = e.is_boss ? 94 : is_shrapnel ? 92 : is_razor ? 78 : is_orb ? 68 : (int(e.radius) + 46);
        const s32 cull_r = std::max<s32>(danger_r + 44, 112);
        if (std::abs(dx) > cull_r || std::abs(dy) > cull_r) continue;
        const s64 d2 = s64(dx) * dx + s64(dy) * dy;
        if (d2 > s64(cull_r) * cull_r) continue;

        const s32 dist = std::max<s32>(1, s32(isqrt32(u64(d2))));
        // Early proactive human kite instinct: when a melee threat closes within ~96px, begin smoothly
        // backpedaling/arcing sideways BEFORE it crowds our personal space!
        const s32 closing_q8 = s32((s64(e.vx_q8) * dx + s64(e.vy_q8) * dy) / dist);
        if (dist < 96 && (closing_q8 > 48 || dist < 68)) {
            kiting_pressure = true;
            // Desired smooth curved backpedal vector: away from threat + orbital strafe bias
            const s32 away_x = dx * 3 + (a.strafe_sign ? -dy * 2 : dy * 2);
            const s32 away_y = dy * 3 + (a.strafe_sign ? dx * 2 : -dx * 2);
            const s32 alen = std::max<s32>(1, s32(isqrt32(u64(s64(away_x) * away_x + s64(away_y) * away_y))));
            const int kw = (96 - int(dist)) * 2;
            for (int d = 0; d < kSteerDirs; ++d) {
                const s64 dot = (s64(kDir24Cos[d]) * away_x + s64(kDir24Sin[d]) * away_y) / alen;
                if (dot > 8000) interest[d] += int((dot * kw) >> 15);
            }
        }
        const int lead_f = is_razor ? 11 : (is_snake ? 9 : 8);
        const s32 pred_ex = ex + ((e.vx_q8 * lead_f) >> 8);
        const s32 pred_ey = ey + ((e.vy_q8 * lead_f) >> 8);
        if (dist < danger_r) {
            const int sev = (danger_r - dist) * (e.is_boss ? 19 : is_shrapnel ? 18 : is_razor ? 22 : 12);
            standing_danger += sev;
            ++close_enemies;
            // Mark 5 adjacent 15-deg sectors (+/-30 deg) toward this close enemy as pinched
            const int ed = (((iatan2_q4(ey - wy, ex - wx) + 120) / 240) % kSteerDirs + kSteerDirs) % kSteerDirs;
            for (int off = -2; off <= 2; ++off)
                blocked_sectors |= (1u << ((ed + off + kSteerDirs) % kSteerDirs));
        }

        // Corridor lookahead: the near probe sees 20 px, so a companion fleeing one grunt ran straight
        // into the next group (two thirds of grunt deaths moved toward their killer). Every enemy
        // standing in the lane 14..96 px ahead of a heading now costs that heading, nearer and
        // more central enemies the most.
        {
            const s32 lane_ex = ex + ((e.vx_q8 * 14) >> 8) - wx, lane_ey = ey + ((e.vy_q8 * 14) >> 8) - wy;
            const s32 lane_w = s32(e.radius) + 16;
            const int lane_k = (e.is_boss || is_razor || is_shrapnel) ? 6 : 3;
            for (int d = 0; d < kSteerDirs; ++d) {
                const s32 along = s32((s64(kDir24Cos[d]) * lane_ex + s64(kDir24Sin[d]) * lane_ey) >> 15);
                if (along < 14 || along > 96) continue;
                const s32 perp = std::abs(s32((s64(kDir24Cos[d]) * lane_ey - s64(kDir24Sin[d]) * lane_ex) >> 15));
                if (perp >= lane_w) continue;
                danger[d] += int((96 - along) * (lane_w - perp) * lane_k / lane_w);
            }
        }

        const s64 ev2 = s64(e.vx_q8) * e.vx_q8 + s64(e.vy_q8) * e.vy_q8;
        const bool fast_charger = (e.is_boss || is_razor || is_snake || is_orb) && ev2 >= 240LL * 240LL;
        const s32 danger_r2 = danger_r * danger_r;
        const s32 rx_q8 = dx << 8, ry_q8 = dy << 8;

        for (int d = 0; d < kSteerDirs; ++d) {
            // A route beyond the floor edge can't give us clearance.
            const s32 nx = reachable_x[d], ny = reachable_y[d];
            const s32 ndx = nx - pred_ex, ndy = ny - pred_ey;
            const s64 nd2 = s64(ndx) * ndx + s64(ndy) * ndy;
            if (nd2 < danger_r2) {
                const s32 nd = s32(isqrt32(u64(nd2)));
                if (nd < 24) danger[d] += (24 - nd) * 60;
                danger[d] += (danger_r - nd) * (e.is_boss ? 25 : is_shrapnel ? 23 : is_razor ? 28 : 16);
            }
            // Mr. Shrapnel 8-way radial blast spoke awareness (nudge smoothly into the safe angular gaps!)
            if (is_shrapnel && dist < 112) {
                const s32 sdx = std::abs(nx - ex), sdy = std::abs(ny - ey);
                if (sdx < 11 || sdy < 11 || std::abs(sdx - sdy) < 12) danger[d] += 95;
            }
            // Exact relative-velocity CPA avoidance for fast chargers (Razors, Bosses, Snakes, Orbs)
            if (fast_charger) {
                const s32 rvx = e.vx_q8 - cvx_q8[d];
                const s32 rvy = e.vy_q8 - cvy_q8[d];
                const s64 rv2 = s64(rvx) * rvx + s64(rvy) * rvy;
                const int t_q2 = (rv2 > 16)
                                     ? clampi(int(((s64(rx_q8) * rvx + s64(ry_q8) * rvy) * 4) / rv2), 0, 56)
                                     : 0;
                const s64 cmx_q8 = rx_q8 - (s64(rvx) * t_q2) / 4;
                const s64 cmy_q8 = ry_q8 - (s64(rvy) * t_q2) / 4;
                const s64 cd2 = (cmx_q8 * cmx_q8 + cmy_q8 * cmy_q8) >> 16;
                const int rush_clear = e.is_boss ? 52 : is_razor ? 42 : 34;
                if (cd2 < s64(rush_clear) * rush_clear) {
                    const int cd = int(isqrt32(u64(cd2)));
                    danger[d] += (rush_clear - cd) * (is_razor ? 24 : 18);
                }
            }
        }
    }

    // 24-Sector Encirclement / Pinch Breakout: slice cleanly through the widest open gap BEFORE the ring closes!
    bool breakout_active = false;
    // A wall is not a gap: the widest "open" arc of a companion pinned against a wall used to be the
    // wall itself, so breakout drove into it and held still (79% of breakout deaths were at a wall).
    const u32 pinch_sectors = blocked_sectors | wall_sectors;
    if (close_enemies >= 3 && blocked_sectors != 0u && pinch_sectors != ((1u << kSteerDirs) - 1u)) {
        int best_gap_center = -1, best_gap_len = 0;
        for (int d = 0; d < kSteerDirs; ++d) {
            if (pinch_sectors & (1u << d)) continue;
            int len = 0;
            while (len < kSteerDirs && !(pinch_sectors & (1u << ((d + len) % kSteerDirs)))) ++len;
            if (len > best_gap_len) {
                best_gap_len = len;
                best_gap_center = (d + len / 2) % kSteerDirs;
            }
        }
        if (best_gap_center >= 0 && best_gap_len >= 3) {
            breakout_active = true;
            interest[best_gap_center] += 480;
            interest[(best_gap_center + 1) % kSteerDirs] += 360;
            interest[(best_gap_center + kSteerDirs - 1) % kSteerDirs] += 360;
            interest[(best_gap_center + 2) % kSteerDirs] += 200;
            interest[(best_gap_center + kSteerDirs - 2) % kSteerDirs] += 200;
        }
    }

    // 3d. Floor Mine Hard Avoidance (unkillable — glide cleanly around!) + TYPPILE Obstacle Steering
    for (int i = 0; i < in.mine_count; ++i) {
        const s32 mx = in.mines[i].x, my = in.mines[i].y;
        const s32 dx = wx - mx, dy = wy - my;
        if (std::abs(dx) > 54 || std::abs(dy) > 54) continue;
        const s64 d2 = s64(dx) * dx + s64(dy) * dy;
        if (d2 > 54LL * 54LL) continue;
        const s32 dist = s32(isqrt32(u64(d2)));
        if (dist < 28) standing_danger += (30 - dist) * 30;
        for (int d = 0; d < kSteerDirs; ++d) {
            const s32 ndx = px_near[d] - mx, ndy = py_near[d] - my;
            const s64 nd2 = s64(ndx) * ndx + s64(ndy) * ndy;
            if (nd2 < 32LL * 32LL) {
                const s32 nd = s32(isqrt32(u64(nd2)));
                danger[d] += (34 - nd) * 36;
            }
        }
    }
    for (int i = 0; i < in.pile_count; ++i) {
        const auto& b = in.piles[i];
        const s32 cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2;
        if (std::abs(wx - cx) > 64 || std::abs(wy - cy) > 64) continue;
        for (int d = 0; d < kSteerDirs; ++d) {
            if (px_near[d] >= b.x0 - 10 && px_near[d] <= b.x1 + 10 &&
                py_near[d] >= b.y0 - 8  && py_near[d] <= b.y1 + 12)
                danger[d] += 260;
        }
    }

    // 3e. Squad Separation + Human Running-Lane Respect + Pickup Keep-Clear Halo
    for (int j = 0; j < kCompanionSlots; ++j) {
        if (j == slot || st.actors[j].state != u8(CompanionPhase::Active)) continue;
        const s32 ox = st.actors[j].wx_q8 >> 8, oy = st.actors[j].wy_q8 >> 8;
        const s32 dx = wx - ox, dy = wy - oy;
        if (std::abs(dx) > 46 || std::abs(dy) > 46 || dx * dx + dy * dy > 46 * 46) continue;
        for (int d = 0; d < kSteerDirs; ++d) {
            const s32 ndx = px_near[d] - ox, ndy = py_near[d] - oy;
            const s64 nd2 = s64(ndx) * ndx + s64(ndy) * ndy;
            if (nd2 < 32LL * 32LL) {
                const s32 nd = s32(isqrt32(u64(nd2)));
                danger[d] += (34 - nd) * 9;
            }
        }
    }
    for (int p = 0; p < 2; ++p) {
        if (!in.humans[p].alive) continue;
        const auto& h = in.humans[p];
        const s32 dx = wx - h.x, dy = wy - h.y;
        // Personal breathing room around the human
        if (std::abs(dx) < 34 && std::abs(dy) < 34 && dx * dx + dy * dy < 34 * 34) {
            for (int d = 0; d < kSteerDirs; ++d) {
                const s32 ndx = px_near[d] - h.x, ndy = py_near[d] - h.y;
                const s64 nd2 = s64(ndx) * ndx + s64(ndy) * ndy;
                if (nd2 < 28LL * 28LL) {
                    const s32 nd = s32(isqrt32(u64(nd2)));
                    danger[d] += (30 - nd) * 11;
                }
            }
        }
        // Respect human's forward running lane so companions NEVER body-block your sprint!
        if (!in.exit_arrow && (std::abs(h.vx_q8) + std::abs(h.vy_q8) > 90)) {
            const s32 ahead_x = h.x + ((h.vx_q8 * 14) >> 8);
            const s32 ahead_y = h.y + ((h.vy_q8 * 14) >> 8);
            if (std::abs(wx - ahead_x) < 44 && std::abs(wy - ahead_y) < 44) {
                for (int d = 0; d < kSteerDirs; ++d) {
                    const s32 adx = px_near[d] - ahead_x, ady = py_near[d] - ahead_y;
                    if (adx * adx + ady * ady < 26 * 26) danger[d] += 85;
                }
            }
        }
    }
    if (!bullet_emergency && standing_danger < 350 && !(in.exit_arrow && !enemies_present)) {
        const s32 p_rad = enemies_present ? 28 : 34;
        const int p_wt = enemies_present ? 55 : 85;
        for (int i = 0; i < in.pickup_count; ++i) {
            const s32 dx = wx - in.pickups[i].x, dy = wy - in.pickups[i].y;
            if (std::abs(dx) < p_rad && std::abs(dy) < p_rad && dx * dx + dy * dy < p_rad * p_rad) {
                for (int d = 0; d < kSteerDirs; ++d) {
                    if (s64(kDir24Cos[d]) * dx + s64(kDir24Sin[d]) * dy > 0) interest[d] += p_wt;
                }
            }
        }
    }

    // --------------------------------------------------- 4. Emergent Tactical Intent & Corridor-Aware Pocket Selection
    s32 goal_x = wx, goal_y = wy;
    bool has_goal = false;
    const s32 mid_range = (s32(w.range_min) + s32(w.range_max)) / 2;

    if (breakout_active) {
        a.tactics_mode = 4u; // Breakout
    } else if (standing_danger >= 480 || bullet_emergency) {
        a.tactics_mode = 3u; // Evade / Weave
        // Dynamically pick the safest reachable open cell (penalizing cells blocked by enemy walls!)
        int best_cell_score = -1000000;
        for (int gy = 0; gy < ArenaIntel::kGridH; ++gy) {
            for (int gx = 0; gx < ArenaIntel::kGridW; ++gx) {
                const s32 cx = in.cell_center_x(gx), cy = in.cell_center_y(gy);
                if (in.in_pit(cx, cy, 8)) continue;
                const int thr = in.cell_threat[gy * ArenaIntel::kGridW + gx];
                const int pthr = in.path_threat(wx, wy, cx, cy);
                const int sc = 500 - thr * 4 - pthr * 2;
                if (sc > best_cell_score) { best_cell_score = sc; goal_x = cx; goal_y = cy; has_goal = true; }
            }
        }
    } else if (in.exit_arrow && in.enemy_count == 0) {
        a.tactics_mode = 5u; // Room-Clear Hold (stay right where we are in the cleared room!)
        // Round cleared: stay put on the safe arena floor (never chase the player into the exit door).
        // Only nudge gently if currently standing right on the wall lip or in a Circuit 2 pit.
        const s32 inner_x0 = in.floor_x0 + 18, inner_x1 = in.floor_x1 - 18;
        const s32 inner_y0 = in.floor_y0 + 14, inner_y1 = in.floor_y1 - 14;
        goal_x = clampi(wx, inner_x0, inner_x1);
        goal_y = clampi(wy, inner_y0, inner_y1);
        in.clamp_out_of_pit(goal_x, goal_y, 12);
        has_goal = true;
    } else if ((in.boss_dying || in.boss_phase_wait) && in.enemy_count == 0) {
        a.tactics_mode = 0u; // Boss Victory Watch / Phase-Transition Safe Stand-Off
        const s32 bx = in.has_dead_boss ? in.dead_boss_x : mid_x;
        const s32 by = in.has_dead_boss ? in.dead_boss_y : mid_y;
        static constexpr int kViewDeg[4] = {155, 25, 205, 335};
        const int ang = kViewDeg[slot & 3];
        const s32 rad_x = 128, rad_y = 76;
        goal_x = clampi(bx + s32(s64(cos_q15(ang)) * rad_x / 32767), safe_x0 + 16, safe_x1 - 16);
        goal_y = clampi(by + s32(s64(sin_q15(ang)) * rad_y / 32767), safe_y0 + 14, safe_y1 - 14);
        in.clamp_out_of_pit(goal_x, goal_y, 10);
        has_goal = true;
    } else if (enemies_present) {
        const bool obstructed = has_target && in.los_blocked(wx, wy - 20, aim.aim_tx, aim.aim_ty);
        const s32 cur_anchor_x = (a.anchor_x > 0) ? (in.tlx + s32(a.anchor_x)) : wx;
        const s32 cur_anchor_y = (a.anchor_y > 0) ? (in.tly + s32(a.anchor_y)) : wy;
        const bool anchor_hot = !a.anchor_x || in.sample_threat(cur_anchor_x, cur_anchor_y) > 95;
        if (a.decision_cd > 0) --a.decision_cd;
        const bool need_angle = obstructed && a.decision_cd > 12 &&
            in.los_blocked(cur_anchor_x, cur_anchor_y - 20, aim.aim_tx, aim.aim_ty);
        if (a.decision_cd == 0 || anchor_hot || need_angle) {
            a.decision_cd = u8(44 + (next_rng(st) % 44));
            if (obstructed) a.decision_cd = 12;
            if (near_left || near_right || near_top || near_bot || (next_rng(st) & 3u) == 0u)
                a.strafe_sign ^= 1;

            int best_p = -1000000;
            s32 px = wx, py = wy;
            for (int gy = 0; gy < ArenaIntel::kGridH; ++gy) {
                for (int gx = 0; gx < ArenaIntel::kGridW; ++gx) {
                    const s32 cx = in.cell_center_x(gx), cy = in.cell_center_y(gy);
                    if (in.in_pit(cx, cy, 8)) continue;
                    const int thr = in.cell_threat[gy * ArenaIntel::kGridW + gx];
                    const int pthr = in.path_threat(wx, wy, cx, cy);
                    // Pick a firing position for this companion's target and weapon.
                    const s32 edx = cx - (has_target ? aim.aim_tx : in.enemy_cx);
                    const s32 edy = cy - 20 - (has_target ? aim.aim_ty : in.enemy_cy);
                    const s32 edist = s32(isqrt32(u64(s64(edx) * edx + s64(edy) * edy)));
                    int sc = 260 - std::abs(edist - mid_range) * 2 - thr * 4 - pthr * 2;
                    if (obstructed && !in.los_blocked(cx, cy - 20, aim.aim_tx, aim.aim_ty))
                        sc += 340;
                    // Leave both humans room without imposing a maximum distance.
                    for (const auto& h : in.humans) {
                        if (!h.alive) continue;
                        const s32 dx = cx - h.x, dy = cy - h.y;
                        const int dist = int(isqrt32(u64(s64(dx) * dx + s64(dy) * dy)));
                        sc -= std::max(0, 112 - dist) * 4;
                    }
                    const s32 dmx = cx - wx, dmy = cy - wy;
                    sc -= int(isqrt32(u64(s64(dmx) * dmx + s64(dmy) * dmy))) / 5;
                    for (int o = 0; o < kCompanionSlots; ++o) {
                        if (o == slot || !st.config[o].enabled || st.actors[o].state != u8(CompanionPhase::Active)) continue;
                        const s32 odx = cx - (st.actors[o].wx_q8 >> 8), ody = cy - (st.actors[o].wy_q8 >> 8);
                        if (odx * odx + ody * ody < 84 * 84) sc -= 80;
                        const auto& mate = st.actors[o];
                        if (mate.anchor_x && std::abs(cx - in.tlx - mate.anchor_x) < 72 &&
                            std::abs(cy - in.tly - mate.anchor_y) < 52) sc -= 145;
                    }
                    sc += int(next_rng(st) % 33u) - 16;
                    if (sc > best_p) { best_p = sc; px = cx; py = cy; }
                }
            }
            a.anchor_x = s16(clampi(px - in.tlx, 56, 480));
            a.anchor_y = s16(clampi(py - in.tly, 56, 200));
        }

        const s32 roam_x = clampi(in.tlx + s32(a.anchor_x), safe_x0, safe_x1);
        const s32 roam_y = clampi(in.tly + s32(a.anchor_y), safe_y0, safe_y1);

        const bool target_is_heavy = (best_idx >= 0) &&
            (in.enemies[best_idx].is_boss || in.enemies[best_idx].type == 0x10u ||
             in.enemies[best_idx].type == 0x0eu || in.enemies[best_idx].type == 0x11u);

        a.tactics_mode = obstructed ? 2u : 1u;
        goal_x = roam_x;
        goal_y = roam_y;
        if (target_is_heavy && !obstructed) {
            const auto& t = in.enemies[best_idx];
            s32 rx = wx - t.x, ry = wy - t.y;
            const s32 rlen = std::max<s32>(1, s32(isqrt32(u64(s64(rx) * rx + s64(ry) * ry))));
            const s32 stand = std::max<s32>(mid_range, t.is_boss ? 132 : (t.type == 0x10u ? 118 : 108));
            const s32 orbit = a.strafe_sign ? 46 : -46;
            const s32 hx = clampi(t.x + s32(s64(rx) * stand / rlen) + s32(s64(-ry) * orbit / rlen), safe_x0, safe_x1);
            const s32 hy = clampi(t.y + s32(s64(ry) * stand / rlen) + s32(s64(rx) * orbit / rlen), safe_y0, safe_y1);
            goal_x = (hx * 2 + roam_x) / 3;
            goal_y = (hy * 2 + roam_y) / 3;
        }
        in.clamp_out_of_pit(goal_x, goal_y, 10);
        has_goal = true;
    } else {
        // Spread out between waves. Re-evaluate as soon as combat resumes.
        a.tactics_mode = 0;
        a.decision_cd = 0;
        const s32 side = (slot & 1) ? 1 : -1;
        const s32 row = (slot & 2) ? -1 : 1;
        goal_x = clampi(mid_x + side * (slot < 2 ? 124 : 68), safe_x0, safe_x1);
        goal_y = clampi(mid_y + row * 40, safe_y0, safe_y1);
        in.clamp_out_of_pit(goal_x, goal_y, 10);
        has_goal = true;
    }

    // Project tactical goal onto the 24 candidate directions
    s32 goal_dist = 0;
    if (has_goal) {
        const s32 gx = goal_x - wx, gy = goal_y - wy;
        goal_dist = s32(isqrt32(u64(s64(gx) * gx + s64(gy) * gy)));
        const s32 arrive_r = (in.exit_arrow && !enemies_present) ? 8 : (enemies_present ? 18 : 26);
        if (goal_dist > arrive_r) {
            const int goal_wt = (in.exit_arrow && !enemies_present) ? 340 : 275;
            for (int d = 0; d < kSteerDirs; ++d) {
                const s32 dot_q8 = s32(((s64(kDir24Cos[d]) * gx + s64(kDir24Sin[d]) * gy) >> 7) / std::max<s32>(1, goal_dist));
                if (dot_q8 > 0) interest[d] += (dot_q8 * goal_wt) >> 8;
            }
        }
    }

    // Dodge-side & temporal momentum continuity: completely eliminates left-right-left saddle oscillation!
    const bool high_urgency = bullet_emergency || breakout_active || standing_danger >= 480;
    if (a.dodge_commit > 0) {
        --a.dodge_commit;
        const int commit_c = cos_q15((int(a.steer_deg_q4) / 16) % 360);
        const int commit_s = sin_q15((int(a.steer_deg_q4) / 16) % 360);
        for (int d = 0; d < kSteerDirs; ++d) {
            const s64 dot = (s64(kDir24Cos[d]) * commit_c + s64(kDir24Sin[d]) * commit_s) >> 15;
            if (dot > 18000) interest[d] += int((dot * 135) >> 15);
        }
    }
    const s32 cur_spd = s32(isqrt32(u64(s64(a.vx_q8) * a.vx_q8 + s64(a.vy_q8) * a.vy_q8)));
    if (cur_spd > 44) {
        const int mom_weight = high_urgency ? 55 : 175;
        for (int d = 0; d < kSteerDirs; ++d) {
            const s32 dot_q8 = s32(((s64(kDir24Cos[d]) * a.vx_q8 + s64(kDir24Sin[d]) * a.vy_q8) >> 7) / std::max<s32>(1, cur_spd));
            if (dot_q8 > 110) interest[d] += (dot_q8 * mom_weight) >> 8;
        }
    }

    // --------------------------------------------------- 5. Continuous 360-Deg Analog Vector Synthesis & Stick Feathering
    // Subtle CW/CCW symmetry breaker when two opposite dodge corridors tie identically
    if (enemies_present || bullet_emergency) {
        const s32 rx = wx - mid_x, ry = wy - mid_y;
        const s32 tx = a.strafe_sign ? -ry : ry;
        const s32 ty = a.strafe_sign ? rx : -rx;
        for (int d = 0; d < kSteerDirs; ++d) {
            if (s64(kDir24Cos[d]) * tx + s64(kDir24Sin[d]) * ty > 0) interest[d] += 10;
        }
    }

    int best_dir = -1;
    int best_net = -1000000;
    for (int d = 0; d < kSteerDirs; ++d) {
        if (!cvx_q8[d] && !cvy_q8[d]) continue;
        const int net = interest[d] - danger[d];
        if (net > best_net) { best_net = net; best_dir = d; }
    }

    // Calm planted stance when safe & near pocket (zero idle jiggling, crisp composed firing stance!)
    const bool calm_idle = !enemies_present && !in.exit_arrow && !bullet_emergency && standing_danger < 75 && goal_dist <= 28;
    const bool calm_escort = !enemies_present && in.exit_arrow && !bullet_emergency && standing_danger < 75 && goal_dist <= 10;
    const bool combat_plant = enemies_present && !high_urgency && !kiting_pressure && standing_danger < 95 && goal_dist <= 22 && has_target;

    s32 want_vx = 0, want_vy = 0;
    if (!calm_idle && !calm_escort && !combat_plant && best_dir >= 0 && (best_net > -480 || standing_danger > 55)) {
        // Local-lobe continuous synthesis: ONLY blend within +/-2 sectors (+/-30 deg) of best_dir!
        // Prevents two symmetric opposite escape lanes (e.g., dodging North vs South of an incoming shot)
        // from ever canceling each other out into a lethal middle vector!
        s64 sx = 0, sy = 0;
        const int band = high_urgency ? 130 : 185;
        for (int off = -2; off <= 2; ++off) {
            const int d = (best_dir + off + kSteerDirs) % kSteerDirs;
            const int net = interest[d] - danger[d];
            if (net < best_net - band) continue;
            if (danger[d] > danger[best_dir] + 180) continue; // never blend into a lethal lane!
            const s64 wt = s64(net - (best_net - band) + 16);
            sx += wt * s64(kDir24Cos[d]);
            sy += wt * s64(kDir24Sin[d]);
        }

        // Compute desired continuous 360-degree analog heading & apply organic curvature smoothing
        int target_hdg = (best_dir * 240) % 5760;
        const s64 slen = s64(isqrt32(u64(sx * sx + sy * sy)));
        if (slen > 1024) target_hdg = iatan2_q4(s32(sy >> 8), s32(sx >> 8));

        if (high_urgency || cur_spd < 48) {
            a.steer_deg_q4 = u16(target_hdg);
            if (bullet_emergency || breakout_active) a.dodge_commit = 14u;
        } else {
            // Smooth human curved stick arcs (max ~24 deg/frame turn rate in calm/normal kiting)
            const int hdiff = angle_diff_q4(target_hdg, int(a.steer_deg_q4));
            const int max_curve = 384;
            if (std::abs(hdiff) <= max_curve) a.steer_deg_q4 = u16(target_hdg);
            else a.steer_deg_q4 = u16((int(a.steer_deg_q4) + (hdiff > 0 ? max_curve : -max_curve) + 5760) % 5760);
        }

        // Dynamic 5-tier analog stick deflection (feathered like a real human thumb on a left stick!)
        const s32 spd = high_urgency ? kMaxSpeedQ8 :
                        (!enemies_present && !in.exit_arrow) ? (kMaxSpeedQ8 * 68 / 100) :
                        (in.exit_arrow && !enemies_present) ? (kMaxSpeedQ8 * 92 / 100) :
                        (kiting_pressure && standing_danger < 260) ? (kMaxSpeedQ8 * 76 / 100) :
                        (goal_dist > 0 && goal_dist < 36 && standing_danger < 180) ? (kMaxSpeedQ8 * 60 / 100) :
                        (kMaxSpeedQ8 * 88 / 100);

        const int sdeg = (int(a.steer_deg_q4) / 16) % 360;
        want_vx = s32((s64(cos_q15(sdeg)) * spd) / 32767);
        want_vy = s32((s64(sin_q15(sdeg)) * spd) / 32767);
    }

    // Crisp emergency footwork vs silky analog-stick inertia
    const int blend_num = high_urgency ? 6 : 2;
    constexpr int blend_den = 8;
    a.vx_q8 += (want_vx - a.vx_q8) * blend_num / blend_den;
    a.vy_q8 += (want_vy - a.vy_q8) * blend_num / blend_den;
    if (want_vx == 0 && std::abs(a.vx_q8) < 28) a.vx_q8 = 0;
    if (want_vy == 0 && std::abs(a.vy_q8) < 28) a.vy_q8 = 0;

    {
        // A wall stops the body: do not carry velocity it never had
        const s32 nx = a.wx_q8 + a.vx_q8, ny = a.wy_q8 + a.vy_q8;
        a.wx_q8 = clampi(nx, (in.floor_x0 + 4) << 8, (in.floor_x1 - 4) << 8);
        a.wy_q8 = clampi(ny, (in.floor_y0 + 4) << 8, (in.floor_y1 - 4) << 8);
        if (a.wx_q8 != nx) a.vx_q8 = 0;
        if (a.wy_q8 != ny) a.vy_q8 = 0;
    }
    if (in.has_pit) {
        s32 px = a.wx_q8 >> 8, py = a.wy_q8 >> 8;
        if (in.in_pit(px, py, 4)) {
            in.clamp_out_of_pit(px, py, 5);
            a.wx_q8 = px << 8;
            a.wy_q8 = py << 8;
        }
    }

    const s32 step_spd = s32(isqrt32(u64(s64(a.vx_q8) * a.vx_q8 + s64(a.vy_q8) * a.vy_q8)));
    if (step_spd > 56) {
        // Gentle 11-deg leg octant deadband keeps running stride smooth across diagonals!
        a.move_dir8 = q4_to_dir8_hyst(iatan2_q4(a.vy_q8, a.vx_q8), a.move_dir8, 176);
        a.leg_anim_q8 = u16(a.leg_anim_q8 + std::max<s32>(40, step_spd / 3));
    }
}

// ------------------------------------------------------------------ Human Players 3 and 4 (extra_players.hpp)
// A slot driven by P3/P4 reads that player's controls (net::PlayerInput layout) instead of the AI:
// left stick or stick bits move at the analog player pace, right stick or fire bits aim through 360
// degrees and fire the character's signature weapon at its own cadence. The body, walls, pits,
// doors, deaths and shots are the companion runtime's.
int human_aim_q4(u32 input) {
    // Clockwise sectors from up, as host apply_analog_sticks packs them.
    static constexpr u8 kSectorBits[8] = {1, 9, 8, 10, 2, 6, 4, 5};
    const u32 fire = (input >> 4) & 15u;
    int sector = -1;
    for (int i = 0; i < 8; ++i) if (kSectorBits[i] == fire) sector = i;
    if (sector < 0) return -1;
    const int fine = int((input >> 10) & 63u);
    const int from_up = sector * 720 + (fine ? (fine - 32) * 720 / 62 : 0);   // Q4 degrees
    return ((from_up - 1440) % 5760 + 5760) % 5760;                          // 0 = E, 1440 = S
}

void step_companion_human(Machine& m, CompanionState& st, int slot, CompanionActor& a,
                          const CompanionSlotConfig& cfg, const ArenaIntel& in, u32 input, bool may_fire) {
    const auto& xp = m.xplayers.p[slot - kExtraPlayerFirstSlot];
    const s32 kMaxSpeedQ8 = xp.shoes ? 616 : 456;   // the analog player pace the AI companions use; speed shoes
    s32 want_vx = 0, want_vy = 0;
    const s32 mx = s32(std::int8_t(u8(input >> 16))), my = s32(std::int8_t(u8(input >> 24)));
    if (mx || my) {
        const s32 len = std::max<s32>(1, s32(isqrt32(u64(s64(mx) * mx + s64(my) * my))));
        const s32 mag = std::min<s32>(len, 127);
        want_vx = s32(s64(mx) * kMaxSpeedQ8 * mag / (s64(len) * 127));
        want_vy = s32(s64(my) * kMaxSpeedQ8 * mag / (s64(len) * 127));
    } else {
        const int dx = ((input & 8u) ? 1 : 0) - ((input & 4u) ? 1 : 0);
        const int dy = ((input & 2u) ? 1 : 0) - ((input & 1u) ? 1 : 0);
        const s32 spd = (dx && dy) ? kMaxSpeedQ8 * 181 / 256 : kMaxSpeedQ8;
        want_vx = dx * spd;
        want_vy = dy * spd;
    }
    // Responsive like the retail contestants: most of the stick in one frame, a short glide out.
    a.vx_q8 += (want_vx - a.vx_q8) * 6 / 8;
    a.vy_q8 += (want_vy - a.vy_q8) * 6 / 8;
    if (want_vx == 0 && std::abs(a.vx_q8) < 40) a.vx_q8 = 0;
    if (want_vy == 0 && std::abs(a.vy_q8) < 40) a.vy_q8 = 0;
    {
        const s32 nx = a.wx_q8 + a.vx_q8, ny = a.wy_q8 + a.vy_q8;
        a.wx_q8 = clampi(nx, (in.floor_x0 + 4) << 8, (in.floor_x1 - 4) << 8);
        a.wy_q8 = clampi(ny, (in.floor_y0 + 4) << 8, (in.floor_y1 - 4) << 8);
        if (a.wx_q8 != nx) a.vx_q8 = 0;
        if (a.wy_q8 != ny) a.vy_q8 = 0;
    }
    if (in.has_pit) {
        s32 px = a.wx_q8 >> 8, py = a.wy_q8 >> 8;
        if (in.in_pit(px, py, 4)) {
            in.clamp_out_of_pit(px, py, 5);
            a.wx_q8 = px << 8;
            a.wy_q8 = py << 8;
        }
    }
    const s32 step_spd = s32(isqrt32(u64(s64(a.vx_q8) * a.vx_q8 + s64(a.vy_q8) * a.vy_q8)));
    if (step_spd > 56) {
        const int mdeg = iatan2_q4(a.vy_q8, a.vx_q8);
        a.move_dir8 = q4_to_dir8_hyst(mdeg, a.move_dir8, 176);
        a.steer_deg_q4 = u16(mdeg);
        a.leg_anim_q8 = u16(a.leg_anim_q8 + std::max<s32>(40, step_spd / 3));
    }
    const int aim = may_fire ? human_aim_q4(input) : -1;
    if (aim < 0) {
        a.burst_rem = 0;
        a.burst_cd = 0;
        if (step_spd > 56) {   // not firing: face the way the legs run
            a.aim_deg_q4 = a.steer_deg_q4;
            a.target_deg_q4 = a.steer_deg_q4;
            a.aim_dir8 = a.move_dir8;
        }
        return;
    }
    a.aim_deg_q4 = u16(aim);
    a.target_deg_q4 = u16(aim);
    a.aim_dir8 = q4_to_dir8_hyst(aim, a.aim_dir8, 120);
    const int deg = (aim / 16) % 360;
    const s32 wx = a.wx_q8 >> 8, wy = a.wy_q8 >> 8;
    const s32 tx = clampi(wx + s32((s64(cos_q15(deg)) * 110) / 32767), in.floor_x0 + 6, in.floor_x1 - 6);
    const s32 ty = clampi(wy - 8 + s32((s64(sin_q15(deg)) * 110) / 32767), in.floor_y0 + 6, in.floor_y1 - 6);
    if (a.burst_rem > 0) {
        if (a.burst_cd > 0) --a.burst_cd;
        if (a.burst_cd == 0) fire_companion_shot(m, st, slot, a, cfg, in, tx, ty, 1);
    } else if (a.fire_cd == 0) {
        fire_companion_shot(m, st, slot, a, cfg, in, tx, ty, 1);
    }
}

// ------------------------------------------------------------------ Subtle Local Aggro Pull & Fair Contact Hit Check
void apply_local_enemy_aggro(Machine& m, const CompanionState& st, const ArenaIntel& in) {
    if ((m.frame_number & 3u) != 0u) return; // gentle every 4 frames
    for (int i = 0; i < in.enemy_count; ++i) {
        const auto& e = in.enemies[i];
        // ONLY ordinary ground Small Robots (0x03) & Hulks/Grunts (0x06) strictly inside the floor (never bosses or doorway walk-ins!)
        if (e.type != 0x03u && e.type != 0x06u) continue;
        if (e.x < in.floor_x0 + 22 || e.x > in.floor_x1 - 22 || e.y < in.floor_y0 + 22 || e.y > in.floor_y1 - 22) continue;

        // Nearest alive human distance
        s64 best_hd2 = 100000000LL;
        for (int p = 0; p < 2; ++p) {
            if (!in.humans[p].alive) continue;
            const s32 dx = e.x - in.humans[p].x, dy = e.y - in.humans[p].y;
            const s64 d2 = s64(dx) * dx + s64(dy) * dy;
            if (d2 < best_hd2) best_hd2 = d2;
        }
        // Nearest alive companion (balanced aggro pull radius)
        int pull_slot = -1;
        s64 best_cd2 = 100000000LL;
        for (int c = 0; c < kCompanionSlots; ++c) {
            if (!st.config[c].enabled || st.actors[c].state != u8(CompanionPhase::Active)) continue;
            const s32 cx = st.actors[c].wx_q8 >> 8, cy = st.actors[c].wy_q8 >> 8;
            const s32 dx = cx - e.x, dy = cy - e.y;
            const s64 d2 = s64(dx) * dx + s64(dy) * dy;
            constexpr s64 max_pull = 102LL * 102LL;
            if (d2 < max_pull && d2 < best_cd2 && d2 * 4 < best_hd2 * 3) {
                best_cd2 = d2;
                pull_slot = c;
            }
        }
        if (pull_slot < 0) continue;
        const u32 n = object_pool_base + u32(e.obj_slot) * object_stride;
        const s32 vx = s32(rl32(m, n + OXVEL)), vy = s32(rl32(m, n + OYVEL));
        const s32 spd = s32(isqrt32(u64(s64(vx) * vx + s64(vy) * vy)));
        if (spd < 0x4000) continue;
        const s32 tx = (st.actors[pull_slot].wx_q8 >> 8) - e.x;
        const s32 ty = (st.actors[pull_slot].wy_q8 >> 8) - e.y;
        const s32 tlen = std::max<s32>(1, s32(isqrt32(u64(s64(tx) * tx + s64(ty) * ty))));
        const s32 nvx = (vx * 3 + s32(s64(tx) * spd / tlen)) / 4;
        const s32 nvy = (vy * 3 + s32(s64(ty) * spd / tlen)) / 4;
        wlong(m, n + OXVEL, u32(nvx));
        wlong(m, n + OYVEL, u32(nvy));
    }
}

bool check_companion_hit(const CompanionActor& a, const ArenaIntel& in) {
    if (a.invuln_timer > 0 || in.boss_dying) return false;
    const s32 wx = a.wx_q8 >> 8, wy = a.wy_q8 >> 8;
    // Fair centered body hitbox matching Widescreen fair_contact_box (10x16 px centered on torso/waist)
    const s32 px0 = wx - 5, px1 = wx + 5;
    const s32 py0 = wy - 16, py1 = wy;

    for (int i = 0; i < in.enemy_count; ++i) {
        const auto& e = in.enemies[i];
        if (!e.contact_lethal) continue;
        if (e.bx0 < px1 && px0 < e.bx1 && e.by0 < py1 && py0 < e.by1) return true;
    }
    for (int i = 0; i < in.shot_count; ++i) {
        const auto& s = in.shots[i];
        if (s.bx0 < px1 && px0 < s.bx1 && s.by0 < py1 && py0 < s.by1) return true;
    }
    for (int i = 0; i < in.mine_count; ++i) {
        const s32 dx = wx - in.mines[i].x, dy = (wy - 4) - in.mines[i].y;
        if (dx * dx + dy * dy <= 11 * 11) return true;
    }
    return false;
}

// ------------------------------------------------------------------ Doorway Spawn & Entry Positioning
void stage_companion_at_door(Machine& m, CompanionState& st, int slot, CompanionActor& a,
                             const ArenaIntel& in, CompanionDoor door, u16 delay_ticks, bool is_respawn) {
    a.state = u8(CompanionPhase::DoorWait);
    a.door = u8(door);
    a.state_timer = delay_ticks;
    a.transit_step = 0;
    a.invuln_timer = is_respawn ? 145 : 95;
    if (extra_player_slot_human(m, slot)) {
        a.state_timer = 4;   // don't queue a person behind up to four AI entrants
        if (is_respawn && extra_players_humans(m, rw16(m, kStatus)) >= 3)
            a.invuln_timer = kExtraHumanRespawnGrace[m.difficulty < kDifficultyCount ? m.difficulty : 0];
    }
    a.vx_q8 = 0; a.vy_q8 = 0;
    a.burst_rem = 0; a.burst_cd = 0;
    a.fire_cd = 12;
    a.dodge_commit = 0;
    a.acquire_cd = 0;
    a.anchor_x = 0; a.anchor_y = 0;
    a.idle_glance_cd = u8(25 + (slot & 3) * 15);

    // Fan-out landing point inside the arena floor right after clearing the doorway threshold
    static constexpr s32 kFanX[kCompanionSlots] = {-68, 68, -26, 26, -48, 48};
    static constexpr s32 kFanY[kCompanionSlots] = {-44, 44, -18, 18, -30, 30};
    static constexpr s32 kDoorOffX[kCompanionSlots] = {-12, 12, -4, 4, -8, 8};
    static constexpr s32 kDoorOffY[kCompanionSlots] = {-10, 10, -3, 3, -6, 6};
    const s32 mid_x = (in.floor_x0 + in.floor_x1) / 2;
    s32 tx = mid_x, ty = (in.floor_y0 + in.floor_y1) / 2;

    switch (door) {
    case CompanionDoor::Top:
        a.wx_q8 = (in.gate_top_x + kDoorOffX[slot % kCompanionSlots]) << 8;
        a.wy_q8 = (in.gate_top_y - 16) << 8;
        a.move_dir8 = 0; // S (down)
        a.aim_dir8 = 0;
        a.aim_deg_q4 = 1440;
        a.steer_deg_q4 = 1440;
        tx = clampi(in.gate_top_x + kFanX[slot % kCompanionSlots], in.floor_x0 + 18, in.floor_x1 - 18);
        ty = clampi(in.floor_y0 + 36 + ((slot & 2) ? 14 : 0), in.floor_y0 + 16, in.floor_y1 - 24);
        st.door_open_ticks = std::max<u16>(st.door_open_ticks, u16(delay_ticks + 60));
        break;
    case CompanionDoor::Left:
        a.wx_q8 = (in.floor_x0 - 18) << 8;
        a.wy_q8 = (in.left_door_y + kDoorOffY[slot % kCompanionSlots]) << 8;
        a.move_dir8 = 6; // E
        a.aim_dir8 = 6;
        a.aim_deg_q4 = 0;
        a.steer_deg_q4 = 0;
        tx = clampi(in.floor_x0 + 52 + ((slot & 2) ? 18 : 0), in.floor_x0 + 24, in.floor_x1 - 24);
        ty = clampi(in.left_door_y + kFanY[slot % kCompanionSlots], in.floor_y0 + 16, in.floor_y1 - 16);
        break;
    case CompanionDoor::Right:
        a.wx_q8 = (in.floor_x1 + 18) << 8;
        a.wy_q8 = (in.right_door_y + kDoorOffY[slot % kCompanionSlots]) << 8;
        a.move_dir8 = 2; // W
        a.aim_dir8 = 2;
        a.aim_deg_q4 = 2880;
        a.steer_deg_q4 = 2880;
        tx = clampi(in.floor_x1 - 52 - ((slot & 2) ? 18 : 0), in.floor_x0 + 24, in.floor_x1 - 24);
        ty = clampi(in.right_door_y + kFanY[slot % kCompanionSlots], in.floor_y0 + 16, in.floor_y1 - 16);
        break;
    case CompanionDoor::Bottom:
        a.wx_q8 = (in.gate_top_x + kDoorOffX[slot % kCompanionSlots]) << 8;
        a.wy_q8 = (in.floor_y1 + 16) << 8;
        a.move_dir8 = 4; // N
        a.aim_dir8 = 4;
        a.aim_deg_q4 = 4320;
        a.steer_deg_q4 = 4320;
        tx = clampi(in.gate_top_x + kFanX[slot % kCompanionSlots], in.floor_x0 + 18, in.floor_x1 - 18);
        ty = clampi(in.floor_y1 - 36 - ((slot & 2) ? 14 : 0), in.floor_y0 + 20, in.floor_y1 - 16);
        break;
    }
    in.clamp_out_of_pit(tx, ty, 12);
    a.entry_target_x = u16(clampi(tx - in.tlx, 56, 480));
    a.entry_target_y = u16(clampi(ty - in.tly, 56, 200));

    // Open the real retail animated steel gate so companions emerge through an actually open door!
    s32 dx = 0, dy = 0;
    in.door_world_pos(door, dx, dy);
    const u8 hold = u8(clampi(int(delay_ticks / 5) + 12, 10, 32));
    queue_retail_gate_open(m, door, hold, dx, dy);
}

CompanionDoor choose_safest_respawn_door(const Machine& m, const ArenaIntel& in) {
    struct Cand { CompanionDoor d; s32 x, y; u32 kp_addr; };
    const Cand cands[3] = {
        {CompanionDoor::Top,   in.gate_top_x,     in.floor_y0 + 14, kGateTop},
        {CompanionDoor::Left,  in.floor_x0 + 16,  in.left_door_y,   kGateLeft},
        {CompanionDoor::Right, in.floor_x1 - 16,  in.right_door_y,  kGateRight},
    };
    CompanionDoor best = CompanionDoor::Top;
    int best_score = -1000000;
    for (const auto& c : cands) {
        int sc = 200 - in.sample_threat(c.x, c.y) * 3;
        if (c.d == CompanionDoor::Top) sc += 30; // slight preference for iconic top doorway
        if (rb8(m, c.kp_addr) == 1u) sc -= 180;  // avoid a gate mid-close
        if (sc > best_score) { best_score = sc; best = c.d; }
    }
    return best;
}

// ------------------------------------------------------------------ Rendering Helpers (ROM + Character Packs)
struct RomFrameInfo {
    int w{}, h{}, ax{}, ay{}, stride{};
    std::size_t off{};
    bool ok{};
};

RomFrameInfo decode_rom_frame(const Machine& m, u32 hdr, std::size_t gfx_size) {
    RomFrameInfo r;
    if (hdr < 0xff800000u) return r;
    r.w = int(rw16(m, hdr));
    r.h = int(rw16(m, hdr + 0x10u));
    r.ax = s16(rw16(m, hdr + 0x20u));
    r.ay = s16(rw16(m, hdr + 0x30u));
    u32 src = u32(rw16(m, hdr + 0x40u)) | (u32(rw16(m, hdr + 0x50u)) << 16);
    if (src >= 0x02000000u) src -= 0x02000000u;
    r.off = src >> 3;
    r.stride = (r.w + 3) & ~3;
    if (r.w <= 0 || r.h <= 0 || r.w > 64 || r.h > 64) return r;
    if (r.off + std::size_t(r.stride) * std::size_t(r.h) > gfx_size) return r;
    r.ok = true;
    return r;
}

inline bool is_hud_pixel(const Machine& m, std::size_t off) {
    if (m.presentation_frame.empty()) return false;
    return (m.presentation_frame[off] >> 12) == Machine::overlay_ink;
}

void put_fx_px(Machine& m, int x, int y, u16 pen, u16 motion_tag = Machine::static_foreground_tag,
               s32 depth = Machine::kDepthHud - 1) {
    if (x < VIS_MINX || x >= int(m.vram_w) || y < VIS_MINY || y > VIS_MAXY) return;
    const std::size_t off = std::size_t(y) * m.vram_w + std::size_t(x);
    if (is_hud_pixel(m, off)) return;
    if (!m.presentation_depth.empty() && depth <= m.presentation_depth[off]) return;
    m.frame[off] = pen;
    const u16 pv = u16(pen | (u16(Machine::world_ink) << 12));
    if (!m.presentation_frame.empty()) m.presentation_frame[off] = pv;
    if (!m.presentation_without_blobs.empty()) m.presentation_without_blobs[off] = pv;
    if (!m.presentation_tag.empty()) m.presentation_tag[off] = motion_tag;
    if (!m.presentation_back.empty() && motion_tag == Machine::static_foreground_tag)
        m.presentation_back[off] = pv;
}

u8 nearest_fx_pen(const Machine& m, u32 rgb) {
    // Search pens 4..63 inside kCompanionFxBank
    const std::size_t base = std::size_t(kCompanionFxBank) * 64u;
    const int tr = int((rgb >> 16) & 255), tg = int((rgb >> 8) & 255), tb = int(rgb & 255);
    u8 best = 15;
    long best_d = 0x7fffffff;
    for (u8 p = 4; p < 64; ++p) {
        const u32 c = m.pens[base + p];
        const long dr = long((c >> 16) & 255) - tr;
        const long dg = long((c >> 8) & 255) - tg;
        const long db = long(c & 255) - tb;
        const long d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
        if (d < best_d) { best_d = d; best = p; }
    }
    return best;
}

void draw_fx_beam(Machine& m, int x0, int y0, int x1, int y1, u16 outer_pen, u16 core_pen,
                  int width, u8 kind, u8 life, u8 max_life, u32 seed) {
    const int sx0 = x0, sy0 = y0, sx1 = x1, sy1 = y1;
    // Taper beam thickness smoothly over its lifetime so shots flash hot then leave a crisp plasma afterimage
    const int eff_w = (max_life > 2 && life <= max_life / 3) ? std::max(1, width - 1) : width;
    const bool jagged = (kind == 2);
    const bool heavy  = (kind == 4);
    const bool sight  = (kind == 3);

    int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int step = 0;
    for (;;) {
        int ox = 0, oy = 0;
        if (jagged && step > 2) {
            const u32 h = (seed ^ u32(step * 2654435761u)) >> 24;
            ox = int(h % 5) - 2;
            oy = int((h >> 3) % 5) - 2;
        }
        const int px = x0 + ox, py = y0 + oy;
        if (!sight || (step & 3) != 3) {
            if (eff_w >= 2) {
                put_fx_px(m, px - 1, py, outer_pen);
                put_fx_px(m, px + 1, py, outer_pen);
                put_fx_px(m, px, py - 1, outer_pen);
                put_fx_px(m, px, py + 1, outer_pen);
            }
            if (eff_w >= 3) {
                put_fx_px(m, px - 2, py, outer_pen);
                put_fx_px(m, px + 2, py, outer_pen);
                put_fx_px(m, px, py - 2, outer_pen);
                put_fx_px(m, px, py + 2, outer_pen);
            }
            // Dual-strand crackling secondary arc for proton/lightning streams
            if (jagged && step > 4 && (step & 1) == 0) {
                const u32 h2 = ((seed * 3u) ^ u32(step * 1597334677u)) >> 24;
                const int ox2 = int(h2 % 7) - 3;
                const int oy2 = int((h2 >> 3) % 7) - 3;
                put_fx_px(m, x0 + ox2, y0 + oy2, outer_pen);
            }
            // Pulsing energy nodes along heavy beams (Mega Buster / Unibeam / Heat Vision)
            if (heavy && step > 6 && ((step + int(life) * 5) % 18) == 0) {
                put_fx_px(m, px - 2, py - 1, core_pen);
                put_fx_px(m, px + 2, py + 1, core_pen);
                put_fx_px(m, px - 1, py + 2, core_pen);
                put_fx_px(m, px + 1, py - 2, core_pen);
            }
            put_fx_px(m, px, py, core_pen);
        }
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
        if (++step > 560) break;
    }

    // Muzzle star-burst + impact flare on full combat beams (not sightlines)
    if (!sight && life >= max_life / 2) {
        const int r = heavy ? 4 : 3;
        for (int k = -r; k <= r; ++k) {
            put_fx_px(m, sx0 + k, sy0, (std::abs(k) <= 1) ? core_pen : outer_pen);
            put_fx_px(m, sx0, sy0 + k, (std::abs(k) <= 1) ? core_pen : outer_pen);
            put_fx_px(m, sx1 + k, sy1, (std::abs(k) <= 1) ? core_pen : outer_pen);
            put_fx_px(m, sx1, sy1 + k, (std::abs(k) <= 1) ? core_pen : outer_pen);
        }
    }
}

void blit_companion_frame(Machine& m, int slot, u32 hdr, int anchor_sx, int anchor_sy,
                          bool mirror, bool is_legs,
                          int clip_x0, int clip_x1, int clip_y0,
                          u16 motion_tag, s32 depth) {
    const std::vector<u8>& src = (slot >= 0 && slot < kCompanionSlots && m.companion_gfx[std::size_t(slot)])
                                     ? *m.companion_gfx[std::size_t(slot)]
                                     : m.gfx;
    if (src.empty()) return;
    const RomFrameInfo r = decode_rom_frame(m, hdr, src.size());
    if (!r.ok) return;

    const u16 bank_base = u16(companion_pal_bank(slot) << 6);
    const bool has_pres = !m.presentation_frame.empty();
    const bool has_clean = !m.presentation_without_blobs.empty();
    const bool has_tag = !m.presentation_tag.empty();
    const bool has_back = !m.presentation_back.empty();
    const bool has_depth = !m.presentation_depth.empty();

    const int min_dx = std::max(VIS_MINX, clip_x0);
    const int max_dx = std::min(int(m.vram_w) - 1, clip_x1);
    if (min_dx > max_dx) return;
    int i0, i1;
    if (!mirror) {
        i0 = std::max(0, min_dx - (anchor_sx - r.ax));
        i1 = std::min(r.w, max_dx - (anchor_sx - r.ax) + 1);
    } else {
        i0 = std::max(0, (anchor_sx + r.ax) - max_dx);
        i1 = std::min(r.w, (anchor_sx + r.ax) - min_dx + 1);
    }
    if (i0 >= i1) return;
    const int j0 = std::max(0, std::max(VIS_MINY, clip_y0) - (anchor_sy - r.ay));
    const int j1 = std::min(r.h, VIS_MAXY - (anchor_sy - r.ay) + 1);
    if (j0 >= j1) return;

    for (int j = j0; j < j1; ++j) {
        const int dy = anchor_sy - r.ay + j;
        const std::size_t src_row = r.off + std::size_t(j) * std::size_t(r.stride);
        const std::size_t dst_row = std::size_t(dy) * m.vram_w;
        for (int i = i0; i < i1; ++i) {
            const u8 pen = src[src_row + std::size_t(i)];
            if (!pen) continue;
            const int dx = mirror ? (anchor_sx + r.ax - i) : (anchor_sx - r.ax + i);
            const std::size_t off = dst_row + std::size_t(dx);
            if (is_hud_pixel(m, off)) continue;

            const bool is_shadow = is_legs && (pen == 1);
            const u16 out_pen = u16(bank_base | (pen & 63u));
            const u16 pres_val = u16(out_pen | (u16(is_shadow ? 2u : Machine::world_ink) << 12));
            if (is_shadow) {
                if (has_pres) {
                    if (m.presentation_frame[off] & 0x1000u) continue;
                    m.presentation_frame[off] |= 0x2000u;
                } else {
                    if (!has_depth || m.presentation_depth[off] == Machine::kDepthBackground)
                        m.frame[off] = out_pen;
                }
                continue;
            }
            if (has_depth && depth <= m.presentation_depth[off]) {
                // Occluded by a foreground retail sprite (e.g., player/enemy walking in front):
                // if this companion is stationary behind a moving sprite, seed presentation_back
                // so smooth-motion uncovers the companion cleanly instead of bare floor.
                if (has_back && motion_tag == Machine::static_foreground_tag &&
                    has_tag && m.presentation_tag[off] != 0 && m.presentation_tag[off] <= object_slots)
                    m.presentation_back[off] = pres_val;
                continue;
            }
            m.frame[off] = out_pen;
            if (has_pres) m.presentation_frame[off] = pres_val;
            if (has_clean) m.presentation_without_blobs[off] = pres_val;
            if (has_tag) m.presentation_tag[off] = motion_tag;
            if (has_back && motion_tag == Machine::static_foreground_tag) m.presentation_back[off] = pres_val;
        }
    }
}

float companion_draw_order(const Machine& m, s32 comp_depth, int oi, int order_n) {
    float max_behind = 0.f;
    float min_front = m.motion_max_draw_order + 2.f;
    const std::size_t n = std::min(m.presentation_motion_ext.size(), m.presentation_motion_depth.size());
    for (std::size_t t = 1; t <= object_slots && t < n; ++t) {
        const float ord = m.presentation_motion_ext[t][2];
        if (ord <= 0.f) continue;
        const s32 d = m.presentation_motion_depth[t];
        if (d < comp_depth) {
            if (ord > max_behind) max_behind = ord;
        } else {
            if (ord < min_front) min_front = ord;
        }
    }
    if (max_behind < min_front)
        return max_behind + (min_front - max_behind) * (float(oi + 1) / float(order_n + 1));
    return std::max(0.5f, min_front - 0.5f + 0.05f * float(oi + 1));
}

void draw_lob_sprite(Machine& m, const CompanionLob& l, s32 tlx, s32 tly, u16 motion_tag) {
    const u16 base = u16(kCompanionFxBank << 6);
    const u16 ink = u16(base | 1u);
    const u16 shadow = u16(base | 2u);
    const u16 white = u16(base | 3u);
    const u16 col = u16(base | nearest_fx_pen(m, l.rgb));
    const int gx = VIS_MINX + int((l.wx_q8 >> 8) - tlx);
    const int gy = VIS_MINY + int((l.wy_q8 >> 8) - tly);

    if (l.kind == 0) {
        // Parabolic arcing lobbed shell + height-scaled shadow + glowing fuse spark + armed flash!
        const int t = l.tick, T = std::max<int>(1, l.max_ticks);
        const int arc_h = (36 * 4 * t * (T - t)) / (T * T);
        const int sh_r = (arc_h > 22) ? 2 : 3;
        for (int dx = -sh_r; dx <= sh_r; ++dx) put_fx_px(m, gx + dx, gy, shadow);
        for (int dx = -(sh_r - 1); dx <= (sh_r - 1); ++dx) { put_fx_px(m, gx + dx, gy - 1, shadow); put_fx_px(m, gx + dx, gy + 1, shadow); }
        const int sy = gy - arc_h;
        const bool armed_flash = (T - t <= 4) && ((t & 1) == 0);
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx) {
                const int d2 = dx * dx + dy * dy;
                if (d2 > 6) continue;
                const u16 px = armed_flash ? (d2 >= 4 ? col : white)
                                           : (d2 >= 4 ? ink : ((dx == -1 && dy == -1) ? white : col));
                put_fx_px(m, gx + dx, sy + dy, px, motion_tag);
            }
        // Crackling fuse spark trailing above-behind the shell
        const int spark_x = gx + ((t & 1) ? -2 : 2);
        const int spark_y = sy - 3 - (t & 1);
        put_fx_px(m, spark_x, spark_y, white, motion_tag);
        put_fx_px(m, spark_x + ((t & 2) ? 1 : -1), spark_y - 1, col, motion_tag);
    } else {
        // High-visibility spinning boomerang / cross / shield with glowing motion-blur ring!
        const int phase = (l.tick / 2) & 3;
        // Subtle outer motion halo
        for (int dy = -4; dy <= 4; ++dy)
            for (int dx = -4; dx <= 4; ++dx) {
                const int d2 = dx * dx + dy * dy;
                if (d2 >= 12 && d2 <= 17 && (((dx + dy + l.tick) & 1) == 0))
                    put_fx_px(m, gx + dx, gy + dy, col, motion_tag);
            }
        for (int dy = -3; dy <= 3; ++dy)
            for (int dx = -3; dx <= 3; ++dx) {
                const int d2 = dx * dx + dy * dy;
                if (d2 > 10) continue;
                const bool arm = (phase & 1) ? (std::abs(dx) <= 1 || std::abs(dy) <= 1)
                                             : (std::abs(dx - dy) <= 1 || std::abs(dx + dy) <= 1);
                if (!arm && d2 > 4) continue;
                put_fx_px(m, gx + dx, gy + dy, d2 <= 2 ? white : (d2 >= 8 ? ink : col), motion_tag);
            }
    }
}

bool companions_combat_state(const Machine& m) {
    if (!m.variants_active() || m.companions.enabled_count() == 0) return false;
    if (!enhanced_scene(m)) return false; // excludes GRAT/LOGO/CHAMPS/INITL fixed pages even if GAMSTATE == 0x10
    const u16 gs = rw16(m, kGameState);
    return gs == 0x0010u || gs == 0x0018u;
}

CompanionDoor entry_door_from_exit(u8 fromdr) {
    switch (fromdr) {
    case 1u: return CompanionDoor::Right;  // exited Left -> enter Right
    case 2u: return CompanionDoor::Left;   // exited Right -> enter Left
    case 3u: return CompanionDoor::Bottom; // exited Top -> enter Bottom
    case 4u: return CompanionDoor::Top;    // exited Bottom -> enter Top
    default: return CompanionDoor::Top;
    }
}

u8 infer_trans_door(s32 scroll_dx, s32 scroll_dy, s32 hvx_q8, s32 hvy_q8) {
    if (std::abs(scroll_dx) >= std::abs(scroll_dy) && std::abs(scroll_dx) > 4)
        return scroll_dx > 0 ? 2u : 1u;
    if (std::abs(scroll_dy) > 4)
        return scroll_dy > 0 ? 4u : 3u;
    if (std::abs(hvx_q8) >= std::abs(hvy_q8) && std::abs(hvx_q8) > 32)
        return hvx_q8 > 0 ? 2u : 1u;
    if (std::abs(hvy_q8) > 32)
        return hvy_q8 > 0 ? 4u : 3u;
    return 0u;
}

void hide_companions_offstage(CompanionState& st, bool reset_circuit_entry, bool mark_bonus) {
    for (auto& a : st.actors) {
        const u16 keep_k = a.kills, keep_d = a.deaths;
        a = {};
        a.kills = keep_k;
        a.deaths = keep_d;
    }
    for (auto& b : st.beams) b = {};
    for (auto& l : st.lobs) l = {};
    if (reset_circuit_entry) {
        st.room1_entered = 0;
        st.had_prev_room = 0;
        st.trans_door = 0;
        st.door_open_ticks = 0;
    }
    if (mark_bonus) st.room_flags |= kRoomBonusExited;
}

} // namespace

// ------------------------------------------------------------------ Public API
void companions_reset(Machine& m, bool keep_config) {
    CompanionSlotConfig saved[kCompanionSlots]{};
    if (keep_config) std::memcpy(saved, m.companions.config, sizeof(saved));
    m.companions = {};
    if (keep_config) std::memcpy(m.companions.config, saved, sizeof(saved));
}

void companions_set_config(Machine& m, const CompanionSlotConfig (&cfg)[kMaxCompanions]) {
    for (int i = 0; i < kMaxCompanions; ++i) {   // the roster's slots; players 3/4 (slots 4/5) are not the roster's
        m.companions.config[i] = cfg[i];
        if (m.companions.config[i].style == kCompanionHumanStyle) m.companions.config[i].style = 0;
        if (!m.companions.config[i].enabled) {
            m.companions.actors[i] = {};
        }
    }
}

void companions_clear_config(Machine& m) {
    companions_reset(m, false);
}

void companions_apply_roster(Machine& m, const CompanionSlotConfig (&cfg)[kMaxCompanions]) {
    bool any = m.xplayers.joined_count() > 0;
    for (const auto& c : cfg) any |= c.enabled != 0;
    if (!any || !m.enhanced) {
        if (!m.companions.empty()) companions_clear_config(m);
        return;
    }
    companions_set_config(m, cfg);
}

bool companions_in_play(const Machine& m) {
    return companions_combat_state(m);
}

void CompanionRunWatch::frame(const Machine& m) {
    const u16 scene = game_scene_state(m);
    if (scene == 0x30u || scene == 0x40u) active = false;         // attract: the game is over
    if (!active && scene == 0x18u) { active = true; used = false; count = 0; difficulty = m.difficulty; }   // retail game start
    if (active && m.difficulty < difficulty) difficulty = m.difficulty;
    if (companions_in_play(m)) {
        used = true;
        count = std::max<u8>(count, u8(std::clamp(m.companions.active_count_for_players(rw16(m, kStatus)), 0, kMaxCompanions)));
    }
}

void companions_install_fx_palette(Machine& m) {
    if (!m.enhanced || m.pens.size() < 4096) return;
    const std::size_t base = std::size_t(kCompanionFxBank) * 64u;
    m.pens[base + 0] = 0x000000u;
    m.pens[base + 1] = 0x080A10u; // dark crisp outline ink
    m.pens[base + 2] = 0x181C24u; // shadow
    m.pens[base + 3] = 0xFFFFFFu; // pure white hot core
    // Keep the four slot colours available to the beam and lob pen lookup (4..63).
    for (int s = 0; s < kMaxCompanions; ++s) {
        const u32 c = companion_slot_color(s);
        const u32 r = (c >> 16) & 255u, g = (c >> 8) & 255u, b = c & 255u;
        const u32 dr = (r * 45u) / 100u, dg = (g * 45u) / 100u, db = (b * 45u) / 100u;
        const u32 hr = std::min<u32>(255u, r + 85u), hg = std::min<u32>(255u, g + 85u), hb = std::min<u32>(255u, b + 85u);
        m.pens[base + 4 + s * 3] = (dr << 16) | (dg << 8) | db;
        m.pens[base + 5 + s * 3] = c;
        m.pens[base + 6 + s * 3] = (hr << 16) | (hg << 8) | hb;
    }
    // Rich 48-color signature beam/lob palette ramp (pens 16..63)
    static constexpr u32 kRamp[48] = {
        0xFF2828u,0xFF5820u,0xFF8818u,0xFFB830u,0xFFE448u,0xFFF4A0u,0xD8FF48u,0x68FF48u,
        0x38E870u,0x48FFC0u,0x48F0FFu,0x58C8FFu,0x4890FFu,0x6868FFu,0x9858FFu,0xC858FFu,
        0xFF58D8u,0xFF4888u,0xE8EEF6u,0xB8C8DCu,0x889CB0u,0x607080u,0xFF3848u,0xFF7A28u,
        0xFFD238u,0x4CD688u,0x78FCFFu,0x40D4FFu,0x50E878u,0xFFC838u,0xFFF2B8u,0xE8F0FFu,
        0xB84CFFu,0x78E0FFu,0x48D8FFu,0xE8A850u,0xFF6818u,0xB8D4F0u,0x40FF70u,0x58FF58u,
        0xC070FFu,0xE8FAFFu,0xFFE848u,0xFF8C18u,0xC8C0FFu,0x70FF48u,0x58D0FFu,0xFF64C8u
    };
    for (int i = 0; i < 48; ++i) m.pens[base + 16 + i] = kRamp[i];
    ++m.palette_epoch;
}

void companions_note_kill(Machine& m, int slot) {
    if (slot >= 0 && slot < kCompanionSlots && m.companions.config[slot].enabled) {
        if (m.companions.actors[slot].kills < 0xffffu) ++m.companions.actors[slot].kills;
    }
}

void companions_tick(Machine& m) {
    auto& st = m.companions;
    if (!m.variants_active() || st.enabled_count() == 0) {
        if (!st.empty() && st.enabled_count() == 0) companions_reset(m, true);
        return;
    }

    const u16 gs = rw16(m, kGameState);
    if (!enhanced_scene(m) || gs == 0x0030u || gs == 0x0050u || (gs != 0x0010u && gs != 0x0018u)) {
        // Attract mode / game over / title / fixed pages (GRAT, CHAMPS, INITL): clear cleanly, keep user's config
        for (auto& a : st.actors) a = {};
        for (auto& b : st.beams) b = {};
        for (auto& l : st.lobs) l = {};
        st.active_circuit = 0xffffu;
        st.active_wave = 0xffffu;
        st.room1_entered = 0;
        st.had_prev_room = 0;
        st.trans_door = 0;
        st.room_flags = 0;
        st.door_open_ticks = 0;
        st.last_gamestate = gs;
        return;
    }

    if (m.pens.size() >= 4096 &&
        (m.pens[std::size_t(kCompanionFxBank) * 64u + 1] != 0x080A10u ||
         m.pens[std::size_t(kCompanionFxBank) * 64u + 3] != 0xFFFFFFu))
        companions_install_fx_palette(m);

    // Clear per-frame transient host event pulses
    for (auto& a : st.actors) {
        a.just_died = 0;
        a.just_entered = 0;
        a.just_respawned = 0;
        if (a.recoil > 0) --a.recoil;
        if (a.muzzle_flash > 0) --a.muzzle_flash;
    }

    // Advance beams
    for (auto& b : st.beams) {
        if (!b.active) continue;
        if (b.life == 0 || --b.life == 0) b.active = 0;
    }

    const u16 circuit = rw16(m, kCircuitWord);
    const u16 wave = rw16(m, kWaveWord);
    const u8 season = u8(enhanced_season(m) & kRoomSeasonMask);
    const u8 prev_season = u8(st.room_flags & kRoomSeasonMask);

    // During ININTRO (0x18), the REDREG pre-scroll window (GAMSTATE still 0x10 while CANT != 0
    // and WAVE has already switched), and any pre-control frames before CANT clears to 0:
    // 1. Companions NEVER leave the screen through the exit door. They stay standing in the
    //    center of the cleared room and naturally scroll offscreen with the old room floor.
    // 2. Once scrolled offscreen (or on Bonus Results / TV Studio podium), they hide cleanly
    //    offstage (preserving kills & deaths).
    // 3. As soon as the next round begins and the player takes control (GAMSTATE == 0x10 && CANT == 0),
    //    companions burst through the matching entry door to join in!
    const bool exiting_pre_scroll =
        (gs == 0x0010u && st.room1_entered != 0u && rb8(m, kCant) != 0u &&
         (wave != st.active_wave || is_bonus_wave_num(circuit, wave)));
    const bool entering_pre_control =
        (gs == 0x0010u && rb8(m, kCant) != 0u &&
         (!st.room1_entered || (st.room_flags & kRoomInTransit) != 0u));
    const bool in_transition = (gs == 0x0018u) || exiting_pre_scroll || entering_pre_control;

    if (in_transition) {
        const u32 tl = rl32(m, kWorldTL);
        const s32 cur_tlx = s16(tl & 0xffffu);
        const s32 cur_tly = s16((tl >> 16) & 0xffffu);
        const u16 fromdr = read_fromdr(m);
        const bool bonus_active = (rb8(m, kCant2) != 0u) || is_bonus_wave_num(circuit, wave) || in_bonus_results_screen(m);
        for (auto& l : st.lobs) l = {};

        if (!(st.room_flags & kRoomInTransit)) {
            st.room_flags |= kRoomInTransit;
            if (st.room1_entered && !(st.room_flags & kRoomBonusExited)) {
                st.prev_world_x = s16(cur_tlx);
                st.prev_world_y = s16(cur_tly);
                st.had_prev_room = 1;
                st.trans_door = (fromdr >= 1u && fromdr <= 4u) ? u8(fromdr) : 0u;
                for (int i = 0; i < kCompanionSlots; ++i) {
                    if (!st.config[i].enabled) { st.actors[i] = {}; continue; }
                    auto& a = st.actors[i];
                    const auto ph = CompanionPhase(a.state);
                    if (ph == CompanionPhase::Active || ph == CompanionPhase::RoomClearExit ||
                        ph == CompanionPhase::Entering) {
                        a.state = u8(CompanionPhase::RoomClearExit);
                        a.transit_step = 0;
                        a.burst_rem = 0; a.burst_cd = 0;
                        a.invuln_timer = 0;
                    } else {
                        // A death the room change cut short still costs the life.
                        if (ph == CompanionPhase::Dying && extra_player_slot_human(m, i) && !extra_players_lose_life(m, i)) continue;
                        const u16 keep_k = a.kills, keep_d = a.deaths;
                        a = {};
                        a.kills = keep_k; a.deaths = keep_d;
                    }
                }
            }
        }

        const s32 view_w = enhanced_scene(m) ? 536 : 400;

        // Case 1: Bonus Results Screen (C1 W11, C2 W19, C3 W23 / CANT2 != 0)
        // Stay planted in the boss room while it scrolls away, then hide completely offstage for
        // the entire Bonus Results Screen and the next circuit's TV Studio podium walkout.
        if (bonus_active) {
            if (in_bonus_results_screen(m) || rb8(m, kCant2) != 0u ||
                !st.room1_entered || (st.room_flags & kRoomBonusExited) || !st.had_prev_room) {
                hide_companions_offstage(st, true, true);
            } else {
                int remaining = 0;
                for (int i = 0; i < kCompanionSlots; ++i) {
                    if (!st.config[i].enabled) continue;
                    auto& a = st.actors[i];
                    if (a.state != u8(CompanionPhase::RoomClearExit)) continue;
                    a.vx_q8 = a.vx_q8 * 5 / 8;
                    a.vy_q8 = a.vy_q8 * 5 / 8;
                    if (std::abs(a.vx_q8) < 28) a.vx_q8 = 0;
                    if (std::abs(a.vy_q8) < 28) a.vy_q8 = 0;
                    const s32 sx = (a.wx_q8 >> 8) - cur_tlx;
                    const s32 sy = (a.wy_q8 >> 8) - cur_tly;
                    if (sx < -24 || sx > view_w + 24 || sy < -24 || sy > 280) {
                        const u16 keep_k = a.kills, keep_d = a.deaths;
                        a = {};
                        a.kills = keep_k; a.deaths = keep_d;
                    } else {
                        ++remaining;
                    }
                }
                if (remaining == 0) hide_companions_offstage(st, true, true);
            }
            st.last_gamestate = gs;
            return;
        }

        // Case 2: TV Studio Podium Intro (before Map 1 of Circuit 1, 2, 3, or Encore Season 2+)
        const bool circuit_or_season_changed =
            (st.active_circuit != 0xffffu && circuit != st.active_circuit) ||
            (st.active_circuit != 0xffffu && season != prev_season);
        if (!st.room1_entered || (st.room_flags & kRoomBonusExited) ||
            (fromdr == 0u && circuit_or_season_changed)) {
            hide_companions_offstage(st, true, false);
            st.last_gamestate = gs;
            return;
        }

        // Case 3: Normal Inter-Room Transition
        // Latch the outgoing door direction so we know which entry door to use when the next round starts,
        // while keeping companions standing right where they are in the old room until it scrolls offscreen.
        if (st.trans_door == 0u) {
            s32 hvx_q8 = 0, hvy_q8 = 0;
            for (int p = 0; p < 2; ++p) {
                const u32 obj = rl32(m, kPlyrObjs + u32(p) * 32u);
                if (!valid_obj_addr(obj) || !(rw16(m, obj + OFLAGS) & 0x8000u)) continue;
                hvx_q8 = s32(rl32(m, obj + OXVEL)) >> 8;
                hvy_q8 = s32(rl32(m, obj + OYVEL)) >> 8;
                if (std::abs(hvx_q8) + std::abs(hvy_q8) > 32) break;
            }
            st.trans_door = (fromdr >= 1u && fromdr <= 4u)
                                ? u8(fromdr)
                                : infer_trans_door(cur_tlx - st.prev_world_x, cur_tly - st.prev_world_y, hvx_q8, hvy_q8);
        }

        const u32 wyx = rl32(m, kWaveYX);
        const s32 dest_tlx = s16(wyx & 0xffffu), dest_tly = s16((wyx >> 16) & 0xffffu);
        const bool has_dest = (dest_tlx != st.prev_world_x || dest_tly != st.prev_world_y);
        const bool cam_settled = has_dest && std::abs(cur_tlx - dest_tlx) <= 8 && std::abs(cur_tly - dest_tly) <= 8;

        for (int i = 0; i < kCompanionSlots; ++i) {
            if (!st.config[i].enabled) { st.actors[i] = {}; continue; }
            auto& a = st.actors[i];
            if (a.state != u8(CompanionPhase::RoomClearExit)) continue;
            // Smoothly come to a complete halt in the old room (never move toward any door!)
            a.vx_q8 = a.vx_q8 * 5 / 8;
            a.vy_q8 = a.vy_q8 * 5 / 8;
            if (std::abs(a.vx_q8) < 28) a.vx_q8 = 0;
            if (std::abs(a.vy_q8) < 28) a.vy_q8 = 0;

            const s32 sx = (a.wx_q8 >> 8) - cur_tlx;
            const s32 sy = (a.wy_q8 >> 8) - cur_tly;
            if (cam_settled || sx < -24 || sx > view_w + 24 || sy < -24 || sy > 280) {
                const u16 keep_k = a.kills, keep_d = a.deaths;
                a = {};
                a.kills = keep_k; a.deaths = keep_d;
            }
        }
        st.last_gamestate = gs;
        return;
    }

    // Live combat (GAMSTATE == 0x0010u): pause cleanly whenever retail HALT is active
    // (e.g. Wave 2 TV-monitor prize intro or BUYINLP continue window) so companions wait
    // behind their entry door until the round actually begins and never open a gate while halted.
    if (rw16(m, kHaltWord) != 0u) return;

    ArenaIntel in{};
    build_arena_intel(m, in);

    // Wait until at least one human contestant is standing in the arena before triggering Map 1 entry
    if (in.human_count == 0 && !st.room1_entered) {
        st.last_gamestate = gs;
        return;
    }

    const u16 fromdr = read_fromdr(m);
    const bool new_room = (st.active_circuit != circuit || st.active_wave != wave ||
                           prev_season != season || st.last_gamestate != 0x0010u ||
                           (st.room_flags & kRoomInTransit) != 0u);

    if (new_room) {
        // First map of ANY circuit (Circuit 1, Circuit 2, Circuit 3, or Encore Season 2+)
        // ALWAYS triggers a clean fresh doorway re-entry through the TOP blast doors!
        const bool is_circuit_first_map =
            !st.room1_entered ||
            (st.room_flags & kRoomBonusExited) != 0u ||
            (wave <= 1u && (circuit != st.active_circuit || season != prev_season ||
                            (fromdr == 0u && st.trans_door == 0u && !st.had_prev_room)));

        CompanionDoor entry_door = CompanionDoor::Top;
        if (is_circuit_first_map) {
            entry_door = CompanionDoor::Top;
            st.room1_entered = 1;
        } else if (st.trans_door >= 1u && st.trans_door <= 4u) {
            entry_door = entry_door_from_exit(st.trans_door);
        } else if (fromdr >= 1u && fromdr <= 4u) {
            entry_door = entry_door_from_exit(u8(fromdr));
        } else if (st.had_prev_room && !in.boss_on && circuit == st.active_circuit) {
            const s32 dx = in.tlx - st.prev_world_x;
            const s32 dy = in.tly - st.prev_world_y;
            if (std::abs(dx) >= std::abs(dy) && std::abs(dx) > 64)
                entry_door = dx > 0 ? CompanionDoor::Left : CompanionDoor::Right;
            else if (std::abs(dy) > 64)
                entry_door = dy > 0 ? CompanionDoor::Top : CompanionDoor::Bottom;
            else
                entry_door = CompanionDoor::Top;
        } else {
            entry_door = CompanionDoor::Top;
        }

        st.active_circuit = circuit;
        st.active_wave = wave;
        st.trans_door = 0;
        st.room_flags = u8(season & kRoomSeasonMask); // clears boss/bonus flags, latches current season
        for (auto& l : st.lobs) l = {};

        int stagger = 0;
        const bool someone_in_game = player_in_game(m, 0, in) || player_in_game(m, 1, in);
        for (int i = 0; i < kCompanionSlots; ++i) {
            const bool staged_player = extra_player_slot_human(m, i) ? someone_in_game : player_in_game(m, i, in);
            if (!st.config[i].enabled || !staged_player) {
                const u16 keep_kills = st.actors[i].kills;
                const u16 keep_deaths = st.actors[i].deaths;
                st.actors[i] = {};
                st.actors[i].kills = keep_kills;
                st.actors[i].deaths = keep_deaths;
                continue;
            }
            auto& a = st.actors[i];
            const u16 keep_kills = a.kills;
            const u16 keep_deaths = a.deaths;
            a = {};
            a.kills = keep_kills;
            a.deaths = keep_deaths;
            a.strafe_sign = u8(i & 1);
            stage_companion_at_door(m, st, i, a, in, entry_door, u16(6 + stagger * 12), false);
            ++stagger;
        }
        if (stagger > 0) {
            s32 gx = 0, gy = 0;
            in.door_world_pos(entry_door, gx, gy);
            // Only synthesize metallic gate cue when no real retail gate object plays DOOR1 itself
            if (!retail_gate_exists_near(m, entry_door, gx, gy)) play_cmp_sfx(m, kSfxGate, 0);
        }
    }

    // Track boss alive -> dying transition so companions immediately react & celebrate cleanly
    if (in.boss_on) {
        for (int e = 0; e < in.enemy_count; ++e) {
            if (in.enemies[e].is_boss) { st.room_flags |= kRoomBossAlive; break; }
        }
    }
    if (in.boss_dying && !(st.room_flags & kRoomBossCelebrated)) {
        st.room_flags |= kRoomBossCelebrated;
        // Immediately cease any queued bursts across all companions when the boss dies
        for (int i = 0; i < kCompanionSlots; ++i) {
            st.actors[i].burst_rem = 0;
            st.actors[i].burst_cd = 0;
        }
    }

    st.last_gamestate = gs;
    if (st.door_open_ticks > 0) --st.door_open_ticks;

    // Advance arcing lobbed shells & boomerang visuals
    for (auto& l : st.lobs) {
        if (!l.active) continue;
        ++l.tick;
        const int T = std::max<int>(1, l.max_ticks);
        if (l.kind == 0) {
            // Parabolic grenade/bomb flight -> retail WPN3 detonation + mini shards!
            l.wx_q8 = l.sx_q8 + s32(s64(l.tx_q8 - l.sx_q8) * l.tick / T);
            l.wy_q8 = l.sy_q8 + s32(s64(l.ty_q8 - l.sy_q8) * l.tick / T);
            if (l.tick >= l.max_ticks) {
                const auto& w = companion_weapon(l.char_id);
                const u16 var_tag = u16(kCompanionWeaponTagBase | (l.char_id & 0x7fu));
                const s32 lx = l.tx_q8 >> 8, ly = l.ty_q8 >> 8;
                const u8 sflags = u8(kVarSecondary | kVarCompanionFlag);
                const u8 spad = u8(l.slot & 7);
                queue_cmp_spawn(m, VariantSpawnKind::Blast, var_tag, l.owner, lx, ly, 1, 0, 0, sflags, spad);
                if (w.blast_blasts >= 2) {
                    const int off = 14;
                    queue_cmp_spawn(m, VariantSpawnKind::Blast, var_tag, l.owner, lx + off, ly, 1, 0, 0, sflags, spad);
                }
                if (w.blast_frags > 0) {
                    const int nf = std::min<int>(w.blast_frags, 4);
                    const s32 spd = 22 << 14;
                    for (int k = 0; k < nf; ++k) {
                        const int ang = (k * 360 / nf) + int(m.frame_number * 17 % 360);
                        const s32 vx = s32((s64(cos_q15(ang)) * spd) / 32767);
                        const s32 vy = s32((s64(sin_q15(ang)) * spd) / 32767);
                        queue_cmp_spawn(m, VariantSpawnKind::Fragment, var_tag, l.owner, lx, ly, 12, vx, vy, sflags, spad);
                    }
                }
                play_cmp_sfx(m, kSfxExp1, 10);
                l.active = 0;
            }
        } else {
            // Boomerang out-and-back visual synced with companion return arc
            const int half = std::max<int>(1, T / 2);
            if (l.tick <= half) {
                l.wx_q8 = l.sx_q8 + s32(s64(l.tx_q8 - l.sx_q8) * l.tick / half);
                l.wy_q8 = l.sy_q8 + s32(s64(l.ty_q8 - l.sy_q8) * l.tick / half);
            } else {
                const auto& owner_a = st.actors[l.slot % kCompanionSlots];
                const s32 rx = (owner_a.state == u8(CompanionPhase::Active)) ? owner_a.wx_q8 : l.sx_q8;
                const s32 ry = (owner_a.state == u8(CompanionPhase::Active)) ? owner_a.wy_q8 : l.sy_q8;
                const int b = l.tick - half;
                const int rem = std::max<int>(1, T - half);
                l.wx_q8 = l.tx_q8 + s32(s64(rx - l.tx_q8) * b / rem);
                l.wy_q8 = l.ty_q8 + s32(s64(ry - l.ty_q8) * b / rem);
            }
            if (l.tick >= l.max_ticks) l.active = 0;
        }
    }

    const bool any_player_in_game = player_in_game(m, 0, in) || player_in_game(m, 1, in);
    int active_count = 0;
    for (int i = 0; i < kCompanionSlots; ++i) {
        if (st.config[i].enabled && any_player_in_game) ++active_count;
    }

    for (int i = 0; i < kCompanionSlots; ++i) {
        if (!st.config[i].enabled) continue;
        auto& a = st.actors[i];
        if (a.invuln_timer > 0) --a.invuln_timer;
        if (a.fire_cd > 0) --a.fire_cd;
        if (extra_player_slot_human(m, i) && m.xplayers.p[i - kExtraPlayerFirstSlot].rapid) {   // rapid fire: twice the cadence
            if (a.fire_cd > 0) --a.fire_cd;
            if (a.burst_cd > 1) --a.burst_cd;
        }

        switch (CompanionPhase(a.state)) {
        case CompanionPhase::Inactive:
            // Deploy all enabled companions once any human player is in the game (solo 1P can run 2 companions!).
            if (any_player_in_game) {
                const bool buying_back = extra_player_slot_human(m, i) && m.xplayers.p[i - kExtraPlayerFirstSlot].continues;
                stage_companion_at_door(m, st, i, a, in, CompanionDoor::Top, u16(4 + i * 12), buying_back);
            }
            break;

        case CompanionPhase::DoorWait: {
            const CompanionDoor d = CompanionDoor(a.door);
            s32 gx = 0, gy = 0;
            in.door_world_pos(d, gx, gy);
            queue_retail_gate_open(m, d, 12, gx, gy);
            if (a.state_timer > 0) --a.state_timer;
            if (a.transit_step < 255u) ++a.transit_step;
            // Wait until BOTH stagger timer expires AND the real steel door has slid open (with safety cap)
            if (a.state_timer == 0 && (is_retail_gate_open(m, d, gx, gy) || a.transit_step >= 26u)) {
                a.state = u8(CompanionPhase::Entering);
                a.state_timer = 0;
                a.transit_step = 0;
            }
            break;
        }

        case CompanionPhase::Entering: {
            // Two-phase entry: step STRAIGHT through the doorway aperture first (zero jamb clipping!)
            // while holding the real steel gate open, then fan smoothly onto the arena floor guns blazing!
            const CompanionDoor d = CompanionDoor(a.door);
            const s32 fx = a.wx_q8 >> 8, fy = a.wy_q8 >> 8;
            const bool cleared_lip =
                (d == CompanionDoor::Top)    ? (fy >= in.floor_y0 + 10) :
                (d == CompanionDoor::Left)   ? (fx >= in.floor_x0 + 14) :
                (d == CompanionDoor::Right)  ? (fx <= in.floor_x1 - 14) :
                                               (fy <= in.floor_y1 - 10);
            if (!cleared_lip) {
                s32 gx = 0, gy = 0;
                in.door_world_pos(d, gx, gy);
                queue_retail_gate_open(m, d, 8, gx, gy);
            }
            s32 steer_tx = in.tlx + s32(a.entry_target_x);
            s32 steer_ty = in.tly + s32(a.entry_target_y);
            if (!cleared_lip) {
                if (d == CompanionDoor::Top)         { steer_tx = fx; steer_ty = in.floor_y0 + 18; }
                else if (d == CompanionDoor::Left)   { steer_tx = in.floor_x0 + 22; steer_ty = fy; }
                else if (d == CompanionDoor::Right)  { steer_tx = in.floor_x1 - 22; steer_ty = fy; }
                else                                 { steer_tx = fx; steer_ty = in.floor_y1 - 18; }
            }
            const s32 final_dx = ((in.tlx + s32(a.entry_target_x)) << 8) - a.wx_q8;
            const s32 final_dy = ((in.tly + s32(a.entry_target_y)) << 8) - a.wy_q8;
            const s32 final_dist = s32(isqrt32(u64(s64(final_dx) * final_dx + s64(final_dy) * final_dy)));
            constexpr s32 kEntrySpd = 470;
            if ((cleared_lip && final_dist <= kEntrySpd * 2) || ++a.state_timer > 80) {
                s32 cx = clampi(a.wx_q8 >> 8, in.floor_x0 + 6, in.floor_x1 - 6);
                s32 cy = clampi(a.wy_q8 >> 8, in.floor_y0 + 6, in.floor_y1 - 6);
                in.clamp_out_of_pit(cx, cy, 8);
                a.wx_q8 = cx << 8; a.wy_q8 = cy << 8;
                a.state = u8(CompanionPhase::Active);
                a.state_timer = 0;
                a.just_entered = 1;
                a.anchor_x = s16(clampi(cx - in.tlx, 56, 480));
                a.anchor_y = s16(clampi(cy - in.tly, 56, 200));
            } else {
                const s32 dx = (steer_tx << 8) - a.wx_q8;
                const s32 dy = (steer_ty << 8) - a.wy_q8;
                const s32 dist = std::max<s32>(1, s32(isqrt32(u64(s64(dx) * dx + s64(dy) * dy))));
                const s32 wvx = s32(s64(dx) * kEntrySpd / dist);
                const s32 wvy = s32(s64(dy) * kEntrySpd / dist);
                a.vx_q8 += (wvx - a.vx_q8) * 3 / 8;
                a.vy_q8 += (wvy - a.vy_q8) * 3 / 8;
                a.wx_q8 += a.vx_q8;
                a.wy_q8 += a.vy_q8;
                const int mdeg = iatan2_q4(a.vy_q8, a.vx_q8);
                a.move_dir8 = q4_to_dir8_hyst(mdeg, a.move_dir8, 160);
                a.steer_deg_q4 = u16(mdeg);
                a.leg_anim_q8 = u16(a.leg_anim_q8 + 150);

                // Once boots clear onto the arena floor, engage enemies immediately while finishing the stride!
                const s32 nfx = a.wx_q8 >> 8, nfy = a.wy_q8 >> 8;
                const bool on_floor = (nfx >= in.floor_x0 + 8 && nfx <= in.floor_x1 - 8 &&
                                       nfy >= in.floor_y0 + 10 && nfy <= in.floor_y1 - 8);
                if (extra_player_slot_human(m, i) && !m.xplayers_autopilot) {
                    a.aim_dir8 = a.move_dir8;
                    a.aim_deg_q4 = u16(mdeg);
                } else if (on_floor && in.enemy_count > 0 && !in.boss_dying) {
                    step_companion_aim_and_fire(m, st, i, a, st.config[i], in, active_count, false);
                } else {
                    a.aim_dir8 = a.move_dir8;
                    a.aim_deg_q4 = u16(mdeg);
                }
            }
            break;
        }

        case CompanionPhase::Active: {
            // Fair-contact death check first
            const bool shielded = extra_player_slot_human(m, i) && m.xplayers.p[i - kExtraPlayerFirstSlot].shield;
            if (!shielded && check_companion_hit(a, in)) {
                a.state = u8(CompanionPhase::Dying);
                a.state_timer = 0;
                a.vx_q8 = 0; a.vy_q8 = 0;
                a.burst_rem = 0; a.burst_cd = 0;
                a.death_mirror = u8(next_rng(st) & 1u);
                a.just_died = 1;
                if (a.deaths < 0xffffu) ++a.deaths;
                play_cmp_sfx(m, kSfxHurt, 8);
                break;
            }
            if (extra_player_slot_human(m, i) && !m.xplayers_autopilot)
                step_companion_human(m, st, i, a, st.config[i], in, m.xplayers.p[i - kExtraPlayerFirstSlot].input, true);   // a person may fire at anything, as P1/P2 do
            else
                step_companion_ai(m, st, i, a, st.config[i], in, active_count);
            break;
        }

        case CompanionPhase::Dying:
            // Play full 24-frame PDTH1..PDTH24 animation at 2 ticks per frame (48 frames)
            if (++a.state_timer >= 48) {
                const bool human = extra_player_slot_human(m, i);
                if (human && !extra_players_lose_life(m, i)) break;   // out of lives: the slot is the roster's again
                a.state = u8(CompanionPhase::DeadWait);
                // ~6.0 second time penalty (330 frames @ 54.7 Hz); instant revive on room clear or boss death!
                // A player with lives left is back in about 1.3 s, like a retail contestant.
                a.state_timer = (in.boss_dying || (in.exit_arrow && in.enemy_count == 0)) ? 0 : (human ? 70 : 330);
            }
            break;

        case CompanionPhase::DeadWait:
            if (!any_player_in_game) {
                const u16 keep_k = a.kills, keep_d = a.deaths;
                a = {};
                a.kills = keep_k; a.deaths = keep_d;
                break;
            }
            if ((in.exit_arrow && in.enemy_count == 0) || in.boss_dying) {
                a.state_timer = 0; // Room cleared or boss defeated: instant revive!
            } else if (a.state_timer > 0) {
                --a.state_timer;
            }
            if (a.state_timer == 0) {
                const CompanionDoor d = choose_safest_respawn_door(m, in);
                stage_companion_at_door(m, st, i, a, in, d, 4, true);
                a.just_respawned = 1;
                s32 gx = 0, gy = 0;
                in.door_world_pos(d, gx, gy);
                if (!retail_gate_exists_near(m, d, gx, gy)) play_cmp_sfx(m, kSfxGate, 8);
            }
            break;

        case CompanionPhase::RoomClearExit:
            if (extra_player_slot_human(m, i) && !m.xplayers_autopilot)
                step_companion_human(m, st, i, a, st.config[i], in, m.xplayers.p[i - kExtraPlayerFirstSlot].input, false);
            else
                step_companion_ai(m, st, i, a, st.config[i], in, active_count);
            break;
        }
    }

    // Subtle local grunt/hulk aggro pull so companions share real frontline heat
    apply_local_enemy_aggro(m, st, in);
}

void companions_render(Machine& m) {
    if (!companions_combat_state(m)) return;
    const auto& st = m.companions;
    if (st.empty()) return;

    if (m.pens.size() >= 4096 &&
        (m.pens[std::size_t(kCompanionFxBank) * 64u + 1] != 0x080A10u ||
         m.pens[std::size_t(kCompanionFxBank) * 64u + 3] != 0xFFFFFFu))
        companions_install_fx_palette(m);

    const u32 tl = rl32(m, kWorldTL);
    const s32 tlx = s16(tl & 0xffffu);
    const s32 tly = s16((tl >> 16) & 0xffffu);

    // Top & side doorway aperture geometry for seamless behind-door & behind-lintel clipping
    const u32 wyx = rl32(m, kWaveYX);
    const s32 oy = s16((wyx >> 16) & 0xffffu);
    const bool wide = enhanced_scene(m);
    const s32 gate_margin = rb8(m, kGateWideFlg) ? 45 : 0;
    int top_x0 = VIS_MINX + (wide ? 237 : 165) - gate_margin;
    int top_x1 = top_x0 + 72 + 2 * gate_margin;
    int top_y_lintel = VIS_MINY + ((oy > tly - 40 && oy < tly + 240) ? int(oy - tly + 14) : 14);
    const int floor_top_sy = VIS_MINY + ((oy > tly - 40 && oy < tly + 240) ? int(oy - tly + 46) : 46);
    const int floor_bot_sy = VIS_MINY + 216;
    const int floor_lft_sx = VIS_MINX + 42;
    const int floor_rgt_sx = VIS_MINX + (wide ? 494 : 358);
    // Refine top gate aperture from live retracting KEEP_TOPL_GATE / KEEP_TOPR_GATE leaves when in view!
    if (const u32 tl_gate = rl32(m, kGateKeepTopL), tr_gate = rl32(m, kGateKeepTopR);
        valid_obj_addr(tl_gate) && valid_obj_addr(tr_gate) &&
        (rw16(m, tl_gate + OFLAGS) & 0x8000u) && (rw16(m, tr_gate + OFLAGS) & 0x8000u)) {
        const int lx = s16(rw16(m, tl_gate + OXPOS)), lw = int(rw16(m, tl_gate + OSIZEX));
        const int rx = s16(rw16(m, tr_gate + OXPOS)), ly = s16(rw16(m, tl_gate + OYPOS));
        if (ly >= tly - 12 && ly <= tly + 240 && rx > lx && rx - lx <= 240) {
            top_x0 = VIS_MINX + (lx + lw - tlx);
            top_x1 = VIS_MINX + (rx - tlx) - 1;
            top_y_lintel = VIS_MINY + (ly - tly);
        }
    }
    int lft_clip_x0 = VIS_MINX + 36;
    int rgt_clip_x1 = VIS_MINX + (wide ? 500 : 364);
    if (const u32 lg = rl32(m, kGateKeepLeft); valid_obj_addr(lg) && (rw16(m, lg + OFLAGS) & 0x8000u)) {
        const int gx = s16(rw16(m, lg + OXPOS)), gw = int(rw16(m, lg + OSIZEX));
        if (gx >= tlx && gx <= tlx + 96) lft_clip_x0 = VIS_MINX + ((gw <= 8 ? gx - 16 : gx + gw) - tlx);
    }
    if (const u32 rg = rl32(m, kGateKeepRight); valid_obj_addr(rg) && (rw16(m, rg + OFLAGS) & 0x8000u)) {
        const int gx = s16(rw16(m, rg + OXPOS)), gw = int(rw16(m, rg + OSIZEX));
        const int max_x = tlx + (wide ? 548 : 412);
        if (gx >= max_x - 96 && gx <= max_x) rgt_clip_x1 = VIS_MINX + ((gw <= 8 ? gx + gw + 16 : gx - 1) - tlx);
    }

    const bool skip_raster = m.skip_presentation_pixels && m.skip_frame_pixels;

    // 1. Beams (sniper sightlines, proton streams, repulsors, lightning arcs, devil lasers)
    if (!skip_raster) {
        for (const auto& b : st.beams) {
            if (!b.active) continue;
            const u16 base = u16(kCompanionFxBank << 6);
            const u16 col = u16(base | nearest_fx_pen(m, b.rgb));
            const u16 core = (b.kind == 3) ? col : u16(base | 3u);
            draw_fx_beam(m, VIS_MINX + b.x0, VIS_MINY + b.y0, VIS_MINX + b.x1, VIS_MINY + b.y1,
                         col, core, b.width, b.kind, b.life, b.max_life, u32(m.frame_number * 67u + u32(b.slot) * 19u));
        }
    }

    // 2. Prepare Y-sorted companion bodies.
    const bool has_motion = m.presentation_motion.size() >= Machine::motion_tag_count &&
                            m.presentation_motion_ext.size() >= Machine::motion_tag_count;
    const s32 cam_delta_x = m.presentation_camera.valid ? (m.presentation_camera.x - tlx) : 0;
    const s32 cam_delta_y = m.presentation_camera.valid ? (m.presentation_camera.y - tly) : 0;
    const auto update_q8_motion = [&](Machine::CompanionMotionHist& hist, s32 px_q8, s32 py_q8,
                                      u16 tag, float draw_order, bool allow_glide) -> u16 {
        const double rx = double(px_q8 >> 8);
        const double ry = double(py_q8 >> 8);
        u16 out_tag = Machine::static_foreground_tag;
        if (has_motion && allow_glide) {
            const bool contiguous = hist.valid && hist.last_frame + 1 == m.frame_number;
            const bool moved = contiguous && (px_q8 != hist.prev_x_q8 || py_q8 != hist.prev_y_q8);
            const bool just_stopped = contiguous && !moved &&
                                      (std::abs(rx - hist.disp_x) > 1e-4 || std::abs(ry - hist.disp_y) > 1e-4);
            if (moved) {
                const double raw_dx = double(px_q8 - hist.prev_x_q8) / 256.0;
                const double raw_dy = double(py_q8 - hist.prev_y_q8) / 256.0;
                if (std::abs(raw_dx) <= 16.0 && std::abs(raw_dy) <= 16.0) {
                    const float ex = float(u32(px_q8) & 0xffu) / 256.f - 0.5f;
                    const float ey = float(u32(py_q8) & 0xffu) / 256.f - 0.5f;
                    const double tx = rx + double(ex);
                    const double ty = ry + double(ey);
                    float sx = float(tx - hist.disp_x);
                    float sy = float(ty - hist.disp_y);
                    if (std::abs(sx) > 16.f || std::abs(sy) > 16.f) {
                        sx = float(raw_dx);
                        sy = float(raw_dy);
                    }
                    m.presentation_motion[tag] = {sx, sy, 1.f, 0.f};
                    m.presentation_motion_ext[tag] = {ex, ey, draw_order, 0.f};
                    hist.disp_x = tx;
                    hist.disp_y = ty;
                    out_tag = tag;
                } else {
                    hist.disp_x = rx;
                    hist.disp_y = ry;
                }
            } else if (just_stopped && std::abs(rx - hist.disp_x) <= 2.0 && std::abs(ry - hist.disp_y) <= 2.0) {
                const float sx = float(rx - hist.disp_x);
                const float sy = float(ry - hist.disp_y);
                m.presentation_motion[tag] = {sx, sy, 1.f, 0.f};
                m.presentation_motion_ext[tag] = {0.f, 0.f, draw_order, 0.f};
                hist.disp_x = rx;
                hist.disp_y = ry;
                out_tag = tag;
            } else {
                hist.disp_x = rx;
                hist.disp_y = ry;
            }
        } else {
            hist.disp_x = rx;
            hist.disp_y = ry;
        }
        hist.prev_x_q8 = px_q8;
        hist.prev_y_q8 = py_q8;
        hist.last_frame = m.frame_number;
        hist.valid = true;
        return out_tag;
    };

    int order[kCompanionSlots];
    int order_n = 0;
    bool active_slot[kCompanionSlots]{};
    for (int i = 0; i < kCompanionSlots; ++i) {
        const auto ph = CompanionPhase(st.actors[i].state);
        if (st.config[i].enabled &&
            (ph == CompanionPhase::Entering || ph == CompanionPhase::Active ||
             ph == CompanionPhase::Dying || ph == CompanionPhase::RoomClearExit)) {
            order[order_n++] = i;
            active_slot[i] = true;
        }
    }
    for (int i = 0; i < kCompanionSlots; ++i) {
        if (!active_slot[i]) m.companion_motion_hist[std::size_t(i)] = {};
    }
    std::sort(order, order + order_n, [&](int a, int b) {
        return st.actors[a].wy_q8 < st.actors[b].wy_q8;
    });

    struct PreparedComp {
        int slot{};
        int foot_sx{}, foot_sy{}, anchor_sx{}, anchor_sy{};
        int clip_x0{}, clip_x1{}, clip_y0{};
        s32 comp_depth{};
        u16 motion_tag{};
        bool visible{};
        bool dying{};
    };
    PreparedComp prepared[kCompanionSlots]{};

    for (int oi = 0; oi < order_n; ++oi) {
        const int slot = order[oi];
        const auto& a = st.actors[slot];
        const auto ph = CompanionPhase(a.state);
        auto& pc = prepared[oi];
        pc.slot = slot;
        pc.dying = (ph == CompanionPhase::Dying);

        const int foot_world_y = int(a.wy_q8 >> 8);
        pc.comp_depth = Machine::pack_sprite_depth(pc.dying ? 132 : 159, foot_world_y);

        // Keep sub-pixel continuity across invulnerability blink frames too.
        const s32 pw_x_q8 = a.wx_q8 + (cam_delta_x << 8);
        const s32 pw_y_q8 = a.wy_q8 + (cam_delta_y << 8);
        const u16 comp_tag = u16(Machine::companion_tag_base + slot);
        const float draw_ord = companion_draw_order(m, pc.comp_depth, oi, order_n);
        pc.motion_tag = update_q8_motion(m.companion_motion_hist[std::size_t(slot)],
                                         pw_x_q8, pw_y_q8, comp_tag, draw_ord,
                                         !pc.dying);
        if (pc.motion_tag == comp_tag) m.presentation_motion_ext[comp_tag][3] = float(pc.comp_depth);

        // Classic post-respawn invulnerability blink
        if (ph == CompanionPhase::Active && a.invuln_timer > 0 && ((a.invuln_timer / 3) & 1)) continue;

        pc.foot_sx = VIS_MINX + int((a.wx_q8 >> 8) - tlx);
        pc.foot_sy = VIS_MINY + int((a.wy_q8 >> 8) - tly);
        // Retail contestant frames have foot_row ~ +54 below the object origin (ay ~ -37, h ~ 20)
        pc.anchor_sx = pc.foot_sx;
        pc.anchor_sy = pc.foot_sy - 54;

        // Clip cleanly inside the doorway aperture while emerging from behind the wall/lintel
        // or crossing a vertical doorway corridor during room exit/entry.
        pc.clip_x0 = VIS_MINX;
        pc.clip_x1 = int(m.vram_w) - 1;
        pc.clip_y0 = VIS_MINY;
        if (ph == CompanionPhase::Entering) {
            if (a.door == u8(CompanionDoor::Top) && pc.foot_sy <= floor_top_sy + 6) {
                pc.clip_x0 = top_x0;
                pc.clip_x1 = top_x1;
                pc.clip_y0 = top_y_lintel;
            } else if (a.door == u8(CompanionDoor::Left) && pc.foot_sx <= floor_lft_sx + 10) {
                pc.clip_x0 = lft_clip_x0;
            } else if (a.door == u8(CompanionDoor::Right) && pc.foot_sx >= floor_rgt_sx - 10) {
                pc.clip_x1 = rgt_clip_x1;
            } else if (a.door == u8(CompanionDoor::Bottom) && pc.foot_sy >= floor_bot_sy - 4) {
                pc.clip_x0 = VIS_MINX + (wide ? 237 : 165);
                pc.clip_x1 = pc.clip_x0 + 72;
            }
        }
        if (pc.clip_x0 > pc.clip_x1) continue; // Steel door is still completely closed in front of companion!
        pc.visible = true;
    }

    // Draw companion bodies (legs + signature-weapon torso OR PDTH death)
    if (!skip_raster) {
        for (int oi = 0; oi < order_n; ++oi) {
            const auto& pc = prepared[oi];
            if (!pc.visible) continue;
            const int slot = pc.slot;
            const auto& a = st.actors[slot];
            const auto& cfg = st.config[slot];

            if (pc.dying) {
                const int df = clampi(int(a.state_timer / 2), 0, 23);
                blit_companion_frame(m, slot, kDeathHdr[df], pc.anchor_sx, pc.anchor_sy, a.death_mirror != 0, false,
                                     pc.clip_x0, pc.clip_x1, pc.clip_y0, Machine::static_foreground_tag, pc.comp_depth);
                continue;
            }

            // Legs (run cycle driven by distance moved, or planted stance when stationary)
            const bool moving = (std::abs(a.vx_q8) + std::abs(a.vy_q8)) > 48;
            const DirArt ldir = kDirArt[moving ? (a.move_dir8 & 7) : (a.aim_dir8 & 7)];
            const u32 legs_hdr = moving
                                     ? kRunLegsHdr[ldir.idx][(a.leg_anim_q8 >> 8) % 10u]
                                     : kStanceLegsHdr[ldir.idx];
            blit_companion_frame(m, slot, legs_hdr, pc.anchor_sx, pc.anchor_sy, ldir.mirror, true,
                                 pc.clip_x0, pc.clip_x1, pc.clip_y0, pc.motion_tag, pc.comp_depth);

            // Torso + Character's Signature Weapon Block (independently tracks 360-deg aim!)
            const auto& w = companion_weapon(cfg.char_id);
            const int blk = clampi(int(w.torso_block), 0, 5);
            const DirArt tdir = kDirArt[a.aim_dir8 & 7];
            const int recoil_idx = (a.recoil > 2) ? 1 : 0;
            const u32 torso_hdr = kTorsoHdr[blk][tdir.idx][recoil_idx];
            blit_companion_frame(m, slot, torso_hdr, pc.anchor_sx, pc.anchor_sy, tdir.mirror, false,
                                 pc.clip_x0, pc.clip_x1, pc.clip_y0, pc.motion_tag, pc.comp_depth);
            // Player 3/4's force field: a ring in their colour, blinking through its last second.
            if (extra_player_slot_human(m, slot)) {
                const u16 shield = m.xplayers.p[slot - kExtraPlayerFirstSlot].shield;
                if (shield && (shield > 55u || ((shield >> 2) & 1u))) {
                    constexpr int kRx = 17, kRy = 22;
                    const u16 ink = u16((kCompanionFxBank << 6) | companion_fx_slot_pen(slot));
                    const u16 hot = u16((kCompanionFxBank << 6) | 3u);
                    for (int dy = -kRy - 1; dy <= kRy + 1; ++dy)
                        for (int dx = -kRx - 1; dx <= kRx + 1; ++dx) {
                            const int in = dx * dx * kRy * kRy + dy * dy * kRx * kRx, r2 = kRx * kRx * kRy * kRy;
                            if (in > r2 * 112 / 100 || in < r2 * 88 / 100) continue;
                            const bool spark = ((dx + dy + int(shield)) & 15) < 3;
                            put_fx_px(m, pc.foot_sx + dx, pc.foot_sy - 17 + dy, spark ? hot : ink);
                        }
                }
            }
        }
    }

    // 3. Foreground arcing lobbed bombs & spinning boomerangs
    for (int li = 0; li < CompanionState::kMaxLobs; ++li) {
        const auto& l = st.lobs[li];
        if (!l.active) {
            m.companion_lob_motion_hist[std::size_t(li)] = {};
            continue;
        }
        s32 lob_y_q8 = l.wy_q8 + (cam_delta_y << 8);
        if (l.kind == 0) {
            const int t = l.tick, T = std::max<int>(1, l.max_ticks);
            const s32 arc_q8 = s32((36.0 * 4.0 * double(t) * double(T - t) / double(T * T)) * 256.0);
            lob_y_q8 -= arc_q8;
        }
        const s32 lob_x_q8 = l.wx_q8 + (cam_delta_x << 8);
        const u16 lob_tag = u16(Machine::companion_lob_tag_base + li);
        const float lob_ord = m.motion_max_draw_order + 16.f + float(li);
        const u16 motion_tag = update_q8_motion(m.companion_lob_motion_hist[std::size_t(li)],
                                                lob_x_q8, lob_y_q8, lob_tag, lob_ord, true);
        if (motion_tag == lob_tag) m.presentation_motion_ext[lob_tag][3] = float(Machine::kDepthHud);
        if (!skip_raster) draw_lob_sprite(m, l, tlx, tly, motion_tag);
    }
}

} // namespace stv::gsp
