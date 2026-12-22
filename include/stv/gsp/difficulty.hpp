#pragma once
// Widescreen difficulty: NORMAL / HARD / INSANE, chosen when a game starts (Machine::difficulty).
// This table owns every number a difficulty changes; src/gsp/enhanced.cpp, variants.cpp and
// turrets.cpp read it. Classic 4:3 never reads it.
//
// Ruleset 34 (22 December 2026): alone, NORMAL costs about as many lives a room as the Classic game, HARD
// about 1.4 times and INSANE about twice that; two to four humans lose about three quarters as many
// each. Rooms get longer and their score bigger on the way up; every boss lasts about as long as in
// Classic. Measured room by room and over whole games with a bot that plays through the controls:
// docs/WIDESCREEN_BALANCE.md.
//
// Two numbers do most of the work. A gun fires at a fixed rate, so how many enemies a room holds
// (enemies_pct) sets how long it lasts, and how many stand on the floor at once (crowd_pct) sets how
// dangerous it is. Humans and AI companions (0-4, the player's choice in every difficulty) scale both.
#include "stv/gsp/core.hpp"

namespace stv::gsp {

inline constexpr int kDifficultyCount = 3;
enum : u8 { kDifficultyNormal = 0, kDifficultyHard = 1, kDifficultyInsane = 2 };

struct DifficultyTuning {
    const char* name;
    u16 enemies_pct[3];         // grunts, robots, orbs, snakes by circuit, percent of the stage tables
    u16 special_pct;            // tanks, Mr. Shrapnel and flying squads, percent of the stage tables
    u16 soft_cap;               // ordinary enemies a solo room holds in full; half of any past it are dropped
    u16 crowd_pct[3];           // enemies on the floor at once by circuit, percent of the stage limits
    u16 robot_pct;              // small robots against those two, percent
    u8  tanks[3];               // tanks on the floor at once on top of the retail limit, by circuit
    u8  shrapnel;               // and Mr. Shrapnels, circuits 2 and 3 (circuit 1's own limits follow crowd_pct)
    u16 razor_pct;              // razors per room, percent of the room plan
    u16 razor_wait_pct;         // time to the first razor and between them, percent of the plan
    u8  razor_more;             // razors alive at once on top of the plan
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
    u8  tank_burst[3];          // extra shots per tank burst, by circuit
    u8  tank_fast[3];           // frames cut from the cannonball interval (floor 4)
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
    {"NORMAL", {50, 52, 41}, 60, 1400, {47, 53, 43}, 88, {0, 0, 0}, 0, 60, 130, 0, 75, 20, 0, 20, 8, 7, {108, 111, 114}, {105, 107, 109}, {108000u, 114000u},
     80, 80, 95, 100, {1, 2, 3}, {1, 1, 2}, {36, 33}, 100, 1, 1, 1, {15, 25, 35}, 100000u, 1500000u, 100, 8, 0},
    {"HARD", {64, 66, 55}, 85, 1800, {57, 64, 58}, 90, {0, 1, 1}, 2, 110, 95, 1, 130, 33, 0, 28, 10, 9, {110, 113, 116}, {106, 108, 110}, {110000u, 116000u},
     88, 88, 97, 100, {2, 3, 4}, {2, 3, 3}, {33, 30}, 150, 2, 3, 4, {20, 30, 40}, 150000u, 3000000u, 100, 8, 0},
    {"INSANE", {76, 76, 70}, 125, 2100, {68, 68, 64}, 92, {1, 2, 2}, 5, 180, 70, 2, 170, 50, 90, 42, 14, 12, {113, 116, 119}, {107, 109, 111}, {113000u, 119000u},
     96, 96, 100, 100, {3, 5, 7}, {3, 4, 5}, {25, 23}, 250, 4, 1, 2, {25, 40, 50}, 250000u, 6000000u, 100, 8, 1},
};

inline constexpr const DifficultyTuning& difficulty_tuning(u8 difficulty) {
    return kDifficulty[difficulty < kDifficultyCount ? difficulty : 0];
}
inline constexpr const char* difficulty_name(u8 difficulty) { return difficulty_tuning(difficulty).name; }

// NORMAL opens with two smaller rooms (the warm-up).
inline constexpr u32 kWarmUpPct = 40;
inline constexpr u32 difficulty_budget_pct(u8 difficulty, u32 circuit, u32 wave, u32 season) {
    if (difficulty == kDifficultyNormal && circuit == 0 && season == 0 && wave <= 2) return kWarmUpPct;
    return difficulty_tuning(difficulty).enemies_pct[circuit < 2 ? circuit : 2];
}

// A record's count at a budget percent: rounded, and never down to nothing (a room's only tank stays).
inline constexpr u32 scaled_count(u32 n, u32 pct) {
    const u32 v = (n * pct + 50u) / 100u;
    return n && !v ? 1u : v;
}

// AI companions, by how many fight (0-4). Each one helps less than the one before, so every column
// tapers. With 1 / 2 / 3 / 4 a player loses about 0.7 / 0.6 / 0.5 / 0.5 of the solo lives a room, in
// rooms about two thirds as long, for this share of the score.
inline constexpr u16 kCompanionEnemyPct[5] = {100, 122, 140, 155, 168};     // enemy counts
inline constexpr u16 kCompanionInflow[5]   = {0, 30, 55, 80, 100};          // added arrival rate
inline constexpr u16 kCompanionScorePct[5] = {100, 80, 70, 62, 55};         // score a room pays
inline constexpr u16 kCompanionCooldownPct[5] = {100, 100, 110, 122, 135};  // time between a companion's shots
inline constexpr u16 kCompanionCrowdPct[kDifficultyCount][5] = {            // enemies on the floor at once; HARD
    {100, 138, 155, 162, 170}, {100, 118, 124, 125, 126}, {100, 110, 113, 115, 117}};   // and INSANE are near the process pool's limit
// Humans, one to four: enemies on the floor at once, and the wait between pickups (one lies on the
// floor at a time, so a team shares a faster supply).
inline constexpr u16 kHumanCrowdPct[kDifficultyCount][4] = {{100, 132, 148, 160}, {100, 112, 122, 130}, {100, 103, 109, 114}};
inline constexpr u16 kTeamPickupWaitPct[4] = {100, 70, 45, 25};
inline constexpr u16 kCoopEnemyPct = 160, kCoopSpecialistPct = 135, kCoopInflow = 60;   // two humans against one
// Armour (specialist hits, razors): +7.5% per companion.
inline constexpr u32 companion_armour(u32 v, u32 bots) { return bots ? (v * (40u + 3u * bots) + 20u) / 40u : v; }
// The tables above are for one human. The same companion is a smaller part of a bigger team, so what
// it changes is spread over the humans.
inline constexpr u32 companion_share(u32 pct, u32 humans) {
    const u32 n = humans ? humans : 1u;
    return pct >= 100u ? 100u + (pct - 100u) / n : 100u - (100u - pct) / n;
}
inline constexpr u32 companion_enemies(u32 v, u32 bots, u32 humans = 1) {
    return bots ? (v * companion_share(kCompanionEnemyPct[bots < 4 ? bots : 4], humans) + 50u) / 100u : v;
}
// A kill's points beside companions: the room pays their share of its score over its bigger counts.
inline constexpr u32 companion_award(u32 v, u32 bots, u32 humans = 1) {
    const u32 b = bots < 4 ? bots : 4;
    return b ? v * companion_share(kCompanionScorePct[b], humans) / companion_share(kCompanionEnemyPct[b], humans) : v;
}

// Widescreen players 3 and 4 (docs/FOUR_PLAYER.md). One or two retail players plus the joined
// extras count as a team of 2-4 humans: two humans use the co-op column above, and each human past
// two adds, per difficulty (NORMAL, HARD, INSANE), arrival rate (on top of co-op's +60), enemies,
// armour (+7.5% per human, as an AI companion), kill award (each player's share of a room stays
// near the two-player pace) and boss endurance (kExtraHumanBossPct, below).
inline constexpr u16 kExtraHumanInflow[kDifficultyCount][3]   = {{0, 45, 90}, {0, 55, 95}, {0, 65, 100}};
inline constexpr u16 kExtraHumanEnemyPct[3] = {100, 113, 127};
// Protection includes the door animation. Leave time to steer clear of the denser
// flanks on re-entry, particularly when INSANE waves fill the floor.
inline constexpr u16 kExtraHumanRespawnGrace[kDifficultyCount] = {145, 165, 190};
inline constexpr u16 kExtraHumanAwardPct[3] = {100, 122, 140};
inline constexpr u32 extra_human_enemies(u32 v, u32 extra) {
    return extra ? (v * kExtraHumanEnemyPct[extra < 2 ? extra : 2] + 50u) / 100u : v;
}

// Boss endurance: player shot contacts a boss takes for each one that counts, percent of retail.
// Set with tools/lockstep/boss_trial.cpp so a boss lasts about as long as in Classic against the
// Widescreen fire rate and arsenal. Companions do not toughen bosses: with them a fight takes about
// two thirds of the solo time, as a second player does in Classic.
enum : u8 { kBossMutoid = 0, kBossScarface = 1, kBossCobra = 2, kBossFinalMutoid = 3, kBossCount = 4 };
inline constexpr u16 kBossArmourPct[kBossCount][2] = {   // solo, co-op
    {132, 118}, {146, 138}, {128, 117}, {112, 104},
};
// Percent of the co-op value with players 3/4 in the fight (two, three, four humans), so a boss lasts
// about as long as against two.
inline constexpr u16 kExtraHumanBossPct[kBossCount][3] = {
    {100, 100, 100}, {100, 100, 98}, {100, 115, 112}, {100, 104, 110},
};
inline constexpr u32 boss_armour_pct(u32 boss, bool coop, u8 difficulty, u32 season) {
    const u32 pct = u32(kBossArmourPct[boss < kBossCount ? boss : 0][coop ? 1 : 0]) * difficulty_tuning(difficulty).boss_pct / 100u;
    return pct * (4u + season) / 4u;   // +25% per encore season
}

}  // namespace stv::gsp
