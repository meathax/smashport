#pragma once
// Widescreen-only AI Companions (up to 2 smart bodyguards; solo 1P, local 2P co-op and online rooms).
// 100% deterministic POD state serialized via optional trailer "CMP1" in src/gsp/state.cpp, so
// rollback netplay, drop-in snapshots and leaderboard replays carry them exactly. The roster is
// part of the run: a room uses its host's roster (fixed for the session) and a replay proof
// records every roster change (ReplayProof companion events). Excluded from Classic 4:3
// (reference_l8) and Attract Mode. Uses only imported retail ROM sprites + existing
// character pack art (zero new player/weapon sprites).
#include "stv/gsp/core.hpp"
#include <cstdint>

namespace stv::gsp {

struct Machine;

inline constexpr int kMaxCompanions = 4;     // up to 4 AI companions fight at once
inline constexpr int kMaxMenuCompanions = kMaxCompanions; // all four are the player's choice (game setup, ranked replays, online)
// Fighter bodies on the companion runtime: the 4 roster slots (AI companions) and, in Widescreen,
// slots 4/5 driven by human players 3/4 (extra_players.hpp). Players 3/4 never take a companion's slot.
inline constexpr int kCompanionSlots = kMaxCompanions + 2;
inline constexpr int kCompanionCharacterCount = 100; // 0 = The Contestant, 1..99 = kPack[0..98]

// Palette bank assignments inside Machine::pens (4096 entries = 64 banks of 64 pens).
// Retail Williams Y-unit PALRAM (32 palettes) occupies every bank with (bank & 3) in {0, 1}.
// Only banks with (bank & 3) in {2, 3} are guaranteed retail-free:
//   AI companions (slots 0..3): {42, 43, 46, 47}
//   Turrets (turrets.hpp):      {50, 51, 54, 58}
//   Companion FX:               59
//   Players 3/4 (slots 4..5):   {62, 63}
inline constexpr u16 kCompanionPalBanks[kMaxCompanions] = {42u, 43u, 46u, 47u};
inline constexpr u16 kCompanionFxBank = 59;      // bank 59 for beams, lob effects and shadows
inline constexpr u16 kExtraPlayerPalBaseBank = 62;
inline constexpr u16 companion_pal_bank(int slot) {
    return slot >= kMaxCompanions
               ? u16(kExtraPlayerPalBaseBank + ((slot - kMaxCompanions) & 1))
               : kCompanionPalBanks[slot & 3];
}
inline constexpr bool is_companion_pal_bank(u16 bank) {
    if (bank == kCompanionFxBank) return true;
    for (int i = 0; i < kCompanionSlots; ++i)
        if (companion_pal_bank(i) == bank) return true;
    return false;
}
static_assert((kCompanionFxBank < 64u) && ((kCompanionFxBank & 3u) >= 2u),
              "companion FX bank must be retail-free");
static_assert([]() constexpr {
    for (int i = 0; i < kCompanionSlots; ++i) {
        const u16 b = companion_pal_bank(i);
        if (b >= 64u || (b & 3u) < 2u || b == kCompanionFxBank) return false;
        for (int j = 0; j < i; ++j)
            if (companion_pal_bank(j) == b) return false;
    }
    return true;
}(), "companion palette banks must be retail-free and pairwise distinct");

// Disjoint variant-id tag range in VariantState/VariantSpawn for companion signature shots
// (keeps sizeof(VariantState) unchanged and never collides with Variant ids 0..325).
inline constexpr u16 kCompanionWeaponTagBase = 0x8000u;
inline constexpr u8 kVarCompanionFlag = 64;      // VariantSpawn/proc_flags bit identifying a companion shot

// CompanionSlotConfig::style of a slot driven by human player 3 or 4 (src/gsp/extra_players.cpp).
inline constexpr u8 kCompanionHumanStyle = 0x80;

enum class CompanionStyle : u8 {
    Balanced = 0,  // Adaptive smart AI: guards humans, hunts elites, flanks & clears crowds
    Count    = 1
};

inline constexpr int kCompanionStyleCount = int(CompanionStyle::Count);

inline const char* companion_style_name(u8) {
    return "BALANCED";
}

inline const char* companion_style_pitch(u8) {
    return "SMART ADAPTIVE COMBAT, RESCUE & CROWD CONTROL";
}

inline constexpr u32 companion_style_color(u8) {
    return 0x52E870u;
}

inline constexpr u32 companion_slot_color(int slot) {
    constexpr u32 kSlotColors[kCompanionSlots] = {
        0x38E0FFu, // Slot 0: cyan
        0x5CFF7Au, // Slot 1: lime
        0xFFB838u, // Slot 2: amber
        0xFF5CE6u, // Slot 3: magenta
        0xFF8C18u, // Player 3: orange (FX ramp pen 59)
        0xC070FFu  // Player 4: violet (FX ramp pen 56)
    };
    return kSlotColors[slot >= 0 && slot < kCompanionSlots ? slot : (slot & 3)];
}

// Pen of a body slot's colour inside kCompanionFxBank (companions_install_fx_palette).
inline constexpr u16 companion_fx_slot_pen(int slot) {
    return slot == kMaxCompanions ? 59u : slot == kMaxCompanions + 1 ? 56u : u16(5 + (slot & 3) * 3);
}

enum class CompanionPhase : u8 {
    Inactive      = 0,
    DoorWait      = 1,  // Staged behind entry door waiting for staggered spawn tick
    Entering      = 2,  // Sprinting cleanly through TOP (or matching) doorway onto floor
    Active        = 3,  // Full combat / dodging / 360-degree analog firing
    Dying         = 4,  // Playing character's real PDTH1..PDTH24 death animation
    DeadWait      = 5,  // Time-penalty respawn countdown (~6s) before re-entering via safe door
    RoomClearExit = 6   // Room cleared: holding center formation while old room scrolls offscreen
};

enum class CompanionDoor : u8 {
    Top = 0, Left = 1, Right = 2, Bottom = 3
};

struct CompanionSlotConfig {
    u8 enabled{};    // 0 = off, 1 = active
    u8 char_id{};    // 0..99 (characters.hpp index)
    u8 outfit{};     // 0..15 (outfits.hpp index when char_id == 0)
    u8 style{};      // 0 = AI (CompanionStyle::Balanced); kCompanionHumanStyle = driven by P3/P4 (extra_players.hpp)
};

struct CompanionBeam {
    u8 active{};
    u8 kind{};       // 1 = laser/rail, 2 = jagged proton/lightning, 3 = sightline, 4 = thick repulsor/solar
    u8 life{};
    u8 max_life{};
    u8 width{};
    u8 slot{};       // 0..5 body slot (4/5 = players 3/4)
    u8 pad[2]{};
    u32 rgb{};       // tint color
    s16 x0{}, y0{};  // screen-relative local coords (added to VIS_MINX / VIS_MINY)
    s16 x1{}, y1{};
};

struct CompanionLob {
    u8 active{};
    u8 kind{};       // 0 = arcing grenade/bomb, 1 = boomerang/thrown blade
    u8 slot{};       // 0..5 body slot (4/5 = players 3/4)
    u8 char_id{};    // 0..99 weapon spec owner
    u8 owner{};      // 0 = P1, 1 = P2 (for retail WPN3/WPN2 credit)
    u8 tick{};
    u8 max_ticks{};
    u8 hits{};       // blade pierce counter
    u32 rgb{};
    s32 sx_q8{}, sy_q8{}; // start world coords Q8.8
    s32 tx_q8{}, ty_q8{}; // target / apex world coords Q8.8
    s32 wx_q8{}, wy_q8{}; // current world coords Q8.8
    u16 last_hit_obj{};   // avoid double-hitting same enemy every frame
    u16 pad{};
};

struct CompanionActor {
    u8 state{};           // CompanionPhase
    u8 door{};            // CompanionDoor
    u8 move_dir8{};       // 0=S, 1=SW, 2=W, 3=NW, 4=N, 5=NE, 6=E, 7=SE
    u8 aim_dir8{};        // quantized 8-way torso sprite facing
    u8 recoil{};          // >0 during firing recoil cel
    u8 muzzle_flash{};    // >0 for host GPU muzzle flash light/brass this frame
    u8 death_mirror{};    // coin-flip mirror for PDTH animation
    u8 strafe_sign{};     // 0 = CW, 1 = CCW orbit bias
    u8 burst_rem{};       // remaining rounds in current burst
    u8 burst_cd{};        // ticks until next round in burst
    u8 decision_cd{};     // macro-goal re-evaluation cadence
    u8 aggro_guard{};     // human player slot (0 or 1) assigned to guard
    u16 state_timer{};    // ticks in current state (DoorWait / Dying / DeadWait)
    u16 invuln_timer{};   // post-entry / respawn blink invulnerability frames
    u16 fire_cd{};        // ticks until next volley
    u16 aim_deg_q4{};     // current 360-degree analog aim in 1/16 deg (0..5759; 0=E, 1440=S)
    u16 target_deg_q4{};  // desired 360-degree analog aim in 1/16 deg
    u16 leg_anim_q8{};    // distance-driven run leg phase
    u16 target_slot{};    // 1 + OBJLST slot of locked target (0 = none)
    u16 target_hold{};    // sticky hysteresis ticks on current target
    u16 phase{};          // shots fired counter (alternating barrels, hybrids, deterministic jitter)
    u16 kills{};          // kills credited to this companion
    u16 deaths{};         // deaths taken this run
    u16 entry_target_x{}; // local arena X target after walking through doorway
    u16 entry_target_y{}; // local arena Y target after walking through doorway
    u16 reserved{};       // initialize the alignment gap for byte-exact replay state
    s32 wx_q8{}, wy_q8{}; // world pixel coordinates in Q8.8 fixed point
    s32 vx_q8{}, vy_q8{}; // world velocity in Q8.8 fixed point
    s16 muzzle_lx{}, muzzle_ly{}; // last muzzle local screen position for host FX
    s16 aim_dx_q8{}, aim_dy_q8{}; // last firing unit vector Q8 for host directional muzzle light
    u8 just_died{};       // 1 on the exact frame death occurs (host blood/catchphrase hook)
    u8 just_entered{};    // 1 on the exact frame companion steps onto the floor (host taunt hook)
    u8 just_respawned{};  // 1 on the exact frame companion respawns (host comeback hook)
    u8 tactics_mode{};    // 0=Hold, 1=Kite, 2=Flank, 3=Weave, 4=Breakout, 5=Escort
    u8 dodge_commit{};    // ticks committed to current weave/breakout arc (prevents saddle flicker)
    u8 acquire_cd{};      // subtle 2-3 frame human reaction beat on distant target switches
    u8 idle_glance_cd{};  // calm perimeter-scan gaze shift timer during quiet moments
    u8 transit_step{};    // DoorWait wait-ticks (0 during RoomClearExit stationary hold)
    u16 steer_deg_q4{};   // smoothed continuous 360-deg analog movement heading (0..5759)
    u16 idle_look_q4{};   // calm idle watch angle
    s16 anchor_x{};       // local arena X of current drifting tactical pocket
    s16 anchor_y{};       // local arena Y of current drifting tactical pocket
};

struct CompanionState {
    static constexpr int kMaxBeams = 16;
    static constexpr int kMaxLobs = 12;

