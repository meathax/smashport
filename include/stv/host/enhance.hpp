#pragma once
// Host-only cosmetics. Input is a const RAM snapshot, never a Machine or CPU bus.
#include "stv/host/pc_settings.hpp"
#include "stv/host/player_markers.hpp"
#include "stv/gsp/object_lifecycle.hpp"
#include "stv/host/ray_scene.hpp"
#include "stv/host/room_cinema.hpp"
#include <array>
#include <cstdint>
#include <span>
#include <vector>
namespace stv::host {
enum class EffectKind : uint8_t { None, Projectile, Blood, Explosion, EnemyShot, FleshBreak, MetalBreak, Flame, Shrapnel };
enum class EffectElement : uint8_t { Default = 0, Fire, Cryo, Electric, Acid, Gold, Plasma, Kinetic, Heavy };
struct EffectObject { uint32_t slot{}, image{}; EffectKind kind{}; float x{}, y{}, vx{}, vy{}; uint16_t weapon{}; bool barrel{}; float muzzle_x{}, muzzle_y{}; bool raster_muzzle{}; float w{}, h{};
    uint16_t variant{}; uint8_t variant_tier{}; EffectElement element{}; uint8_t child_kind{}; uint32_t color{}; bool shotgun{}; bool companion{}; };
struct EffectTarget { uint32_t slot{}; float x{},y{},w{},h{}; bool metal{}; uint16_t oid{}; int paletteBank{-1}; };
struct HudRect { float x,y,w,h; };
struct HudPart : HudRect { int paletteBank{-1}; bool backdrop{}; bool scorePanel{}; };
struct TankShadow { int x{},y{},w{},h{}; uint16_t pen{}; };
struct ArenaGeometry { float left{},top{},right{},bottom{},gateLeft{},gateRight{}; unsigned openGates{}; std::vector<HudRect> solids; HudRect floor{};
    // Railed stair alcoves and window bays inside the floor rectangle:
    // presentation-only masks where floor deposits must not appear.
    std::vector<HudRect> recesses;
    // Visible width of each rear door leaf (40 shut, 4 retracted); -1 when not found.
    int doorLeft{-1},doorRight{-1}; };
struct RoomLamp {
    float x{}, y{}, height{}, radius{}, r{}, g{}, b{}, power{};
    float dx{}, dy{}, dz{}, cosOuter{-2.f}, cosInner{1.f}; // spot cone; cosOuter <= -1 is omnidirectional
    bool blast{}, fire{};   // an explosion, or something burning on the floor
};
struct ShadowCaster {
    float x,y,w,h,foot,palette,player,material{};
};
struct StudioCue {
    float mountX{},mountY{},aimX{},aimY{},doorX{},doorY{};
    float bossX{},bossY{};
    unsigned bossParts{};
    bool exit{},boss{};
};
struct DeathPose { uint32_t process{}; bool dead{}, visible{}; float x{}, y{}, height{}; };
enum BodyFlags : unsigned { MachinePart=1, BossPart=2, BlastDeath=4, BrokenJoint=8 };
struct EnemyRemains { float x{},y{},scale{}; uint32_t oid{},seed{},room{},upper{},lower{},flags{}; float blastDx{},blastDy{}; };
struct EnemyImpact {float x{},y{},dx{},dy{};uint32_t oid{},flags{},room{},paletteBank{};uint16_t weapon{};
    uint16_t variant{}; uint8_t variant_tier{}; EffectElement element{}; uint32_t color{}; bool companion{};};
struct CustomLight { float x{}, y{}, z{}, radius{}, r{}, g{}, b{}, power{}; };
struct PickupBurst { float x{}, y{}; uint8_t tier{}; EffectElement element{}; uint32_t color{}; bool emit_light{true}; uint16_t item{}; };
struct PickupIcon { uint32_t node{}; float x{},y{},radius{}; };
// Screen coordinates, before the optional centred 410-pixel aperture.
// Only the host consumes these records. No gameplay RNG or persistent state.
enum class ParticleCueKind : uint8_t {
    Collect, Offer, Ability, Deploy, Turret, Launch, Flight, Bounce, Impact,
    Blast, Patch, Beam, Arc, Solar, Frost, Fracture, Wreck, Gate, Exit, Boss
};
struct ParticleCue {
    ParticleCueKind kind{};
    float x{},y{},dx{},dy{};
    uint32_t tint{};
    uint16_t item{};
    uint8_t tier{};
    EffectElement element{};
    uint8_t owner{};
};
inline constexpr size_t kParticleCueCapacity=320;
struct BeamFx { float x0{}, y0{}, x1{}, y1{}; uint8_t kind{}, width{}, tier{}; EffectElement element{}; uint32_t color{}; };
// A fallen player's body (retail PDTH14, the contestant flat on the floor),
// decoded from the drawn object's own art and live display pens. World-space
// top-left; pixels are 0xffRRGGBB, 0 transparent. Presentation only.
inline constexpr uint32_t player_corpse_image=0xfffade20u;
struct PlayerCorpse { int x{},y{},w{},h{}; uint32_t room{}; std::vector<uint32_t> pixels; };
struct PlayerCorpseArt {
    std::span<const uint8_t> gfx;                       // retail art
    std::array<std::span<const uint8_t>,2> player_gfx;  // character art, used in its DMA bank
    std::array<int,2> player_bank{-1,-1};
    std::span<const uint32_t> pens;                     // display pens (characters/outfits applied)
    std::span<const uint8_t> shadow;                    // sprite_shadows mask over gfx; 2 = drop shadow
};
class PlayerCorpseTracker {
public:
    void observe(std::span<const uint16_t> ram, uint32_t room, const PlayerCorpseArt& art);
    std::vector<PlayerCorpse> take(uint32_t room);
private:
    uint32_t room_{};
    std::vector<std::array<int,2>> stamped_;
    std::vector<PlayerCorpse> pending_;
};
class EnemyRemainsTracker {
public:
    void observe(std::span<const uint16_t> ram, gsp::ObjectEvent event, uint32_t node, uint64_t cycle,
                 std::span<const uint8_t> gfx={},std::span<const uint32_t> pens={},uint32_t partner=0);
    std::vector<EnemyRemains> take(uint32_t room);
    std::vector<EnemyImpact> take_impacts(uint32_t room);
private:
    struct Slot {
        bool inserted{}, blasted{};
        EnemyRemains body{};
        float blastDx{},blastDy{};
        uint64_t contactExpires{};
    };
    struct BombOrigin { float x{},y{}; uint32_t room{}; bool valid{}; };
    std::array<BombOrigin,2> smartBombs_{};
    std::array<Slot,gsp::object_slots> slots_{};
    std::vector<EnemyRemains> retired_;
    std::vector<EnemyImpact> impacts_;
};
struct WallFlash { uint32_t slot{}; float x{},y{}; bool side{}; };   // where a shot has just met a wall (a side wall)
struct EffectScene {
    uint64_t frame{}; uint32_t room{}; int width{}, height{}, camera_x{}, camera_y{};
    bool valid{}; std::vector<EffectObject> objects;
    std::vector<RayBox> blockers; // artistic sprite proxies, never collision geometry
    std::vector<EffectTarget> targets;
    bool in_arena{};
    std::vector<ShadowCaster> casters;
    std::vector<HudPart> hud;
    ArenaGeometry geometry;
    StudioCue studio;
    std::array<RoomLamp,3> lamps{};
    std::array<DeathPose,2> players{};
    std::vector<EnemyRemains> remains;
    std::vector<EnemyImpact> impacts;
    std::vector<WallFlash> flashes;
    std::vector<PlayerCorpse> corpses;
    std::vector<gsp::VisibleMuzzle> visible_muzzles;
    bool roomIntro{};
    std::vector<TankShadow> tankShadows;
    std::vector<CustomLight> custom_lights;
    std::vector<PickupBurst> pickup_bursts;
    std::vector<BeamFx> turret_beams;
    uint16_t freeze_timer{};
    std::vector<PickupIcon> icons;
    std::vector<ParticleCue> particleAnchors;
    markers::Feet playerFeet{};
};
EffectScene observe_effect_scene(std::span<const uint16_t> ram, uint64_t frame, int width, int height, bool observe_objects=true,
                                 bool override_camera=false, int camera_x=0, int camera_y=0);
enum class ArenaEffect { Shockwave=7, Brass=9, Muzzle=10, PlayerBurst=18, EnemyBlast=19, MachineWound=20 };
inline unsigned arena_effect_mask(const PcSettings& s) {
    return (s.shockwaves ? 128u : 0u) | (s.brass ? 512u : 0u) | (s.muzzle_flash ? 1024u : 0u) |
        (s.persistent_gore ? 2048u : 0u) | (s.destruction ? (8192u | (1u<<20)) : 0u) | (s.weapon_impacts ? 32768u : 0u) | (s.fluid_smoke ? 65536u : 0u) |
        ((s.blood || s.persistent_gore) ? 1u<<18 : 0u) | (s.explosive_debris ? 1u<<19 : 0u);
}
struct EffectSpawn { float x{},y{},kind{},count{},radius{},power{},pad0{},pad1{}; };
// GPU spawn commands per frame (resident_effects.hlsl spawnData holds two float4 each).
inline constexpr size_t kEffectSpawnCapacity=512;
enum class ImpactTier : uint8_t { None, Small, Medium, Large };
// One cosmetic family per observed player projectile OID 0x4201..0x4206.
// Keep names identifier-neutral: the source labels for the six families are
// not reliable presentation metadata.
enum class WeaponFamily : uint8_t { Family1, Family2, Family3, Family4, Family5, Family6, Count };
enum class WeaponFxKind : uint8_t { Muzzle, Wake, Impact, Ricochet };
struct WeaponFxSignature {
    float muzzle{}, wake{}, impact{}, ricochet{};
    uint32_t color{};
};
inline constexpr std::array<WeaponFxSignature,size_t(WeaponFamily::Count)> weapon_fx_signatures{{
    {1.00f,.80f,.85f,.65f,0xffd6a0u},
    {1.18f,1.00f,.92f,.78f,0xffb44cu},
    {.92f,1.18f,1.00f,.86f,0xff8a3du},
    {1.42f,1.12f,1.38f,1.08f,0xff6336u},
    {.82f,1.35f,1.08f,.72f,0x8ceeffu},
    {1.10f,.95f,1.48f,1.15f,0xffb36cu}
}};
constexpr bool projectile_weapon_family(uint16_t weapon,WeaponFamily& family) {
    if(weapon<0x4201u || weapon>0x4206u)return false;
    family=static_cast<WeaponFamily>(weapon-0x4201u);return true;
}
struct ImpactDirectorState {
    // Final-presentation outputs only. Do not feed these values into game state,
    // collision, input, RNG, damage, or audio.
    ImpactTier tier{ImpactTier::None};
    float camera_trauma{};          // scalar in 0..1
    float zoom_punch{};             // additive final zoom factor; 0 is neutral
    float hit_flash{}, vignette{}, chromatic_split{}; // scalar in 0..1
};
struct WeaponFxEvent {
    float x{},y{},dx{},dy{},strength{};
    WeaponFamily family{WeaponFamily::Family1};
    WeaponFxKind kind{WeaponFxKind::Wake};
    uint32_t color{};
};
struct WeaponFxPacket {
    static constexpr size_t EventCapacity = 96;
    ImpactDirectorState director;
    std::array<WeaponFxEvent,EventCapacity> events{};
    uint32_t event_count{};
};
struct EffectPacket { std::vector<RoomLamp> dxrLights; // ray-traced gameplay lights, screen space
     float dt{}; bool reset{}; uint64_t serial{}; std::vector<EffectSpawn> spawns; std::vector<RayBox> boxes;
    bool in_arena{}; uint32_t room{}; uint64_t frame{}; int camera_x{},camera_y{};
    uint64_t roomAge{}; bool roomIntro{};
    std::vector<EnemyRemains> remains;
    std::vector<PlayerCorpse> corpses;
    std::vector<EffectTarget> foreground;
    // Player projectiles and hostile shots (screen space): light sources for
    // the ray-traced bounce gather. Enemy bodies alone are in `foreground`.
    std::vector<HudRect> lightSources;
    std::vector<ShadowCaster> casters;
    std::vector<HudPart> hud;
    ArenaGeometry geometry;
    StudioCue studio;
    RoomCinemaCue cinema;
    std::array<RoomLamp,3> lamps{};
    WeaponFxPacket weaponFx;
    std::vector<ParticleCue> particleCues;
    markers::Feet playerFeet{};
    std::vector<TankShadow> tankShadows;
};
inline constexpr std::size_t MaxGameplayLights = 10;
// Size of every explosion (fire, sparks, ring, light) against the original film-sized ones; user, 2026-12-26.
// resident_effects.hlsl has the same number as BlastSize.
inline constexpr float kBlastSize = .60f;
inline constexpr float kBlastEmbers = .50f;   // share of the former embers, burning pieces and floor fires
class EnhanceEffects {
public:
    static constexpr size_t Capacity = 1024;
    void reset();
    void reset_room_cinema() { roomCinema_.reset(); }
    void use_gpu_simulation(bool value) { resident_=value; reset(); reset_room_cinema(); }
    const EffectPacket& packet() const { return packet_; }
    void advance(const EffectScene&, const PcSettings&, float audioPulse=0);
    void compose(std::span<uint32_t> pixels, int width, int height, const PcSettings&) const;
    size_t count() const { return particles_.size(); }
    size_t voxel_count() const;
    const std::string& gpu_error() const { return gpu_error_; }
private:
    enum class Kind : uint8_t { Spark, Blood, Debris, Smoke, Fire, Voxel };
    struct Particle { Kind kind; float x,y,z,vx,vy,vz,life,total,size; uint32_t color; };
    void emit(Kind, float, float, int, bool inert=false);
    void reset_weapon_fx();
    void advance_weapon_fx(const EffectScene&, float, const PcSettings&);
    void queue_weapon_fx(WeaponFxKind,WeaponFamily,float,float,float,float,float,uint32_t color=0);
    void impact(ImpactTier tier, bool camera_motion=false, bool whole_picture=false);
    bool has_weapon_fx(WeaponFxKind,WeaponFamily,float,float) const;
    bool resident_{}; EffectPacket packet_{};
    float random();
    bool enabled(Kind, const PcSettings&) const;
    EffectScene previous_{};
    uint64_t roomStart_{},roomClockFrame_{};uint32_t roomClockRoom_{};bool roomClock_{};std::array<float,4> stepDistance_{};std::array<unsigned,2> nextFoot_{};
    bool primed_{};
    bool bossSmokeDeath_{};
    // One record per live explosion: every pool object has its own, and the host's synthetic
    // blasts (turrets, companions, players 3/4; ids 0xF4000000 up) share a second range.
    static constexpr std::size_t kBlastKeys=gsp::object_slots+256;
    static constexpr std::size_t blast_key(uint32_t slot){
        const uint32_t k=(slot-gsp::object_pool_base)/gsp::object_stride;
        return slot>=gsp::object_pool_base && k<gsp::object_slots ? k : gsp::object_slots+(slot&255);
    }
    // Per-slot explosion light age (fire colour ramp); per instance, cleared by reset().
    std::array<uint64_t,kBlastKeys> blastStart_{},blastSeen_{};
    // Per-slot blast style (0..5) picked at first sighting; tints its light.
    std::array<uint8_t,kBlastKeys> blastStyle_{};
    // Chained secondary detonations: next due frame and how many remain per slot.
    std::array<uint64_t,kBlastKeys> blastNext_{};
    std::array<uint8_t,kBlastKeys> blastLeft_{};
    std::array<uint8_t,kBlastKeys> blastPuff_{};   // 1: only the puff of a shot on a boss, not an explosion
    struct BossHit { float x{},y{}; uint64_t frame{}; uint32_t room{}; };   // room coordinates
    std::array<BossHit,16> bossHits_{}; unsigned bossHitNext_{};
    // Ground fires left by blasts, tracked so they can light the room while they burn.
    // Lifetimes match the GPU fire exactly (ground_fire_seconds).
    struct FireGroup{float x{},y{};uint64_t start{};float frames{};uint8_t style{};uint32_t room{};};
    std::array<FireGroup,64> fireGroups_{};
    unsigned fireNext_{};
    // Procedural fireball lights, alive for the GPU fireball's whole life (it outlasts
    // the retail explosion object). energy doubles as the light strength.
    struct BlastLight{float x{},y{};uint64_t start{};float frames{},energy{};uint8_t style{};uint32_t room{};};
    std::array<BlastLight,32> blastLights_{};
    unsigned blastLightNext_{};
    // Machines killed in the room smoulder (smoke, embers, a dim glow) where they fell; world coordinates.
    struct Wreck{float x{},y{};uint64_t start{};float frames{};uint32_t room{};};
    std::array<Wreck,10> wrecks_{};
    unsigned wreckNext_{};
    BossCinemaTracker roomCinema_;
    bool weaponFxObjectContinuity_{};
    uint32_t random_ = 0x51a7b10du;
    std::vector<Particle> particles_;
    mutable std::string gpu_error_;
    std::vector<uint64_t> contacts_;
};
}
