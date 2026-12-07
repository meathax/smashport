#pragma once
// Custom, balanced Signature Weapons for all 100 playable Smash TV characters.
// Uses ONLY existing retail held-weapon torso sprite blocks (0..5: Machine Gun, Standard Gun,
// Spread Gun, Grenade Launcher, Heavy Gun, Buzz Saw) and retail projectile / procedural beam art.
// Zero new player or weapon sprites.
// Every weapon is tuned to a normalized companion DPS budget (~45-60% of a human's standard gun)
// so 1-4 AI companions feel iconic, impactful, and distinct without overpowering the game.
#include "stv/gsp/companions.hpp"
#include <cstdint>

namespace stv::gsp {

enum class CompanionWeaponKind : u8 {
    Rifle   = 0, // Retail WPN1 (0x4201) rotated to 360-deg analog via draw_aimed_sprite
    Spread  = 1, // Retail WPN2 (0x4202) tinted pellets (fan / parallel / sine / curve)
    Shotgun = 2, // Pump-action short-range ragged-speed WPN2 cloud + knockback + optional mini muzzle blast
    Rocket  = 3, // Retail WPN5 (0x4205) rotated to 360-deg analog via draw_aimed_sprite
    Pod     = 4, // Retail WPN3 (0x4203) fused pod bomb in 360-deg analog direction
    Lobber  = 5, // Arcing 360-deg lobbed shell (retail grenade art + ground shadow) -> retail WPN3 blast
    Blade   = 6, // Thrown/boomerang spinning blade (retail saw art) or piercing slash wave
    Beam    = 7, // Procedural laser/proton/repulsor/lightning beam + piercing high-speed WPN2 hit bolt
    Flame   = 8, // Short-range burning flame cone (WPN2 burn) + capped brief floor ember
    Hybrid  = 9  // Alternating signature mode (Mega Buster, M203, Link, Lawgiver, Geralt)
};

// Companion pattern field values (for multi-projectile volleys)
enum : u8 {
    kCmpPatFan      = 0, // Evenly spaced angular fan
    kCmpPatParallel = 1, // Parallel twin/triple lanes perpendicular to aim
    kCmpPatJitter   = 2, // Ragged buckshot / minigun scatter cone
    kCmpPatAltTwin  = 3  // Alternating left/right barrel offset
};

// Hybrid sub-modes (stored in hybrid_mode when kind == Hybrid)
enum : u8 {
    kHybNone       = 0,
    kHybMegaBuster = 1, // 3 quick yellow lemon shots -> 1 piercing cyan charge beam
    kHybM203       = 2, // 3 rifle rounds -> 1 underslung arcing grenade
    kHybLink       = 3, // Alternates boomerang blade & arcing bomb
    kHybLawgiver   = 4, // Cycles Ricochet -> Incendiary -> Mini-Blast precision rounds
    kHybGeralt     = 5  // Alternates silver piercing slash -> fiery Igni short cone
};

// Retail torso weapon block indices matching characters.hpp kWeaponName[6]:
// 0 = MACHINE GUN, 1 = STANDARD GUN, 2 = SPREAD GUN, 3 = GRENADE LAUNCHER, 4 = HEAVY GUN, 5 = BUZZ SAW
struct CompanionWeaponSpec {
    const char* char_id;     // exact match to characters.hpp id(0..99)
    const char* name;        // concise display name (<= 24 chars)
    const char* blurb;       // crisp UI tagline (<= 34 chars)
    u8 torso_block;          // 0..5 retail held-weapon torso sprite block
    CompanionWeaponKind kind;
    u32 tint;                // 0xRRGGBB signature projectile/beam color
    u8 cooldown;             // frames between volleys/bursts
    u8 burst_count;          // 1..4 shots in a burst
    u8 burst_gap;            // frames between shots in burst
    u8 pellets;              // projectiles spawned per shot (1..6)
    u8 spread_deg;           // fan step or half-cone degrees
    u8 pattern;              // kCmpPat*
    u8 speed_qpx;            // speed in quarter-pixels/frame (24 = 6 px/f)
    u8 life;                 // projectile lifetime in frames
    u8 pierce;               // extra enemies pierced (0..3)
    u8 bounce;               // wall bounces (0..2)
    s8 curve;                // degrees turn per step (-10..+10)
    u8 wave;                 // curve sign flip period in steps (0 = constant curve)
    u8 home;                 // homing degrees per step (0..5)
    u8 boomerang;            // step to reverse velocity (0 = none)
    u8 knock;                // knockback px on non-boss hit (0..22)
    u8 burn;                 // 1 = burning robot death
    u8 blast_blasts;         // 0..2 mini pod blasts on hit/landing
    u8 blast_frags;          // 0..4 mini shrapnel shards on impact/landing
    u8 patch_life;           // 0..32 brief fire patch ticks (capped 1 active per companion)
    u8 beam_kind;            // 0 none, 1 rail/laser, 2 jagged proton/zap, 3 sight+rail, 4 thick beam
    u8 boss_cadence;         // 1-in-N hits apply to bosses (balanced anti-OP)
    u8 range_min;            // preferred engagement minimum px
    u8 range_max;            // preferred engagement maximum px
    u8 hybrid_mode;          // kHyb*
};

// Verified Williams SOUNDS.ASM command bytes (throttled cleanly in companions.cpp)
inline constexpr u8 kCmpSfxShot     = 0x9Au; // subtle mechanical/crisp fire
inline constexpr u8 kCmpSfxExpSmall = 0xC2u; // EXP1: grenade/rocket/heavy pop
inline constexpr u8 kCmpSfxZap      = 0xCFu; // SHKSND: electric/proton/laser


// Order MUST match characters.hpp: index 0 = "contestant", indices 1..99 = kPack[0..98].
inline constexpr CompanionWeaponSpec kCompanionWeapons[kCompanionCharacterCount] = {
    // 0: THE CONTESTANT
    {"contestant",   "SMASH STANDARD RIFLE", "BALANCED RAPID ANALOG RIFLE",        0, CompanionWeaponKind::Rifle,   0xFFE070u, 13, 1, 0, 1,  0, kCmpPatFan,      32, 34, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 2,  85, 165, 0},
    // 1: THE ANNOUNCER
    {"announcer",    "PRIZE POD CANNON",     "GOLD PODS WITH SHARD POP",           3, CompanionWeaponKind::Pod,     0xFFD700u, 24, 1, 0, 1,  0, kCmpPatFan,      24, 34, 0, 0,  0, 0, 0,  0,  6, 0, 1, 3,  0, 0, 2, 105, 195, 0},
    // 2: AGENT 47
    {"agent47",      "SILVERBALLERS",        "TWIN SUPPRESSED PIERCING LANES",     1, CompanionWeaponKind::Rifle,   0xDCE6F0u, 19, 1, 0, 2,  8, kCmpPatParallel, 36, 36, 1, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  95, 185, 0},
    // 3: ARAGORN
    {"aragorn",      "ANDURIL BLADE ARC",    "SILVER SWEEPING SLASH WAVE",         5, CompanionWeaponKind::Blade,   0xE0F4FFu, 22, 1, 0, 2, 16, kCmpPatFan,      28, 22, 2, 0,  0, 0, 0,  0,  8, 0, 0, 0,  0, 0, 2,  60, 125, 0},
    // 4: SIR ARTHUR
    {"arthur",       "GOLDEN LANCE",         "FAST PIERCING KNIGHT LANCE",         5, CompanionWeaponKind::Rifle,   0xFFD44Au, 18, 1, 0, 1,  0, kCmpPatFan,      38, 36, 2, 0,  0, 0, 0,  0,  6, 0, 0, 0,  0, 0, 2,  90, 180, 0},
    // 5: ASH WILLIAMS
    {"ash",          "S-MART BOOMSTICK",     "PUMP 4-PELLET KNOCKBACK BLAST",      2, CompanionWeaponKind::Shotgun, 0xFF9438u, 36, 1, 0, 4, 15, kCmpPatJitter,   28, 14, 0, 0,  0, 0, 0,  0, 16, 0, 1, 0,  0, 0, 3,  48,  98, 0},
    // 6: AUSTIN POWERS
    {"austin",       "MOJO LASER PISTOL",    "GROOVY BOUNCING LASER BOLTS",        1, CompanionWeaponKind::Spread,  0xFF66D8u, 17, 1, 0, 1,  0, kCmpPatFan,      30, 44, 0, 2,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 2,  85, 165, 0},
    // 7: AXEL STONE
    {"axel",         "GRAND UPPER WAVE",     "FIERY KNOCKBACK SHOCKWAVE",          5, CompanionWeaponKind::Spread,  0xFF6A20u, 22, 1, 0, 3, 14, kCmpPatFan,      24, 16, 1, 0,  0, 0, 0,  0, 16, 1, 0, 0,  0, 0, 2,  50, 105, 0},
    // 8: BAYONETTA
    {"bayonetta",    "SCARBOROUGH FAIR",     "STYLISH 4-SHOT PISTOL ARTS",         1, CompanionWeaponKind::Rifle,   0xFF4CD8u, 28, 4, 3, 1,  4, kCmpPatAltTwin,  34, 34, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  80, 160, 0},
    // 9: SIMON BELMONT
    {"belmont",      "CROSS BOOMERANG",      "HOLY RETURNING SPINNING CROSS",      5, CompanionWeaponKind::Blade,   0xFFE460u, 26, 1, 0, 1,  0, kCmpPatFan,      28, 36, 2, 0,  0, 0, 0, 16,  6, 0, 0, 0,  0, 0, 2,  75, 150, 0},
    // 10: JOE BIDEN
    {"biden",        "NO MALARKEY PULSE",    "STEADY TWIN-LANE BLUE PULSE",        1, CompanionWeaponKind::Spread,  0x489EFFu, 20, 1, 0, 2,  9, kCmpPatParallel, 30, 34, 0, 0,  0, 0, 0,  0,  8, 0, 0, 0,  0, 0, 2,  85, 165, 0},
    // 11: BILL RIZER
    {"billrizer",    "CONTRA SPREAD",        "CLASSIC 3-WAY RED SPREAD FAN",       2, CompanionWeaponKind::Spread,  0xFF3838u, 22, 1, 0, 3, 14, kCmpPatFan,      28, 32, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  80, 165, 0},
    // 12: M. BISON
    {"bison",        "PSYCHO CRUSHER BOLT",  "SWIRLING VIOLET PSYCHO DRILL",       5, CompanionWeaponKind::Spread,  0xB84CFFu, 20, 1, 0, 2, 10, kCmpPatFan,      28, 36, 1, 0,  8, 5, 0,  0,  8, 0, 0, 0,  0, 0, 2,  80, 160, 0},
    // 13: B.J. BLAZKOWICZ
    {"blazkowicz",   "WOLFENSTEIN CHAINGUN", "SUSTAINED ARMOR-PIERCING STREAM",    4, CompanionWeaponKind::Rifle,   0xFFD048u, 11, 1, 0, 1,  6, kCmpPatJitter,   34, 34, 1, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  90, 175, 0},
    // 14: BOBA FETT
    {"boba",         "WRIST ROCKETS",        "HOMING MANDALORIAN WARHEAD",         4, CompanionWeaponKind::Rocket,  0x4CD688u, 24, 1, 0, 1,  0, kCmpPatFan,      28, 48, 0, 0,  0, 0, 3,  0, 10, 0, 1, 2,  0, 0, 2, 115, 210, 0},
    // 15: BOB ROSS
    {"bobross",      "HAPPY PAINT SPLASH",   "COLORFUL ARCING SPLASH PODS",        3, CompanionWeaponKind::Lobber,  0x70E8FFu, 26, 1, 0, 1,  0, kCmpPatFan,      24, 24, 0, 0,  0, 0, 0,  0,  0, 0, 1, 4,  0, 0, 2, 100, 190, 0},
    // 16: BORAT
    {"borat",        "VERY NICE PISTOL",     "BOUNCING GOLDEN BANK SHOTS",         1, CompanionWeaponKind::Rifle,   0xFFE048u, 16, 1, 0, 1,  0, kCmpPatFan,      30, 44, 0, 2,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 2,  85, 165, 0},
    // 17: RAMBO
    {"brick",        "EXPLOSIVE WARHEAD",    "FIERY RAMBO ROCKET WITH BLAST",      4, CompanionWeaponKind::Rocket,  0xFF7028u, 24, 1, 0, 1,  0, kCmpPatFan,      32, 42, 0, 0,  0, 0, 0,  0, 12, 1, 1, 2,  0, 0, 2, 100, 195, 0},
    // 18: RON BURGUNDY
    {"burgundy",     "JAZZ FLUTE WAVE",      "SMOOTH WEAVING AMBER NOTES",         1, CompanionWeaponKind::Spread,  0xFFB858u, 18, 1, 0, 2, 12, kCmpPatFan,      26, 36, 0, 0,  7, 6, 0,  0,  0, 0, 0, 0,  0, 0, 2,  80, 160, 0},
    // 19: CALEB
    {"caleb",        "SAWED-OFF FLARE",      "TWIN BURNING INCENDIARY BLAST",      2, CompanionWeaponKind::Shotgun, 0xFF4818u, 34, 1, 0, 4, 14, kCmpPatJitter,   28, 18, 0, 0,  0, 0, 0,  0, 12, 1, 1, 0, 18, 0, 3,  55, 110, 0},
    // 20: CHEWBACCA
    {"chewie",       "WOOKIEE BOWCASTER",    "HEAVY GREEN PIERCING QUARREL",       1, CompanionWeaponKind::Rifle,   0x4CFF6Au, 24, 1, 0, 1,  0, kCmpPatFan,      36, 38, 2, 0,  0, 0, 0,  0, 14, 0, 1, 0,  0, 0, 2, 100, 190, 0},
    // 21: CHUCK NORRIS
    {"chuck",        "ROUNDHOUSE SHOCKWAVE", "HIGH-KNOCKBACK PIERCING SLUG",       5, CompanionWeaponKind::Spread,  0xFFD080u, 22, 1, 0, 1,  0, kCmpPatFan,      32, 24, 2, 0,  0, 0, 0,  0, 22, 0, 1, 0,  0, 0, 2,  65, 130, 0},
    // 22: CHUN-LI
    {"chunli",       "KIKOKEN ORB",          "FAST TWIN-BEAT CYAN KI WAVE",        5, CompanionWeaponKind::Spread,  0x58D8FFu, 20, 2, 5, 1,  0, kCmpPatFan,      30, 28, 1, 0,  0, 0, 0,  0,  6, 0, 0, 0,  0, 0, 2,  75, 150, 0},
    // 23: CLOUD STRIFE
    {"cloud",        "BLADE BEAM",           "PIERCING CYAN BUSTER WAVE",          5, CompanionWeaponKind::Blade,   0x60F0FFu, 24, 1, 0, 1,  0, kCmpPatFan,      34, 34, 3, 0,  0, 0, 0,  0, 10, 0, 0, 0,  0, 0, 2,  85, 170, 0},
    // 24: DANTE
    {"dante",        "EBONY & IVORY",        "RAPID ALTERNATING TWIN PISTOLS",     1, CompanionWeaponKind::Rifle,   0xE8EEF4u, 11, 1, 0, 1,  5, kCmpPatAltTwin,  36, 34, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  80, 160, 0},
    // 25: DEADPOOL
    {"deadpool",     "DESERT EAGLES",        "BOUNCING CRIMSON TWIN PISTOLS",      1, CompanionWeaponKind::Rifle,   0xFF3448u, 20, 1, 0, 2,  8, kCmpPatParallel, 32, 42, 0, 2,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  80, 165, 0},
    // 26: DOC BROWN
    {"docbrown",     "1.21GW FLUX RAIL",     "CRACKLING LIGHTNING ARC BEAM",       4, CompanionWeaponKind::Beam,    0x78FCFFu, 26, 1, 0, 1,  0, kCmpPatFan,      42, 34, 2, 0,  0, 0, 0,  0,  4, 0, 0, 2,  0, 2, 2, 110, 205, 0},
    // 27: DOOMGUY
    {"doomguy",      "SUPER SHOTGUN",        "HEAVY 5-PELLET PUMP BUCKSHOT",       2, CompanionWeaponKind::Shotgun, 0xFF6420u, 42, 1, 0, 5, 16, kCmpPatJitter,   28, 14, 1, 0,  0, 0, 0,  0, 18, 0, 1, 0,  0, 0, 3,  45,  94, 0},
    // 28: THE DUDE
    {"dude",         "BOWLING BALL ROLLER",  "HEAVY PIERCING KNOCKBACK SPHERE",    3, CompanionWeaponKind::Pod,     0x90A8C0u, 28, 1, 0, 1,  0, kCmpPatFan,      20, 44, 3, 1,  0, 0, 0,  0, 20, 0, 1, 0,  0, 0, 2,  75, 155, 0},
    // 29: DUKE NUKEM
    {"duke",         "COMBAT SHOTGUN",       "PUNCHY 4-PELLET ACTION PUMP",        2, CompanionWeaponKind::Shotgun, 0xFFB830u, 36, 1, 0, 4, 14, kCmpPatJitter,   28, 15, 0, 0,  0, 0, 0,  0, 16, 0, 1, 0,  0, 0, 3,  50, 102, 0},
    // 30: EARTHWORM JIM
    {"ewj",          "PLASMA BLASTER",       "SNAPPY RAPID NEON PLASMA",           1, CompanionWeaponKind::Spread,  0x40D4FFu, 12, 1, 0, 1,  0, kCmpPatFan,      34, 34, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 2,  85, 170, 0},
    // 31: NED FLANDERS
    {"flanders",     "NEIGHBORINO DART",     "TIDY WEAVING EMERALD TWINS",         1, CompanionWeaponKind::Spread,  0x50E878u, 19, 1, 0, 2, 14, kCmpPatFan,      28, 36, 0, 0,  6, 6, 0,  0,  0, 0, 0, 0,  0, 0, 2,  80, 160, 0},
    // 32: GORDON FREEMAN
    {"freeman",      "TAU GAUSS CANNON",     "PIERCING AMBER GAUSS BEAM",          4, CompanionWeaponKind::Beam,    0xFFC838u, 22, 1, 0, 1,  0, kCmpPatFan,      44, 34, 3, 0,  0, 0, 0,  0, 16, 0, 0, 0,  0, 1, 2, 115, 210, 0},
    // 33: GANDALF
    {"gandalf",      "FLAME OF ANOR",        "RADIANT WHITE-GOLD ARCANE BLAST",    1, CompanionWeaponKind::Spread,  0xFFF2B8u, 24, 1, 0, 1,  0, kCmpPatFan,      30, 34, 1, 0,  0, 0, 0,  0, 10, 1, 1, 2,  0, 0, 2,  95, 180, 0},
    // 34: GERALT
    {"geralt",       "SILVER & IGNI",        "SILVER SLASH + FIERY IGNI CONE",     5, CompanionWeaponKind::Hybrid,  0xE8F0FFu, 22, 1, 0, 2, 14, kCmpPatFan,      28, 22, 2, 0,  0, 0, 0,  0, 10, 1, 0, 0, 14, 0, 2,  58, 120, kHybGeralt},
    // 35: GHOSTBUSTER
    {"ghostbuster",  "PROTON STREAM",        "CRACKLING ORANGE-BLUE BEAM",         4, CompanionWeaponKind::Beam,    0xFF7A28u, 18, 1, 0, 1,  0, kCmpPatFan,      38, 30, 2, 0,  0, 0, 0,  0,  4, 1, 0, 0,  0, 2, 3,  95, 185, 0},
    // 36: GUILE
    {"guile",        "SONIC BOOM",           "WIDE GOLDEN CRESCENT WAVE",          5, CompanionWeaponKind::Spread,  0xFFE44Au, 20, 1, 0, 2,  8, kCmpPatParallel, 30, 32, 1, 0,  0, 0, 0,  0,  8, 0, 0, 0,  0, 0, 2,  80, 165, 0},
    // 37: MIKE HAGGAR
    {"haggar",       "SPINNING LARIAT",      "HEAVY CLOSE KNOCKBACK SHOCKS",       5, CompanionWeaponKind::Shotgun, 0xFF9840u, 36, 1, 0, 4, 24, kCmpPatFan,      24, 12, 1, 0,  0, 0, 0,  0, 20, 0, 1, 0,  0, 0, 3,  42,  86, 0},
    // 38: HAN SOLO
    {"han",          "DL-44 HEAVY BLASTER",  "HIGH-VELOCITY CRIMSON BOLT",         1, CompanionWeaponKind::Rifle,   0xFF3A3Au, 15, 1, 0, 1,  0, kCmpPatFan,      40, 36, 1, 0,  0, 0, 0,  0,  4, 0, 0, 0,  0, 0, 2,  95, 185, 0},
    // 39: RYU HAYABUSA
    {"hayabusa",     "WINDMILL SHURIKEN",    "SWIFT RETURNING NINJA STAR",         5, CompanionWeaponKind::Blade,   0xC8DCFFu, 20, 1, 0, 1,  0, kCmpPatFan,      32, 34, 2, 0,  0, 0, 0, 14,  0, 0, 0, 0,  0, 0, 2,  75, 155, 0},
    // 40: HEAVY
    {"heavy",        "SASHA MINIGUN",        "SUSTAINED HIGH-CADENCE STREAM",      4, CompanionWeaponKind::Spread,  0xFFD84Cu,  9, 1, 0, 1,  8, kCmpPatJitter,   34, 32, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 4,  85, 165, 0},
    // 41: HOMER SIMPSON
    {"homer",        "PLUTONIUM ROD LOBBER", "GLOWING GREEN ARCING ROD BOMB",      3, CompanionWeaponKind::Lobber,  0x5CFF40u, 26, 1, 0, 1,  0, kCmpPatFan,      24, 24, 0, 0,  0, 0, 0,  0,  8, 0, 1, 3,  0, 0, 2, 105, 195, 0},
    // 42: THE HOSTESS
    {"hostess",      "CONFETTI STAR POD",    "SPARKLING POD WITH MINI STARS",      3, CompanionWeaponKind::Pod,     0xFF78D8u, 32, 1, 0, 1,  0, kCmpPatFan,      24, 32, 0, 0,  0, 0, 0,  0,  0, 0, 1, 4,  0, 0, 2,  95, 180, 0},
    // 43: IRON MAN
    {"ironman",      "REPULSOR BEAM",        "CRISP CYAN-WHITE REPULSOR RAY",      4, CompanionWeaponKind::Beam,    0x5CEEFFu, 22, 1, 0, 1,  0, kCmpPatFan,      42, 34, 2, 0,  0, 0, 0,  0,  8, 0, 0, 0,  0, 4, 2, 105, 195, 0},
    // 44: STEVE IRWIN
    {"irwin",        "OUTBACK BOOMERANG",    "RETURNING GOLDEN BOOMERANG",         1, CompanionWeaponKind::Blade,   0xE8B848u, 24, 1, 0, 1,  0, kCmpPatFan,      28, 36, 2, 0,  0, 0, 0, 16,  6, 0, 0, 0,  0, 0, 2,  75, 155, 0},
    // 45: JACKET
    {"jacket",       "MIAMI SCATTERGUN",     "FAST AGGRESSIVE 4-PELLET BURST",     2, CompanionWeaponKind::Shotgun, 0xFF48B0u, 28, 1, 0, 4, 14, kCmpPatJitter,   30, 15, 0, 0,  0, 0, 0,  0, 12, 0, 0, 0,  0, 0, 3,  48,  98, 0},
    // 46: JOHNNY CAGE
    {"johnnycage",   "SHADOW FORCEBALL",     "EMERALD CURVING ENERGY ORB",         5, CompanionWeaponKind::Spread,  0x38FF6Cu, 18, 1, 0, 1,  0, kCmpPatFan,      28, 38, 1, 0,  0, 0, 3,  0,  6, 0, 0, 0,  0, 0, 2,  85, 165, 0},
    // 47: THE JOKER
    {"joker",        "BANG-POP CLUSTER",     "ARCING GAG BOMB + MINI POPS",        3, CompanionWeaponKind::Lobber,  0xB848FFu, 36, 1, 0, 1,  0, kCmpPatFan,      22, 26, 0, 0,  0, 0, 0,  0,  0, 0, 2, 3,  0, 0, 2, 100, 190, 0},
    // 48: JUDGE DREDD
    {"judge",        "LAWGIVER MK II",       "CYCLES RICOCHET / BURN / BLAST",     1, CompanionWeaponKind::Hybrid,  0xFFD238u, 17, 1, 0, 1,  0, kCmpPatFan,      34, 38, 1, 1,  0, 0, 0,  0,  4, 1, 1, 0,  0, 0, 2,  95, 185, kHybLawgiver},
    // 49: KAZUYA
    {"kazuya",       "DEVIL LASER",          "CRIMSON PIERCING OPTIC BEAM",        5, CompanionWeaponKind::Beam,    0xFF2848u, 26, 1, 0, 1,  0, kCmpPatFan,      44, 34, 3, 0,  0, 0, 0,  0,  6, 1, 0, 0,  0, 1, 2, 105, 195, 0},
    // 50: COMMANDER KEEN
    {"keen",         "NEURAL STUNNER",       "BRIGHT BLUE STAGGER ZAPPER",         1, CompanionWeaponKind::Spread,  0x58C4FFu, 16, 1, 0, 1,  0, kCmpPatFan,      30, 34, 0, 1,  0, 0, 0,  0, 10, 0, 0, 0,  0, 0, 2,  85, 165, 0},
    // 51: KRATOS
    {"kratos",       "LEVIATHAN AXE",        "HEAVY ICY BOOMERANG AXE THROW",      5, CompanionWeaponKind::Blade,   0x78E0FFu, 28, 1, 0, 1,  0, kCmpPatFan,      30, 36, 3, 0,  0, 0, 0, 16, 14, 0, 0, 0,  0, 0, 2,  75, 155, 0},
    // 52: LARA CROFT
    {"lara",         "DUAL PISTOLS",         "RAPID TWIN PARALLEL ACCURACY",       1, CompanionWeaponKind::Rifle,   0xE0E8F4u, 17, 1, 0, 2,  7, kCmpPatParallel, 34, 34, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  85, 165, 0},
    // 53: LEON KENNEDY
    {"leon",         "SILVER GHOST 9MM",     "LASER-SIGHTED PRECISION 9MM",        1, CompanionWeaponKind::Beam,    0xE4ECF6u, 18, 1, 0, 1,  0, kCmpPatFan,      38, 36, 1, 0,  0, 0, 0,  0,  4, 0, 0, 0,  0, 3, 2,  95, 185, 0},
    // 54: LINK
    {"link",         "BOOMERANG & BOMB",     "ALTERNATES BOOMERANG + ARC BOMB",    3, CompanionWeaponKind::Hybrid,  0x48D8FFu, 28, 1, 0, 1,  0, kCmpPatFan,      28, 34, 2, 0,  0, 0, 0, 15,  6, 0, 1, 2,  0, 0, 2,  85, 170, kHybLink},
    // 55: LO WANG
    {"lowang",       "SHADOW SHURIKENS",     "RAPID TWIN RAZOR NINJA STARS",       5, CompanionWeaponKind::Spread,  0xD0DCE8u, 18, 1, 0, 2, 10, kCmpPatFan,      34, 30, 1, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 2,  75, 150, 0},
    // 56: MAD MAX
    {"madmax",       "SAWED-OFF COACH GUN",  "WIDE SHORT-RANGE DESERT SCATTER",    2, CompanionWeaponKind::Shotgun, 0xE8A850u, 36, 1, 0, 4, 19, kCmpPatJitter,   26, 14, 0, 0,  0, 0, 0,  0, 18, 0, 1, 0,  0, 0, 3,  45,  94, 0},
    // 57: MARCO ROSSI
    {"marco",        "HEAVY MACHINE GUN",    "METAL SLUG 4-ROUND SWEEP BURST",     0, CompanionWeaponKind::Rifle,   0xFFE450u, 24, 4, 3, 1,  5, kCmpPatJitter,   34, 34, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  85, 170, 0},
    // 58: MARIO
    {"mario",        "BOUNCING FIREBALL",    "HOPPING WALL-BOUNCE FIREBALLS",      3, CompanionWeaponKind::Spread,  0xFF6818u, 18, 1, 0, 1,  0, kCmpPatFan,      26, 46, 0, 2,  0, 0, 0,  0,  4, 1, 0, 0,  0, 0, 2,  75, 155, 0},
    // 59: ROBOCOP
    {"marshal",      "AUTO-9 BURST",         "CRISP 3-ROUND PRECISION BURST",      1, CompanionWeaponKind::Rifle,   0xB8D4F0u, 22, 3, 3, 1,  0, kCmpPatFan,      38, 36, 1, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  95, 185, 0},
    // 60: MARTY MCFLY
    {"marty",        "AMP SHOCKWAVE",        "SONIC WEAVING GUITAR BLASTS",        1, CompanionWeaponKind::Spread,  0xFFD438u, 20, 1, 0, 2, 16, kCmpPatFan,      28, 32, 0, 0,  8, 5, 0,  0, 10, 0, 0, 0,  0, 0, 2,  75, 150, 0},
    // 61: MASTER CHIEF
    {"masterchief",  "MA5B ASSAULT RIFLE",   "DISCIPLINED 4-ROUND BURST RIFLE",    0, CompanionWeaponKind::Rifle,   0x78E0FFu, 24, 4, 3, 1,  3, kCmpPatJitter,   36, 36, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  95, 180, 0},
    // 62: MAX PAYNE
    {"maxpayne",     "DUAL BERETTAS",        "TIGHT TWIN RAPID NOIR BURSTS",       1, CompanionWeaponKind::Rifle,   0xD8E0E8u, 20, 2, 4, 2,  6, kCmpPatParallel, 34, 34, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  85, 165, 0},
    // 63: JOHN MCCLANE
    {"mcclane",      "BERETTA 92F",          "RELIABLE RAPID SERVICE PISTOL",      1, CompanionWeaponKind::Rifle,   0xF0D090u, 13, 1, 0, 1,  0, kCmpPatFan,      34, 34, 0, 0,  0, 0, 0,  0,  4, 0, 0, 0,  0, 0, 2,  85, 165, 0},
    // 64: MEGA MAN
    {"megaman",      "MEGA BUSTER",          "3 LEMONS + 1 CHARGED BEAM SHOT",     4, CompanionWeaponKind::Hybrid,  0x48C8FFu, 14, 1, 0, 1,  0, kCmpPatFan,      32, 34, 2, 0,  0, 0, 0,  0,  8, 0, 0, 0,  0, 4, 2,  95, 180, kHybMegaBuster},
    // 65: TONY MONTANA
    {"montana",      "LITTLE FRIEND M203",   "3 RIFLE ROUNDS + ARC GRENADE",       3, CompanionWeaponKind::Hybrid,  0xFF9038u, 15, 1, 0, 1,  0, kCmpPatFan,      32, 34, 0, 0,  0, 0, 0,  0,  6, 0, 1, 2,  0, 0, 2,  95, 180, kHybM203},
    // 66: NEO
    {"neo",          "MATRIX MICRO-UZIS",    "FAST EMERALD TWIN STREAM",           1, CompanionWeaponKind::Rifle,   0x40FF70u, 15, 1, 0, 2,  7, kCmpPatParallel, 36, 34, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  80, 160, 0},
    // 67: ELLEN RIPLEY
    {"officer",      "M240 INCINERATOR",     "SHORT FLAME CONE + FLOOR EMBER",     2, CompanionWeaponKind::Flame,   0xFF6818u, 20, 1, 0, 3, 16, kCmpPatFan,      22, 16, 0, 0,  0, 0, 0,  0,  0, 1, 0, 0, 22, 0, 3,  48,  96, 0},
    // 68: THE PUNISHER
    {"punisher",     "M16 TACTICAL BURST",   "HIGH-VELOCITY PIERCING 3-BURST",     0, CompanionWeaponKind::Rifle,   0xF0F4FAu, 22, 3, 3, 1,  0, kCmpPatFan,      38, 36, 1, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  95, 185, 0},
    // 69: GORDON RAMSAY
    {"ramsay",       "FLAMBE TORCH",         "SEARING KITCHEN FLAME SPREAD",       2, CompanionWeaponKind::Flame,   0xFF5210u, 17, 1, 0, 3, 18, kCmpPatFan,      22, 16, 0, 0,  0, 0, 0,  0,  4, 1, 0, 0, 20, 0, 3,  48,  96, 0},
    // 70: TERMINATOR
    {"reaper",       "MODEL 1887 LEVER",     "HEAVY TIGHT SLUG BUCKSHOT",          2, CompanionWeaponKind::Shotgun, 0xFF3434u, 38, 1, 0, 4,  9, kCmpPatJitter,   32, 18, 1, 0,  0, 0, 0,  0, 18, 0, 1, 0,  0, 0, 3,  58, 118, 0},
    // 71: RICK SANCHEZ
    {"rick",         "PORTAL-PHASE CANNON",  "MULTI-BOUNCE NEON PHASE BOLTS",      4, CompanionWeaponKind::Spread,  0x58FF58u, 18, 1, 0, 2, 12, kCmpPatFan,      30, 48, 0, 2,  4, 8, 0,  0,  0, 0, 0, 0,  0, 0, 2,  90, 175, 0},
    // 72: RICK ASTLEY
    {"rickastley",   "NEVER GIVE UP WAVE",   "UPBEAT TWIN-BEAT BOUNCE BOLTS",      1, CompanionWeaponKind::Spread,  0xFFD858u, 20, 2, 5, 1,  0, kCmpPatFan,      28, 42, 0, 1,  5, 6, 0,  0,  0, 0, 0, 0,  0, 0, 2,  80, 160, 0},
    // 73: RUNNING MAN
    {"runningman",   "DEMO CHARGE LOBBER",   "CLASSIC GAME-SHOW BLAST PODS",       3, CompanionWeaponKind::Pod,     0xFFE048u, 23, 1, 0, 1,  0, kCmpPatFan,      24, 32, 0, 0,  0, 0, 0,  0, 10, 0, 1, 2,  0, 0, 2,  95, 185, 0},
    // 74: RYU
    {"ryu",          "HADOUKEN",             "ICONIC BLUE PIERCING FIREBALL",      5, CompanionWeaponKind::Spread,  0x48B8FFu, 20, 1, 0, 1,  0, kCmpPatFan,      30, 34, 2, 0,  0, 0, 0,  0, 12, 0, 0, 0,  0, 0, 2,  80, 165, 0},
    // 75: SAMUS ARAN
    {"samus",        "WAVE BEAM CANNON",     "WEAVING VIOLET PIERCING BEAM",       4, CompanionWeaponKind::Spread,  0xC070FFu, 18, 1, 0, 2, 12, kCmpPatFan,      32, 36, 2, 0,  9, 5, 0,  0,  0, 0, 0, 0,  0, 0, 3,  95, 185, 0},
    // 76: SANS
    {"sans",         "GASTER BLASTER",       "TARGETING BEAM + BONE RAIL",         4, CompanionWeaponKind::Beam,    0xE8FAFFu, 22, 1, 0, 1,  0, kCmpPatFan,      44, 34, 3, 0,  0, 0, 0,  0,  8, 0, 0, 0,  0, 3, 2, 115, 210, 0},
    // 77: SARAH CONNOR
    {"sarah",        "TACTICAL PUMP-12",     "TIGHT 4-PELLET FLECHETTE PUMP",      2, CompanionWeaponKind::Shotgun, 0xD8E4F0u, 30, 1, 0, 4,  8, kCmpPatFan,      32, 20, 1, 0,  0, 0, 0,  0, 12, 0, 0, 0,  0, 0, 3,  65, 130, 0},
    // 78: SAUL GOODMAN
    {"saul",         "LIGHTNING FINGERTIPS", "TWIN SNAPPY ELECTRIC SPARKS",        1, CompanionWeaponKind::Beam,    0xFFE848u, 22, 1, 0, 2, 10, kCmpPatFan,      36, 30, 0, 0,  0, 0, 0,  0,  4, 0, 0, 0,  0, 2, 2,  85, 165, 0},
    // 79: MACHO MAN
    {"savage",       "ELBOW DROP SHOCK",     "HEAVY GOLD-PURPLE SLAM WAVE",        5, CompanionWeaponKind::Shotgun, 0xFFD038u, 34, 1, 0, 3, 18, kCmpPatFan,      24, 15, 1, 0,  0, 0, 0,  0, 20, 0, 1, 0,  0, 0, 3,  48,  98, 0},
    // 80: SCORPION
    {"scorpion",     "HELLFIRE KUNAI",       "FAST FIERY PIERCING SPEAR",          5, CompanionWeaponKind::Rifle,   0xFF8C18u, 18, 1, 0, 1,  0, kCmpPatFan,      38, 34, 2, 0,  0, 0, 0,  0,  8, 1, 0, 0,  0, 0, 2,  85, 170, 0},
    // 81: SEPHIROTH
    {"sephiroth",    "OCTASLASH ARC",        "LONG NARROW PIERCING SLASH",         5, CompanionWeaponKind::Blade,   0xC8C0FFu, 24, 1, 0, 1,  0, kCmpPatFan,      38, 38, 3, 0,  0, 0, 0,  0,  6, 0, 0, 0,  0, 0, 2,  95, 185, 0},
    // 82: SERIOUS SAM
    {"serioussam",   "DOUBLE COACH CANNON",  "HEAVY 4-PELLET ACTION SCATTER",      2, CompanionWeaponKind::Shotgun, 0xFF8828u, 40, 1, 0, 4, 16, kCmpPatJitter,   28, 15, 1, 0,  0, 0, 0,  0, 18, 0, 1, 0,  0, 0, 3,  50, 102, 0},
    // 83: SHAGGY
    {"shaggy",       "1% POWER WAVE",        "GLOWING LIME COSMIC KI BLAST",       5, CompanionWeaponKind::Spread,  0x70FF48u, 20, 1, 0, 2, 12, kCmpPatFan,      30, 32, 1, 0,  0, 0, 0,  0, 12, 0, 0, 0,  0, 0, 2,  80, 160, 0},
    // 84: SHEPARD
    {"shepard",      "M-8 AVENGER",          "RAPID CYAN MASS-ACCELERATOR",        0, CompanionWeaponKind::Rifle,   0x58D0FFu, 12, 1, 0, 1,  3, kCmpPatJitter,   36, 36, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  90, 175, 0},
    // 85: RICHARD SIMMONS
    {"simmons",      "SWEATIN' SPARKLE",     "ENERGETIC 3-WAY NEON WAVE",          1, CompanionWeaponKind::Spread,  0xFF64C8u, 22, 1, 0, 3, 16, kCmpPatFan,      26, 32, 0, 0,  6, 6, 0,  0,  0, 0, 0, 0,  0, 0, 3,  75, 155, 0},
    // 86: SNAKE PLISSKEN
    {"snake",        "MAC-10 SUPPRESSED",    "HIGH-RATE COMPACT SMG BURSTS",       0, CompanionWeaponKind::Rifle,   0xA8C8D8u, 20, 3, 3, 1,  5, kCmpPatJitter,   34, 32, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  75, 150, 0},
    // 87: SOLAIRE
    {"solaire",      "SUNLIGHT SPEAR",       "BLAZING GOLDEN LIGHTNING SPEAR",     5, CompanionWeaponKind::Beam,    0xFFE240u, 20, 1, 0, 1,  0, kCmpPatFan,      40, 34, 2, 0,  0, 0, 0,  0,  6, 1, 0, 0,  0, 2, 2,  95, 185, 0},
    // 88: SOLID SNAKE
    {"solidsnake",   "FAMAS TACTICAL",       "DISCIPLINED 3-ROUND TACTICAL",       0, CompanionWeaponKind::Rifle,   0x98D8B0u, 22, 3, 3, 1,  0, kCmpPatFan,      36, 36, 1, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  95, 180, 0},
    // 89: SPAWN
    {"spawn",        "HELLFIRE CHAIN-RIFLE", "CRIMSON BURNING PIERCING SHOTS",     0, CompanionWeaponKind::Rifle,   0xFF3428u, 15, 1, 0, 1,  0, kCmpPatFan,      34, 34, 1, 0,  0, 0, 0,  0,  4, 1, 0, 0, 14, 0, 2,  85, 170, 0},
    // 90: STEVE
    {"steve",        "DIAMOND CLEAVE",       "CYAN DIAMOND BOOMERANG THROW",       5, CompanionWeaponKind::Blade,   0x48F4FFu, 24, 1, 0, 1,  0, kCmpPatFan,      28, 34, 2, 0,  0, 0, 0, 15,  8, 0, 0, 0,  0, 0, 2,  75, 150, 0},
    // 91: STORMTROOPER
    {"stormtrooper", "E-11 BLASTER",         "RAPID CRIMSON BOLTS (WIDE CONE)",    1, CompanionWeaponKind::Rifle,   0xFF2828u, 12, 1, 0, 1, 10, kCmpPatJitter,   34, 34, 0, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  80, 160, 0},
    // 92: TERRY BOGARD
    {"terry",        "POWER WAVE",           "GROUND-SKIMMING GOLDEN WAVE",        5, CompanionWeaponKind::Spread,  0xFFB830u, 20, 1, 0, 1,  0, kCmpPatFan,      30, 34, 2, 0,  0, 0, 0,  0, 12, 0, 0, 0,  0, 0, 2,  80, 165, 0},
    // 93: DONALD TRUMP
    {"trump",        "GOLDEN TOWER BEAM",    "FLASHY GOLD PIERCING LASER",         1, CompanionWeaponKind::Beam,    0xFFD838u, 20, 1, 0, 1,  0, kCmpPatFan,      40, 34, 2, 0,  0, 0, 0,  0,  4, 0, 0, 0,  0, 1, 2,  95, 185, 0},
    // 94: V1
    {"v1",           "CORE-EJECT SHOTGUN",   "AGILE 4-PELLET RICOCHET SCATTER",    2, CompanionWeaponKind::Shotgun, 0x48B8FFu, 28, 1, 0, 4, 12, kCmpPatFan,      30, 24, 0, 1,  0, 0, 0,  0, 10, 0, 0, 0,  0, 0, 3,  55, 115, 0},
    // 95: VAULT DWELLER
    {"vault",        "FAT MAN MINI-LOB",     "ARCING TACTICAL MINI-NUKE",          3, CompanionWeaponKind::Lobber,  0x78FF70u, 32, 1, 0, 1,  0, kCmpPatFan,      22, 26, 0, 0,  0, 0, 0,  0, 12, 1, 2, 4,  0, 0, 2, 115, 205, 0},
    // 96: DUTCH
    {"viper",        "M16 / OLD PAINLESS",   "COMMANDO 4-ROUND HEAVY BURST",       4, CompanionWeaponKind::Rifle,   0xFFE068u, 24, 4, 3, 1,  4, kCmpPatJitter,   34, 36, 1, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 3,  90, 175, 0},
    // 97: WALTER WHITE
    {"walter",       "FULMINATED MERCURY",   "BLUE CRYSTAL ARCING BLAST BOMB",     3, CompanionWeaponKind::Lobber,  0x58E0FFu, 36, 1, 0, 1,  0, kCmpPatFan,      22, 26, 0, 0,  0, 0, 0,  0, 14, 0, 2, 3,  0, 0, 2, 105, 195, 0},
    // 98: JOHN WICK
    {"wick",         "TTI PIT VIPER",        "SNAPPY DOUBLE-TAP PRECISION",        1, CompanionWeaponKind::Rifle,   0xF0E6D0u, 18, 2, 3, 1,  0, kCmpPatFan,      40, 36, 1, 0,  0, 0, 0,  0,  0, 0, 0, 0,  0, 0, 2,  85, 175, 0},
    // 99: WOLVERINE
    {"wolverine",    "ADAMANTIUM CLAW SLASH","FAST TWIN RAZOR PIERCING SLASH",     5, CompanionWeaponKind::Blade,   0xFFE048u, 18, 1, 0, 2, 10, kCmpPatParallel, 30, 18, 2, 0,  0, 0, 0,  0, 10, 0, 0, 0,  0, 0, 2,  46,  96, 0},
};

inline const CompanionWeaponSpec& companion_weapon(int char_id) {
    return kCompanionWeapons[(char_id >= 0 && char_id < kCompanionCharacterCount) ? char_id : 0];
}

inline const char* companion_weapon_block_label(u8 block) {
    static constexpr const char* kBlockLabels[6] = {
        "MACHINE GUN", "STANDARD GUN", "SPREAD GUN", "GRENADE LAUNCHER", "HEAVY GUN", "BUZZ SAW"
    };
    return block < 6 ? kBlockLabels[block] : "STANDARD GUN";
}

} // namespace stv::gsp