    // Slots 0..3: the AI roster. Slots 4/5: players 3/4 (style kCompanionHumanStyle). Snapshots
    // keep the CMP1 trailer layout of slots 0..3 and carry slots 4/5 in XPL1 (src/gsp/state.cpp).
    CompanionSlotConfig config[kCompanionSlots]{};
    CompanionActor actors[kCompanionSlots]{};
    CompanionBeam beams[kMaxBeams]{};
    CompanionLob lobs[kMaxLobs]{};

    u16 active_circuit{0xffffu};
    u16 active_wave{0xffffu};
    u16 last_gamestate{0};
    u16 door_open_ticks{0};   // visual top-door aperture hold during Room 1 / boss entry
    s16 prev_world_x{0};
    s16 prev_world_y{0};
    u8 room1_entered{0};      // 1 once current circuit's Map 1 door entry has launched
    u8 had_prev_room{0};
    u8 trans_door{0};         // latched outgoing exit door during ININTRO (1=L, 2=R, 3=T, 4=B)
    u8 room_flags{0};         // bits 0..3=active_season, bit4=boss_alive, bit5=boss_celebrated, bit6=bonus_exited
    u32 rng_state{0x434d5031u};
    u32 last_sfx_frame{0};
    u32 last_hurt_sfx_frame{0};

