#pragma once
// Widescreen difficulty: NORMAL / HARD / INSANE, chosen when a game starts (Machine::difficulty).
// This table owns every number a difficulty changes; src/gsp/enhanced.cpp, variants.cpp and
// turrets.cpp read it. Classic 4:3 never reads it.
//
// Ruleset 30 (17 December 2026): NORMAL costs about as many lives as the Classic game (bot,
// solo), HARD and INSANE step up from it mainly with more enemies, and bosses die in about the
// time the Classic game takes on every difficulty. Kill awards rise as
// the budgets fall, so a room (and its extra lives) still pays the same. Evidence and the bot
// figures: docs/WIDESCREEN_BALANCE.md.
//
// AI companions (0-4, the player's choice in every difficulty) are priced by the same file: each
// one helps less than the one before, so the enemy tax and the score share taper. Ruleset 30
// halved the tax; companions make the run safer and the score smaller.
#include "stv/gsp/core.hpp"

namespace stv::gsp {

inline constexpr int kDifficultyCount = 3;
enum : u8 { kDifficultyNormal = 0, kDifficultyHard = 1, kDifficultyInsane = 2 };

struct DifficultyTuning {
    const char* name;
    u16 enemies_pct;            // wave budgets, percent of the stage tables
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
    u16 boss_pct;               // boss armour against kBossArmourPct, percent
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
    {"NORMAL", 60, 75, 20, 0, 28, 8, 7, {108, 111, 114}, {105, 107, 109}, {108000u, 114000u},
     80, 80, 95, 100, 0, 0, {36, 30}, 100, 1, 1, 1, {15, 25, 35}, 100000u, 1500000u, 100, 8, 0},
    {"HARD", 100, 115, 33, 0, 40, 10, 9, {110, 113, 116}, {106, 108, 110}, {110000u, 116000u},
     88, 88, 97, 100, 0, 0, {33, 28}, 150, 2, 3, 4, {20, 30, 40}, 150000u, 3000000u, 100, 8, 0},
    {"INSANE", 145, 170, 50, 90, 55, 14, 12, {113, 116, 119}, {107, 109, 111}, {113000u, 119000u},
     96, 96, 100, 100, 1, 1, {25, 21}, 250, 4, 1, 2, {25, 40, 50}, 250000u, 6000000u, 100, 8, 1},
};

inline constexpr const DifficultyTuning& difficulty_tuning(u8 difficulty) {
    return kDifficulty[difficulty < kDifficultyCount ? difficulty : 0];
}
inline constexpr const char* difficulty_name(u8 difficulty) { return difficulty_tuning(difficulty).name; }

// NORMAL opens with two smaller rooms (the warm-up).
inline constexpr u32 kWarmUpPct = 50;
inline constexpr u32 difficulty_budget_pct(u8 difficulty, u32 circuit, u32 wave, u32 season) {
    if (difficulty == kDifficultyNormal && circuit == 0 && season == 0 && wave <= 2) return kWarmUpPct;
    return difficulty_tuning(difficulty).enemies_pct;
}

// A record's count at a budget percent: rounded, and never down to nothing (a room's only tank stays).
inline constexpr u32 scaled_count(u32 n, u32 pct) {
    const u32 v = (n * pct + 50u) / 100u;
    return n && !v ? 1u : v;
}

// AI companions, by how many fight (0-4).
inline constexpr u16 kCompanionEnemyPct[5] = {100, 107, 112, 116, 120};   // enemy counts
inline constexpr u16 kCompanionInflow[5]   = {0, 15, 23, 28, 33};         // added arrival rate
inline constexpr u16 kCompanionScorePct[5] = {100, 80, 70, 62, 55};       // score a room pays
// Armour (specialist hits, razors): +7.5% per companion.
inline constexpr u32 companion_armour(u32 v, u32 bots) { return bots ? (v * (40u + 3u * bots) + 20u) / 40u : v; }
inline constexpr u32 companion_enemies(u32 v, u32 bots) {
    return bots ? (v * kCompanionEnemyPct[bots < 4 ? bots : 4] + 50u) / 100u : v;
}

// Widescreen players 3 and 4 (docs/FOUR_PLAYER.md). One or two retail players plus the joined
// extras count as a team of 2-4 humans: two humans use the co-op column above, and each human past
// two adds, per difficulty (NORMAL, HARD, INSANE), arrival rate (on top of co-op's +60), enemies,
// armour (+7.5% per human, as an AI companion), kill award (each player's share of a room stays
// near the two-player pace) and boss endurance (kExtraHumanBossPct, below).
inline constexpr u16 kExtraHumanInflow[kDifficultyCount][3]   = {{0, 45, 90}, {0, 55, 95}, {0, 65, 100}};
inline constexpr u16 kExtraHumanEnemyPct[kDifficultyCount][3] = {{100, 110, 120}, {100, 113, 124}, {100, 115, 126}};
// Protection includes the door animation. Leave time to steer clear of the denser
// flanks on re-entry, particularly when INSANE waves fill the floor.
inline constexpr u16 kExtraHumanRespawnGrace[kDifficultyCount] = {145, 165, 190};
inline constexpr u16 kExtraHumanAwardPct[3] = {100, 115, 128};
inline constexpr u32 extra_human_enemies(u32 v, u8 difficulty, u32 extra) {
    return extra ? (v * kExtraHumanEnemyPct[difficulty < kDifficultyCount ? difficulty : 0][extra < 2 ? extra : 2] + 50u) / 100u : v;
}

// Boss endurance: player shot contacts a boss takes for each one that counts, percent of retail.
// Set with tools/lockstep/boss_trial.cpp so a boss lasts about as long as in Classic against the
// Widescreen fire rate and arsenal. Companions do not toughen bosses.
enum : u8 { kBossMutoid = 0, kBossScarface = 1, kBossCobra = 2, kBossFinalMutoid = 3, kBossCount = 4 };
inline constexpr u16 kBossArmourPct[kBossCount][2] = {   // solo, co-op
    {116, 130}, {118, 114}, {135, 115}, {112, 118},
};
// Percent of the co-op value with players 3/4 in the fight (two, three, four humans), so a boss lasts
// about as long as against two (stv_boss_trial: a flat +20% a human made Mutoid Man 40-70% longer).
inline constexpr u16 kExtraHumanBossPct[kBossCount][3] = {
    {100, 100, 100}, {100, 115, 125}, {100, 120, 125}, {100, 120, 140},
};
inline constexpr u32 boss_armour_pct(u32 boss, bool coop, u8 difficulty, u32 season) {
    const u32 pct = u32(kBossArmourPct[boss < kBossCount ? boss : 0][coop ? 1 : 0]) * difficulty_tuning(difficulty).boss_pct / 100u;
    return pct * (4u + season) / 4u;   // +25% per encore season
}

}  // namespace stv::gsp
