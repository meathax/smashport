#pragma once
// Widescreen difficulty (Ruleset 21, 8 December 2026): NORMAL / HARD / INSANE, chosen when a
// game starts (Machine::difficulty). This table owns every number a difficulty changes;
// src/gsp/enhanced.cpp, variants.cpp and turrets.cpp read it. Classic 4:3 never reads it.
//
// The baseline is the Ruleset 20 game. NORMAL is that game with 15% more enemies arriving 15%
// faster, a little more speed and armour: the 325-item arsenal and turrets out-kill the 2.40x
// power the Ruleset 19 budgets were modelled for (docs/WIDESCREEN_BALANCE.md), so the old
// default sat below retail difficulty for a player who uses the pickups. INSANE replaces the
// former Insane Mode (6x enemies with four free companions): the screen is already at the
// 240-process limit, so more enemies only make rooms longer: it gets 2x enemies (3x measured
// 2.3-2.6x NORMAL's room time for +8% danger per frame) and spends the rest on speed, arrival
// rate, razors, tanks and a much leaner life economy. Bot-measured in Circuit 1 only
// (docs/WIDESCREEN_BALANCE.md); no difficulty is play-certified.
//
// AI companions (0-4, the player's choice in every difficulty) are priced by the same file:
// each one helps less than the one before, so the enemy tax and the score share taper. The tax
// is set below break-even on purpose (bots: +35/50/60/70% left a human exactly as likely to die
// as alone, so companions only cost score): companions make the run safer and the score smaller.
#include "stv/gsp/core.hpp"

namespace stv::gsp {

inline constexpr int kDifficultyCount = 3;
enum : u8 { kDifficultyNormal = 0, kDifficultyHard = 1, kDifficultyInsane = 2 };

struct DifficultyTuning {
    const char* name;
    u16 enemies_pct;            // wave budgets, percent of the Ruleset 20 stage tables
    u16 inflow;                 // solo arrival rate, percent: gang sizes, release cadence, opening grace
    u8  mega_chance;            // mega-swarm odds percent; 0 = base + (inflow - 100) / 4, at most 85
    u8  mega_ceiling;           // largest mega-swarm; 0 = min(96, 64 + (inflow - 100) / 2)
    u8  pincer_chance;          // flank gang odds percent
    u8  pincer_lo, pincer_span; // flank gang size: lo .. lo + span - 1
    u8  speed_pct[3];           // DO_DIFF walk speed by circuit, percent of retail
    u8  tank_speed_pct[3];
    u32 speed_cap[2];           // 16.16 px/frame: circuits 1-2 of the first season, then later
    u16 hp_pct;                 // Fatman / tank hits
    u16 razor_hp_pct;
    u16 razor_speed_pct;
    u16 boss_pct;               // boss armour (shot contacts needed), percent
    u8  tank_burst;             // extra shots per tank burst
    u8  tank_fast;              // frames cut from the cannonball interval (floor 4)
    u8  award_pct[2];           // kill award, percent of the retail points: solo, co-op
    u16 bonus_pct;              // room-clear and chain bonuses
    u8  life_steps;             // one score extra life per this many retail 1,500,000 steps
    u8  extra_man_keep, extra_man_of;   // extra-man icons that grant the life: keep of every `of`
    u8  continue_pct[3];        // score lost to the 1st, 2nd, 3rd+ continue
    u32 continue_min, continue_max;
    u8  ammo_pct;               // special weapon charges per meter segment
    u8  turrets;                // live turret cap
    u8  tier_shift;             // variant tier stage added (richer Powerful / Ultra odds)
};

inline constexpr DifficultyTuning kDifficulty[kDifficultyCount] = {
    {"NORMAL", 115, 115, 0, 0, 55, 12, 11, {122, 128, 132}, {112, 116, 120}, {118000u, 126000u},
     110, 100, 100, 115, 0, 0, {19, 16}, 100, 1, 1, 1, {15, 25, 35}, 100000u, 1500000u, 100, 8, 0},
    {"HARD", 150, 150, 0, 0, 70, 16, 13, {127, 133, 137}, {114, 118, 122}, {124500u, 131000u},
     135, 125, 105, 150, 1, 1, {22, 18}, 150, 2, 3, 4, {20, 30, 40}, 150000u, 3000000u, 90, 6, 0},
    {"INSANE", 200, 260, 95, 140, 90, 22, 17, {138, 141, 143}, {120, 124, 128}, {141000u, 141000u},
     160, 150, 112, 200, 2, 2, {18, 15}, 250, 4, 1, 2, {25, 40, 50}, 250000u, 6000000u, 100, 8, 1},
};

inline constexpr const DifficultyTuning& difficulty_tuning(u8 difficulty) {
    return kDifficulty[difficulty < kDifficultyCount ? difficulty : 0];
}
inline constexpr const char* difficulty_name(u8 difficulty) { return difficulty_tuning(difficulty).name; }

// NORMAL keeps the first two rooms of the game at the Ruleset 20 size (the warm-up).
inline constexpr u32 difficulty_budget_pct(u8 difficulty, u32 circuit, u32 wave, u32 season) {
    if (difficulty == kDifficultyNormal && circuit == 0 && season == 0 && wave <= 2) return 100;
    return difficulty_tuning(difficulty).enemies_pct;
}

// AI companions, by how many fight (0-4).
inline constexpr u16 kCompanionEnemyPct[5] = {100, 115, 125, 132, 140};   // enemy counts
inline constexpr u16 kCompanionInflow[5]   = {0, 30, 45, 55, 65};         // added arrival rate
inline constexpr u16 kCompanionScorePct[5] = {100, 80, 70, 62, 55};       // score a room pays
// Armour (specialist hits, razors, bosses): +15% per companion, whose shots reach bosses on a cadence.
inline constexpr u32 companion_armour(u32 v, u32 bots) { return bots ? (v * (20u + 3u * bots) + 10u) / 20u : v; }
inline constexpr u32 companion_enemies(u32 v, u32 bots) {
    return bots ? (v * kCompanionEnemyPct[bots < 4 ? bots : 4] + 50u) / 100u : v;
}

}  // namespace stv::gsp