    int enabled_count() const {
        int n = 0;
        for (const auto& c : config) if (c.enabled) ++n;
        return n;
    }

    // AI companions only: slots driven by players 3 and 4 are people, not the companion tax.
    int ai_count() const {
        int n = 0;
        for (const auto& c : config) if (c.enabled && c.style != kCompanionHumanStyle) ++n;
        return n;
    }

    int active_count_for_players(u16 status_bits) const {
        if (status_bits != 0u && (status_bits & 3u) == 0u) return 0;
        return ai_count();
    }

    // Any AI companion configured (the roster; players 3/4 not counted).
    bool roster_enabled() const {
        for (int i = 0; i < kMaxCompanions; ++i) if (config[i].enabled) return true;
        return false;
    }

    bool empty() const {
        if (enabled_count() > 0) return false;
        for (const auto& a : actors) if (a.state != u8(CompanionPhase::Inactive)) return false;
        for (const auto& b : beams) if (b.active) return false;
        for (const auto& l : lobs) if (l.active) return false;
        return true;
    }
};

// Runtime API (src/gsp/companions.cpp)
void companions_reset(Machine& m, bool keep_config = true);
void companions_set_config(Machine& m, const CompanionSlotConfig (&cfg)[kMaxCompanions]);
void companions_clear_config(Machine& m);
// The one way a roster reaches the machine (local settings, a room's host roster, a replay's
// recorded roster): all slots off clears every companion, anything else replaces the roster.
// Idempotent, so applying it every frame equals applying it only when the roster changes.
void companions_apply_roster(Machine& m, const CompanionSlotConfig (&cfg)[kMaxCompanions]);
// Companions are fighting in a live game (not attract, title or a fixed page): the run is a
// COMPANIONS run for scoring from this point on.
bool companions_in_play(const Machine& m);
// Whether AI companions fought in the game being played, by the retail game-start rule the
// kill counter uses: a new game (intro after attract) starts clean, a continue does not. The
// player and the replay verifier both run this once after every frame, so both give a score
// the same tag.
// It also keeps what the leaderboard row shows for that game: the most companions that fought
// at once and the lowest difficulty in force while it was played (a run cannot claim a harder
// difficulty than every frame of it had).
struct CompanionRunWatch {
    bool used = false;     // companions fought since this game began
    bool active = false;   // a game is in progress
    u8 count = 0;          // most AI companions fighting at once in this game (0-4)
    u8 difficulty = 0;     // lowest Machine::difficulty since this game began
    void frame(const Machine& m);
};
void companions_install_fx_palette(Machine& m);
void companions_tick(Machine& m);
void companions_render(Machine& m);
void companions_note_kill(Machine& m, int slot);

} // namespace stv::gsp
