// Weapon/power-up variants (enhanced_l8_16_9 only). Shared contract between the
// gameplay owner (src/gsp/variants*.cpp) and the host presentation
// (pickup notification, options menu). Reference profile never consults this.
// The 300 variants of crazy.md are data: tools/variant_catalog/catalog.py
// generates variant_catalog.inc (names, plate labels, tints, tiers, recipes).
#pragma once
#include <cstddef>
#include <cstdint>

namespace stv::gsp {

// The only variant rate the player uses: Widescreen always plays variants at
// the balanced ("rare") rate; Arcade (reference profile) never has them.
inline constexpr std::uint8_t kWidescreenVariantMode = 1;

// Options-menu setting. Off keeps the retail pickup behaviour byte-for-byte.
enum class VariantMode : std::uint8_t { Off = 0, Rare = 1, Frequent = 2 };

// Stable ids: persisted in snapshots/replays, never renumber. Ids 1..20 are the
// original hand-coded variants; 21..325 run on the recipe engine (variants.cpp).
enum class Variant : std::uint16_t {
    None = 0,
    // Default gun (rolled from the helper pickup)
    HotLead, RicochetRounds,
    // Spread shot (SPRAY)
    WallOfLead, ShrapnelSpread,
    // Grenade gun (GRENADE)
    ClusterGrenade, NapalmGrenade,
    // Rocket gun (POD)
    TunnelRocket, TwinSeekers,
    // Boss-room lobber (WPN5 / boss grenade weapon)
    MortarBarrage, QuakeShell,
    // Saw blades (BLADE)
    BuzzStorm, ThrownBlades,
    // Room-killing smart bomb (SMART)
    DoubleTap, GoldRushBomb,
    // Force field (RING)
    Reflector, ShockwaveShield,
    // Speed shoes (SHOES)
    Afterburner, BulldozerBoots,
    // Extra man (PLAYER)
    Clone, LastStand,
    FirstRecipe,          // 21: first catalogue (recipe-engine) variant
    Count = 326
};
inline constexpr std::size_t kVariantCount = std::size_t(Variant::Count);
inline constexpr std::uint16_t kLegacyVariants = 20;

// crazy.md families (recipe family field).
enum class VariantFamily : std::uint8_t { Rifle, Spread, Rocket, Pod, Lobber, Boots, Shield, Saws, Helper, ExtraMan, Smart, Shotgun, Turret, Count };

struct VariantInfo {
    const char* name;     // the item's one name (at most 26 characters): plate, Compendium, toast
    const char* blurb;    // family / tier line
    std::uint32_t tint;   // 0xRRGGBB recolour applied to the variant's shots/icon
    bool very_rare;       // Ultra tier
};

// A spawn pattern at one point. Every piece is a retail process: pod blasts and
// fire patches are WPN3, pellets are WPN2, cash is SEND_CSH, shake is SHAKER.
struct VariantBurst {
    std::uint8_t blasts, radius;     // pod blasts (one at the centre, or a ring of `blasts` at `radius` px)
    std::uint8_t frags, dir, cone;   // pellets; dir 0 radial 1 forward 2 backward 3 sides 4 nearest enemy 5 inward; cone degrees
    std::uint8_t fspeed, flife;      // pellet speed in quarter pixels per frame (0 = 20), life in steps (0 = 16)
    std::uint8_t patch;              // fire patch life in 2-frame units (0 = none)
    std::uint8_t cash;               // 1 = always, n = one in n chance of a retail cash drop
    std::uint8_t stun, shake;        // freeze every enemy (frames), SHAKER ticks
};
// Degrees between the aim and shard i of an aimed burst (the game's and the Compendium's). Without a cone of
// its own a burst fans its shards out: stacked on one line they looked and hit like one.
inline constexpr int kShardFan = 12;   // degrees between two shards
constexpr int shard_angle(const VariantBurst& b, int i) {
    const auto fan = [&](int n, int j) {
        const int cone = b.cone ? b.cone : kShardFan * (n - 1);
        return n > 1 ? -cone / 2 + cone * j / (n - 1) : 0;
    };
    return b.dir == 3 ? ((i & 1) ? -90 : 90) + fan((b.frags + 1) / 2, i / 2) : fan(b.frags, i);   // 3: both sides in turn
}

struct VariantRecipe {
    std::uint8_t family, tier;       // VariantFamily; 1 Normal 2 Strong 3 Powerful 4 Ultra
    std::uint8_t pct;                // ammo (weapons), duration (shield, boots) or wear (saws) percent; 0 = retail
    std::uint16_t time;              // frames: rifle mods, companions, extra-man perks, smart-bomb events
    // projectiles
    std::uint8_t extra, fan, pattern, speed;   // extra shots per trigger; spacing deg (lobber: px); pattern; speed % (0 = 100)
    std::int8_t curve;               // degrees of turn per step
    std::uint8_t wave, home, life;   // curve sign flips every `wave` steps; homing degrees per step; life in steps
    std::uint8_t pierce, bounce, boomerang, boss, knock, burn;
    VariantBurst kill, impact;       // on an enemy hit; on a wall/fuse/landing/end/pickup
    // perimeter
    std::uint8_t saws;
    std::int8_t orbit;
    std::uint8_t wear, thrown;
    // periodic emitter while the item lasts
    std::uint8_t every, origin, target, count;
    VariantBurst emit;
    // movement, defence, lives, bombs
    std::uint8_t move, ram, reflect, rescue, clone, bombs, gap, gold;
    // pump action (shotguns): frames between trigger pulls, and the burst off the barrel on every blast
    std::uint8_t cool;
    VariantBurst muzzle;
};

#include "stv/gsp/variant_catalog.inc"
static_assert(sizeof(kVariantInfo) / sizeof(kVariantInfo[0]) == kVariantCount);
static_assert(sizeof(kVariantEffect) / sizeof(kVariantEffect[0]) == kVariantCount);
static_assert(sizeof(kVariantRecipe) / sizeof(kVariantRecipe[0]) == kVariantCount);

inline const VariantInfo& variant_info(Variant v) {
    return kVariantInfo[std::size_t(v) < kVariantCount ? std::size_t(v) : 0];
}
inline const VariantRecipe& variant_recipe(Variant v) {
    return kVariantRecipe[std::size_t(v) < kVariantCount ? std::size_t(v) : 0];
}
inline VariantFamily variant_family(Variant v) {
    return std::size_t(v) >= 1 && std::size_t(v) < kVariantCount ? VariantFamily(kVariantRecipe[std::size_t(v)].family) : VariantFamily::Count;
}
inline int variant_tier(Variant v) {
    return std::size_t(v) >= 1 && std::size_t(v) < kVariantCount ? kVariantRecipe[std::size_t(v)].tier : 0;
}

// Floor-icon effect grade (presentation only) = tier: 1 Normal (slow glint), 2 Strong
// (glint, stripe pulse, two sparks), 3 Powerful (full show: gold pulse, chaser lights,
// corner twinkle, six sparks), 4 Ultra (strobing frame, racing chasers, a constant
// star and twelve sparks). 0 = none.
inline int variant_grade(Variant v) { return variant_tier(v); }

// Retail (non-variant) pickups get the same notification card. Their toast id is
// kBasePickupToast + BasePickup, outside the Variant range. Presentation only.
enum class BasePickup : std::uint8_t {
    Blades, OrbitingLaser, Spread, Pods, ExtraMan, Lobber, ForceField, Rockets, SpeedShoes, SmartBomb, Count
};
inline constexpr std::uint16_t kBasePickupToast = 0x400;
inline constexpr VariantInfo kBasePickupInfo[] = {
    {"SAW BLADES",       "Spinning blades guard you",                 0xD0D6E0, false},
    {"ORBITING LASER",   "A laser circles and fires",                 0xFF4D6D, false},
    {"SPREAD GUN",       "Three-way spread fire",                     0xFF9A3D, false},
    {"POD BOMBS",        "Fused bombs that burst",                    0x5CD65C, false},
    {"EXTRA MAN",        "One more life",                             0x6FC3FF, false},
    {"GRENADE LOBBER",   "Lobbed exploding shells",                   0xC8A060, false},
    {"FORCE FIELD",      "Shield against all hits",                   0x5CFFB0, false},
    {"ROCKETS",          "Piercing missiles",                         0x5C8CFF, false},
    {"SPEED SHOES",      "Run faster",                                0xFFE14D, false},
    {"SMART BOMB",       "Clears the room",                           0xFFFFFF, false},
};
static_assert(sizeof(kBasePickupInfo) / sizeof(kBasePickupInfo[0]) == std::size_t(BasePickup::Count));

inline constexpr const char* kBasePickupEffect[] = {
    "ORBIT SAWS", "ORBIT LASER", "3-WAY SHOT", "BOMB SHOTS", "+1 LIFE",
    "LOB BOMBS", "INVINCIBLE", "PIERCE SHOTS", "SPEED UP", "ROOM CLEAR",
};
static_assert(sizeof(kBasePickupEffect) / sizeof(kBasePickupEffect[0]) == std::size_t(BasePickup::Count));

inline const VariantInfo& pickup_toast_info(std::uint16_t id) {
    if (id >= kBasePickupToast && std::size_t(id - kBasePickupToast) < std::size_t(BasePickup::Count))
        return kBasePickupInfo[id - kBasePickupToast];
    return variant_info(static_cast<Variant>(id));
}
// The plate under the collecting player: a descriptive name of what the item does.
inline const char* pickup_effect_label(std::uint16_t id) {
    if (id >= kBasePickupToast && std::size_t(id - kBasePickupToast) < std::size_t(BasePickup::Count))
        return kBasePickupEffect[id - kBasePickupToast];
    return std::size_t(id) < kVariantCount ? kVariantEffect[id] : "";
}
// Pickup tier for presentation (fanfare, call-out): 0 retail item, 1..4 variant tier.
inline int pickup_tier(std::uint16_t id) { return id >= 1 && id < kVariantCount ? variant_tier(Variant(id)) : 0; }

} // namespace stv::gsp
