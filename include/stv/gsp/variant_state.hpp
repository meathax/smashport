#pragma once
// Weapon/power-up variant machine state (enhanced_l8_16_9, variant_mode != 0).
// Plain data: serialized byte-for-byte by src/gsp/state.cpp after the enhanced
// input records, only when variants are enabled or this state is not empty.
// Everything here is derived from guest state at retail hook points
// (docs/WEAPON_VARIANTS.md); nothing reads host time or host randomness.
#include <array>
#include <cstdint>
#include "stv/gsp/variants.hpp"

namespace stv::gsp {

enum class VariantSpawnKind : std::uint8_t {
    None = 0, Blast, Patch, Trail, Fragment, Shake, SmartBomb, Cash, CloneHelper, PodShot,
    CompanionRifle, CompanionRocket, OpenGate,
};

enum class VariantChild : std::uint8_t {
    None = 0,
    Blast,      // pod process that explodes on its first wake (cluster, mortar, shockwave, bulldozer)
    Patch,      // napalm floor patch: stationary piercing pod with a long fuse
    Trail,      // afterburner flame: stationary pod with a short fuse
    Fragment,   // shrapnel: short-lived spray pellet
    Thrown,     // a ThrownBlades saw (orbit/throw state in the per-process fields)
    PodShot,    // an extra recipe pod fired beside the retail one (own velocity, retail fuse)
    CompanionRifle,  // companion WPN1 analog-rotated rifle bolt
    CompanionRocket, // companion WPN5 analog-rotated rocket
};

// proc_flags bits
inline constexpr std::uint8_t kVarBounced = 1, kVarSplit = 2, kVarThrowing = 4, kVarSecondary = 8, kVarShot = 16, kVarBurst = 32;

// Recipe emitters: one per source so a shield, boots and a companion can all run at once.
enum class AuraSlot : std::uint8_t { Saws, Shield, Boots, Helper, Extra, Smart, Count };
struct VariantAura {
    std::uint16_t var{};          // Variant
    std::uint16_t timer{};        // frames left (Saws/Shield/Boots: kept alive by their retail item)
    std::uint16_t phase{};        // emissions so far
    std::uint8_t tick{}, pad{};
    std::int32_t x{}, y{};        // the pickup spot (origin 3)
};
static_assert(sizeof(VariantAura) == 16);

struct VariantPlayer {
    std::uint16_t weapon{};       // Variant of the current weapon pickup
    std::uint16_t gun{};          // rifle modification (default gun)
    std::uint16_t blade{};
    std::uint16_t ring{};
    std::uint16_t shoe{};
    std::uint16_t extra_pending{}; // extra-man variant from the current EXTRA pickup
    std::uint16_t rescue_var{};   // variant that banked the current rescues
    std::uint16_t bomb_var{};     // recipe smart bomb with repeats / cash
    std::uint16_t smart_var{};    // last smart bomb variant collected (achievement credit)
    std::uint8_t weapon_type{};   // WPN_TYP the weapon variant belongs to
    std::uint8_t ring_pending{};  // next RINGS process for this player takes `ring`
    std::uint8_t last_stand{};    // banked rescues (LastStand max 1, recipes up to 3)
    std::uint8_t grace{};         // LastStand: frames the saved player cannot be killed
    std::uint8_t clone{};         // 1 while a Clone helper is out
    std::uint8_t fire_loop{};     // CREATE re-entry counter (spread / seekers / mortar / recipes)
    std::uint8_t fire_count{};    // Wall of Lead cadence
    std::uint8_t throw_rr{};      // next thrown saw to launch
    std::uint8_t throw_cooldown{};
    std::uint8_t damage_count{};  // deterministic reduced-damage cadence against bosses
    std::uint8_t gold_drops{};
    std::uint8_t gold_max{};      // cash drops allowed from the current gold bomb
    std::uint8_t pad0a{};         // pad0a, pad1, pad2: DoubleTap's own state until ruleset 34 (the layout is serialized)
    std::uint8_t bomb_left{};     // recipe smart-bomb repeats still to fire
    std::uint8_t pump{};          // frames before a pump-action recipe (cool) may fire again
    std::uint8_t pad0b{};
    std::uint16_t gun_timer{};
    std::uint16_t clone_timer{};
    std::uint16_t pad1{};
    std::uint16_t gold_timer{};
    std::uint16_t ring_timer{};
    std::uint16_t trail_timer{};
    std::uint16_t boss_armor{};   // player[0] only: Widescreen boss contact cadence (all player shots)
    std::uint16_t bomb_timer{};
    std::uint16_t extra_frame{};  // low 16 bits of frame_number of the last recipe extra-shot volley
    std::uint16_t stun_cool{};    // frames before this player's hits may start another enemy freeze
    std::uint16_t shake_cool{};   // frames before this player's hits may queue another screen shake
    std::uint32_t pad2{};
    std::array<VariantAura, std::size_t(AuraSlot::Count)> aura{};
};
static_assert(sizeof(VariantPlayer) == 156);

struct VariantSpawn {            // queued from a retail hook, created at the next process dispatch
    std::uint8_t kind{}, owner{}, flags{}, pad{};    // kind: VariantSpawnKind; flags -> proc_flags
    std::uint16_t variant{}, age{};
    std::int32_t x{}, y{};        // world pixels
    std::int32_t vx{}, vy{};      // 16.16 velocity (fragments, pod shots)
};
static_assert(sizeof(VariantSpawn) == 24);

// Per-game drop memory of the Widescreen roll (docs/DROP_RATES.md). Updated only by
// the SEND_ICON icon roll from guest state; reset when the attract demo rolls an icon or
// the season/circuit goes backwards (a new game). Never fed from host/achievement data.
struct VariantRun {
    std::array<std::uint8_t, 48> seen{};  // bit v: variant v was offered this game (up to 384 variants)
    std::uint16_t offers{};               // variant-capable pickups rolled this game
    std::uint16_t progress{};             // season * 4 + circuit + 1 of the last roll (0 = no game yet)
    std::uint8_t dry{};                   // pickups since the last Powerful/Ultra offer
    std::uint8_t dry_ultra{};             // pickups since the last Ultra offer (saturates)
    std::uint8_t ultras{};                // Ultra offers this game (saturates)
    std::uint8_t pad{};
};
static_assert(sizeof(VariantRun) == 56);

struct VariantState {
    static constexpr std::uint32_t kVersion = 5;
    std::uint32_t version{kVersion};
    std::uint16_t stun_timer{};
    std::uint16_t spawn_count{};
    std::array<std::uint16_t, 420> icon{};       // per foreground object slot: rolled icon variant
    std::array<std::uint16_t, 420> obj_mark{};   // per object: low 16 bits of the frame it was last plowed
    std::array<std::uint16_t, 240> proc_var{};   // per process slot: owning Variant
    std::array<std::uint8_t, 240> proc_kind{};   // VariantChild
    std::array<std::uint8_t, 240> proc_owner{};  // player 1/2
    std::array<std::uint8_t, 240> proc_flags{};  // kVar* bits
    std::array<std::uint8_t, 240> proc_count{};  // recipe: enemies pierced
    std::array<std::uint8_t, 240> proc_bounce{}; // recipe: wall bounces taken
    std::array<std::uint8_t, 240> proc_pad{};
    std::array<std::uint16_t, 240> proc_aux{};   // fan index / pierce count / life / throw phase
    std::array<std::uint16_t, 240> proc_last{};  // last pierced object slot + 1
    std::array<std::uint16_t, 240> proc_step{};  // recipe: LP_TP steps lived
    std::array<std::int32_t, 240> proc_x{}, proc_y{}, proc_vx{}, proc_vy{};
    std::array<VariantPlayer, 2> player{};
    std::array<VariantSpawn, 64> spawn{};
    std::array<std::uint32_t, 4 * 420> queue_node{}; // display record -> object node (tinted DMA)
    // Quake Shell stun: each held enemy's own velocity, restored when the stun ends
    // (gang walk-ins outside the arena only "continue current direction").
    std::array<std::uint32_t, 420> stun_key{};   // object identity when saved; 0 = not held
    std::array<std::int32_t, 420> stun_vx{}, stun_vy{};
    VariantRun run{};                            // drop memory for this game (version 5)
};
static_assert(sizeof(VariantState) == 22552, "VariantState is serialized byte-for-byte; bump kVersion on layout changes");

// Pickup roll: icon subtype (ICONS.ASM ICINIT index - 1), VariantMode, boss room
// flag and a 64-bit hash of guest state. Returns Variant::None (the retail item) or
// a variant of that pickup's families (never a kVariantBossOk == false one in a boss
// room). Without `run` it is pure and stateless (tier weights of stage 0). With `run`
// it uses and updates the game's drop memory: stage tier weights (stage = circuit,
// +1 in a boss room, 3 in an encore season), unseen-this-game preference and the
// Powerful/Ultra pity timers (docs/DROP_RATES.md).
Variant variant_roll(unsigned icon_subtype, std::uint8_t mode, bool boss_room, std::uint64_t hash,
                     VariantRun* run = nullptr, unsigned stage = 0);
// Drop memory key for (season, circuit); a smaller key than the stored one starts a new game.
inline std::uint16_t variant_run_progress(unsigned season, unsigned circuit) {
    return std::uint16_t(season * 4u + (circuit < 3u ? circuit : 3u) + 1u);
}
// Widescreen SEND_ICON pickup type: the nine weapon/power-up families (no extra man, no key);
// the helper and spray pickups each carry two crazy.md families, so they come up twice as often.
unsigned pickup_type_roll(std::uint64_t hash);
// Pickup subtype (ICINIT index - 1) that carries variant v, or -1.
int variant_subtype(Variant v);
// The two original variants a pickup subtype carries (None when it carries none).
void variant_pair(unsigned icon_subtype, Variant& first, Variant& second);
// Every variant a pickup subtype can carry and the chance of the retail item (numerator/denominator).
std::size_t variant_pool(unsigned icon_subtype, const Variant** out);
// Drop weight of a tier within its pickup at stage 0 (circuit 1): Normal 12, Strong 8,
// Powerful 4, Ultra 2. kStageTierWeight escalates them through the game.
inline constexpr unsigned kTierWeight[5] = {0, 12, 8, 4, 2};
inline constexpr unsigned kStageTierWeight[4][5] = {
    {0, 12, 8, 4, 2},    // circuit 1
    {0, 12, 8, 5, 2},    // circuit 2, or a circuit 1 boss
    {0, 12, 9, 5, 3},    // circuit 3, or a circuit 2 boss
    {0, 11, 9, 6, 3},    // circuit 3 bosses, encore seasons
};
inline constexpr unsigned kNovelWeight = 8;     // within its tier an unseen-this-game variant weighs 8x
inline constexpr unsigned kPowerfulPity = 20;   // after 20 pickups without a Powerful+ offer the next is one
inline constexpr unsigned kUltraPity = 90;      // after 90 pickups without an Ultra offer the next is one

} // namespace stv::gsp
