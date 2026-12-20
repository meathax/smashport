// Weapon/power-up variants (enhanced_l8_16_9 with variant_mode != 0).
// Every entry point is a retail hook bound by tools/gsp2cpp/emit.py; the
// translated program keeps running its own processes and objects. Variant
// children are ordinary retail weapon processes (WPN2/WPN3) created through a
// native copy of MPROC GETPRC, then steered at their own creation points.
// State lives in Machine::variants (serialized) and in guest RAM; every roll
// derives from guest state. Design and hook PCs: docs/WEAPON_VARIANTS.md.
#include "stv/gsp/machine.hpp"
#include "stv/gsp/ops.hpp"
#include "stv/gsp/scene.hpp"
#include "stv/gsp/variant_emblems.hpp"
#include "stv/gsp/companion_weapons.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace stv::gsp {

namespace {
// ---- L8 RAM / ROM addresses (bit addresses), verified against the translation index
constexpr u32 kActive = 0x01000000, kFree = 0x01000020, kObjLst = 0x01000040;
constexpr u32 kProcPool = 0x01086790, kProcStride = 0x5a0;
constexpr u32 kPlyrPrcs = 0x010de2b0, kPlyrObjs = 0x010dd780;
constexpr u32 kWorldTL = 0x01000280;         // [Y:X] packed
constexpr u32 kCircuit = 0x010eb610, kBossOn = 0x010de430, kGameState = 0x010865a0;
constexpr u32 kLasrX = 0x010ee9f0, kBDir = 0x010de480, kShkOn = 0x010eea48;
constexpr u32 kP1Data = 0x01086220;
// process fields
constexpr u32 PROCID = 0x20, PTIME = 0x30, PSPTR = 0x40, PA11 = 0x60, PA10 = 0x80, PA9 = 0xa0, PA8 = 0xc0, PWAKE = 0xe0;
constexpr u32 BLTDIR = 0x100, AGE = 0x110, MYPLYR = 0x138, HITS = 0x1a0, WPN_TYP = 0x198, PNUM = 0x1d8,
              SHOTCNT = 0x220, LEG_PRC = 0x2c0, LSRPTR = 0x2e0, TSO_PRC = 0x160, SHOECNT = 0x180;
// object fields
constexpr u32 OXVEL = 0x20, OYVEL = 0x40, OXVAL = 0x60, OXPOS = 0x70, OYVAL = 0x80, OYPOS = 0x90, OFLAGS = 0xb0,
              OSIZEX = 0xf0, OSIZEY = 0x100, OID = 0x150, OPLINK = 0x160;
// retail entry points
constexpr u32 WPN1 = 0xffe371d0, WPN1A = 0xffe370c0, WPN2 = 0xffe36d80, WPN2A = 0xffe36cd0, WPN3 = 0xffe36370,
              WPN3A = 0xffe362e0, WPN4 = 0xffe34e20, WPN5 = 0xffe34ae0, WPN5A = 0xffe34610, CHAINSAW = 0xffed29b0,
              RINGS = 0xffe10af0, LASER = 0xffed3d00, LASERDIE = 0xffed42f0, SBOMB = 0xffe30980, SBSND = 0xffe30630,
              CASH_LPQ = 0xffed88b0, SHAKE_CALL = 0xfff06540;
constexpr u32 KILL_BULL = 0xffe322d0, KILL_CBALL = 0xffee8210, KILL_PLYR = 0xffe19220;
constexpr u16 BULPID = 0x11e, LSRPID = 0xe7;

enum : u32 {
    H_TICK = 0xffe0a440, H_GETPRC = 0xffe0ac50, H_PICK = 0xffed6690, H_ICON = 0xffed6990,
    H_POW1ON = 0xffed25d0, H_POW2ON = 0xffed3ba0, H_SPRAYON = 0xffe31a80, H_PODON = 0xffe31cc0, H_EXTRA = 0xffe27880,
    H_GRENON = 0xffe31700, H_RINGON = 0xffe2fd40, H_NSTPON = 0xffe314c0, H_SHOEON = 0xffe30230, H_SMRTON = 0xffe30450,
    H_EXTRA_DO = 0xffe27920, H_FILL = 0xffe287e0, H_FIRE = 0xffe337a0, H_SPRAY_LOOP = 0xffe33c10,
    H_GREN_LOOP = 0xffe34320, H_ROCKET_LOOP = 0xffe34450, H_NEED_END = 0xffe36c60, H_DOIT = 0xffe373d0,
    H_LPTP = 0xffe37400, H_LP_WALL = 0xffe374a0, H_POD_DOME = 0xffe36510, H_POD_OBJ = 0xffe36540,
    H_POD_BOOM = 0xffe365d0, H_GREN_OBJ = 0xffe35160, H_GREN_BOOM = 0xffe35c10, H_MISS = 0xffe346f0,
    H_MISS_LOOP = 0xffe34720, H_MISS_WALL = 0xffe347c0, H_COLL = 0xffe557c0, H_RBTEXP = 0xfff2bb40,
    H_KILLPLYR = 0xffe19560, H_RINGS = 0xffe10af0, H_SHOECNT = 0xffe30360, H_STUFFVEL = 0xffe1ff50,
    H_SAWS = 0xffed2890, H_ORBIT1 = 0xffed2b90, H_ORBIT2 = 0xffed2c20, H_CHAINHIT = 0xffed3920,
    H_ENCIRCLE = 0xffed2cf0, H_HELPER = 0xffed4090, H_SBVICTIM = 1,
    H_VANISH1 = 0xffed6e10, H_VANISH2 = 0xffed7d30,   // SEND_ICON HH / prize HHZ: MOVE A8,A0 before DELOBJ
};
// redirect targets
constexpr u32 R_RETS = 0xffe33980, R_SPRAY_CREATE = 0xffe33b90, R_GREN_CREATE = 0xffe342a0, R_ROCKET_CREATE = 0xffe343d0,
              R_REGEXPNO = 0xffe37c30, R_C1 = 0xffe37660, R_GAMOK = 0xffe1a080, R_EXTRA_SKIP = 0xffe27940;

using V = Variant;
inline u16 vid(V v) { return u16(v); }

int proc_slot(u32 p) {
    const u32 o = p - kProcPool;
    return o < 240 * kProcStride && o % kProcStride == 0 ? int(o / kProcStride) : -1;
}
int obj_slot(u32 o) {
    const u32 d = o - object_pool_base;
    return d < object_slots * object_stride && d % object_stride == 0 ? int(d / object_stride) : -1;
}
u64 mix64(u64 x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
bool boss_type(unsigned type) { return type == 0x0a || type == 0x18 || type == 0x19; } // cobra, mutoid, flatface
// Compass 1..8 clockwise from up (SHOTS BULXV/BULYV order), x100 unit vectors.
constexpr int kDirX[8] = {0, 71, 100, 71, 0, -71, -100, -71};
constexpr int kDirY[8] = {-100, -71, 0, 71, 100, 71, 0, -71};
constexpr u16 kConvert[9] = {1, 5, 6, 3, 2, 4, 7, 8, 6};   // SHOTS CONVERT: B_DIR -> BLTDIR
// Q15 rotations for the Wall of Lead fan (A10 3..8) and twin seeker splay.
struct Rot { s32 c, s; };
constexpr Rot kFan[6] = {{32138, 6393}, {32138, -6393}, {27246, 18205}, {27246, -18205}, {23170, 23170}, {23170, -23170}};
constexpr Rot kSplay[2] = {{32522, 3993}, {32522, -3993}};   // +-7 degrees
constexpr Rot kSteer[2] = {{32748, 1143}, {32748, -1143}};   // +-2 degrees per frame
constexpr Rot kShard[3] = {{28378, 16384}, {32767, 0}, {28378, -16384}};   // +-30 degrees
void rotate(s32& x, s32& y, Rot r) {
    const s64 nx = (s64(x) * r.c - s64(y) * r.s) / 32768, ny = (s64(x) * r.s + s64(y) * r.c) / 32768;
    x = s32(nx); y = s32(ny);
}
// Integer trigonometry (generated Q15 table): replays and netplay never touch libm.
s32 sin_q15(int deg) {
    deg %= 360;
    if (deg < 0) deg += 360;
    if (deg <= 90) return kSinQ15[deg];
    if (deg <= 180) return kSinQ15[180 - deg];
    if (deg <= 270) return -kSinQ15[deg - 180];
    return -kSinQ15[360 - deg];
}
s32 cos_q15(int deg) { return sin_q15(deg + 90); }
void rotate_deg(s32& x, s32& y, int deg) { if (deg % 360) rotate(x, y, Rot{cos_q15(deg), sin_q15(deg)}); }
u64 isqrt(u64 n) {
    u64 r = 0, b = 1ull << 62;
    while (b > n) b >>= 2;
    while (b) {
        if (n >= r + b) { n -= r + b; r = (r >> 1) + b; } else r >>= 1;
        b >>= 2;
    }
    return r;
}
// Scale (x, y) to length `speed` (both in the same fixed-point unit).
void set_length(s32& x, s32& y, s32 speed) {
    const u64 len = isqrt(u64(s64(x) * x + s64(y) * y));
    if (!len) { x = speed; y = 0; return; }
    x = s32(s64(x) * speed / s64(len)); y = s32(s64(y) * speed / s64(len));
}
// Recipe of a catalogue variant (ids 21..300); the original 20 stay hand-coded.
const VariantRecipe* recipe_of(u16 v) { return v > kLegacyVariants && v < kVariantCount ? &kVariantRecipe[v] : nullptr; }
const CompanionWeaponSpec* companion_spec_of(u16 v) {
    if (v < kCompanionWeaponTagBase) return nullptr;
    const unsigned idx = v - kCompanionWeaponTagBase;
    return idx < unsigned(kCompanionCharacterCount) ? &kCompanionWeapons[idx] : nullptr;
}
bool burst_empty(const VariantBurst& b) { return !b.blasts && !b.frags && !b.patch && !b.cash && !b.stun && !b.shake; }
using F = VariantFamily;
bool fam(const VariantRecipe* r, F f) { return r && r->family == u8(f); }
bool is_clone(u16 v) { const VariantRecipe* r = recipe_of(v); return v == u16(Variant::Clone) || (r && r->clone); }
bool is_thrown(u16 v) { const VariantRecipe* r = recipe_of(v); return v == u16(Variant::ThrownBlades) || (r && r->thrown); }
} // namespace

// Exactly uniform 0..n-1 from a guest-derived hash: reject the top partial
// block of the 64-bit range so no outcome gets an extra share.
static unsigned uniform(std::uint64_t h, unsigned n) {
    const std::uint64_t limit = ~0ull - (~0ull % n);
    while (h >= limit) h = mix64(h);
    return unsigned(h % n);
}

// crazy.md families carried by each pickup subtype (ICINIT index - 1). The helper
// pickup carries the rifle modifications, companions, and deployable turrets; the spray
// pickup carries spread shots and shotguns; every other pickup carries one family.
static unsigned families_of(unsigned sub, F out[3]) {
    switch (sub) {
    case 0: out[0] = F::Saws; return 1;
    case 1: out[0] = F::Rifle; out[1] = F::Helper; out[2] = F::Turret; return 3;
    case 2: out[0] = F::Spread; out[1] = F::Shotgun; return 2;
    case 3: out[0] = F::Pod; return 1;
    case 4: out[0] = F::ExtraMan; return 1;
    case 5: out[0] = F::Lobber; return 1;
    case 6: out[0] = F::Shield; return 1;
    case 7: out[0] = F::Rocket; return 1;
    case 9: out[0] = F::Boots; return 1;
    case 10: out[0] = F::Smart; return 1;
    default: return 0;
    }
}

std::size_t variant_pool(unsigned sub, const Variant** out) {
    struct Pools { Variant v[12][80]; std::size_t n[12]; };
    static const Pools pools = [] {
        Pools p{};
        for (unsigned s = 0; s < 12; ++s) {
            F f[3];
            const unsigned nf = families_of(s, f);
            for (std::size_t i = 1; i < kVariantCount; ++i)
                for (unsigned j = 0; j < nf; ++j)
                    if (kVariantRecipe[i].family == u8(f[j]) && p.n[s] < 80) p.v[s][p.n[s]++] = Variant(i);
        }
        return p;
    }();
    if (sub >= 12) { *out = nullptr; return 0; }
    *out = pools.v[sub];
    return pools.n[sub];
}

// Every pickup is its retail item or one of its families' variants. The retail
// item keeps 1/3 of a one-family pickup and 1/6 of a two-family pickup (those
// pickups come up twice as often, so every retail item keeps one share); the
// variants split the rest by tier weight (stage 0: Normal 12, Strong 8, Powerful 4,
// Ultra 2 per variant; kStageTierWeight escalates later circuits and boss rooms). With
// the game's drop memory (`run`), variants not yet offered this game weigh kNovelWeight
// times more within their tier (the tier odds stay the stage's), and a dry spell of
// kPowerfulPity pickups (kUltraPity for Ultras) makes the next pickup a Powerful+
// (Ultra) variant of its families instead. Boss rooms never offer a
// kVariantBossOk == false variant. The key pickup (subtype 8) has no variants.
// docs/DROP_RATES.md has the model and numbers. Both modes share it.
static_assert(sizeof(kVariantBossOk) / sizeof(kVariantBossOk[0]) == kVariantCount);
Variant variant_roll(unsigned sub, std::uint8_t mode, bool boss, std::uint64_t h, VariantRun* run, unsigned stage) {
    if (mode == 0) return V::None;
    const Variant* pool = nullptr;
    const std::size_t n = variant_pool(sub, &pool);
    if (!n) return V::None;
    const unsigned* tw = kStageTierWeight[stage < 4 ? stage : 3];
    auto ok = [&](Variant v, int floor) { return variant_tier(v) >= floor && (!boss || kVariantBossOk[std::size_t(v)]); };
    // Tier first: tier t weighs (stage tier weight) x (eligible variants of tier t in this
    // pickup), so novelty never shifts the tier odds; then a variant of that tier, unseen ones
    // weighing kNovelWeight. A pity floor this pickup cannot meet falls back (Ultra -> Powerful -> any).
    int floor = run && run->dry_ultra >= kUltraPity ? 4 : run && run->dry >= kPowerfulPity ? 3 : 1;
    u64 tier_total[5]{}, total = 0;
    for (;;) {
        total = 0;
        for (int t = 1; t <= 4; ++t) tier_total[t] = 0;
        for (std::size_t i = 0; i < n; ++i)
            if (ok(pool[i], floor)) tier_total[variant_tier(pool[i])] += tw[variant_tier(pool[i])];
        for (int t = 1; t <= 4; ++t) total += tier_total[t];
        if (total || floor == 1) break;
        floor = floor == 4 ? 3 : 1;
    }
    Variant out = V::None;
    if (total) {
        u64 w;
        bool retail = false;
        if (floor == 1) {
            F f[3];
            const unsigned den = 3u * families_of(sub, f);
            const u64 u = uniform(h, unsigned(total * den));
            retail = u < total;
            w = retail ? 0 : (u - total) / (den - 1);
        } else {
            w = uniform(h, unsigned(total));
        }
        if (!retail) {
            int tier = 4;
            for (int t = 1; t <= 4; ++t) {
                if (w < tier_total[t]) { tier = t; break; }
                w -= tier_total[t];
            }
            auto vw = [&](Variant v) -> unsigned {
                if (variant_tier(v) != tier || !ok(v, floor)) return 0;
                const bool seen = run && ((run->seen[std::size_t(v) >> 3] >> (std::size_t(v) & 7)) & 1) != 0;
                return run && !seen ? kNovelWeight : 1u;
            };
            unsigned sum = 0;
            for (std::size_t i = 0; i < n; ++i) sum += vw(pool[i]);
            unsigned x = uniform(mix64(h ^ 0x6a09e667f3bcc909ull), sum);
            for (std::size_t i = 0; i < n; ++i) {
                const unsigned k = vw(pool[i]);
                if (x < k) { out = pool[i]; break; }
                x -= k;
            }
        }
    }
    if (run) {
        const int t = variant_tier(out);
        if (run->offers < 0xffff) ++run->offers;
        if (out != V::None) run->seen[std::size_t(out) >> 3] |= u8(1u << (std::size_t(out) & 7));
        run->dry = t >= 3 ? 0 : u8(std::min(255, run->dry + 1));
        run->dry_ultra = t == 4 ? 0 : u8(std::min(255, run->dry_ultra + 1));
        if (t == 4 && run->ultras < 255) ++run->ultras;
    }
    return out;
}

// Pickup subtype (ICINIT index - 1) that carries variant v, or -1.
int variant_subtype(Variant v) {
    switch (variant_family(v)) {
    case F::Saws: return 0;
    case F::Rifle: case F::Helper: case F::Turret: return 1;
    case F::Spread: case F::Shotgun: return 2;
    case F::Pod: return 3;
    case F::ExtraMan: return 4;
    case F::Lobber: return 5;
    case F::Shield: return 6;
    case F::Rocket: return 7;
    case F::Boots: return 9;
    case F::Smart: return 10;
    default: return -1;
    }
}

unsigned pickup_type_roll(std::uint64_t h) {
    // ICINIT types: BLD HLPR SPRY POD GREN RING NSTP SHOE SMART. XTRAX 5 and
    // KEYX 7 are never produced or replaced, so the extra man and the key keep
    // the exact retail per-room table chance (and the retail FREETOT cap).
    // HLPR carries 3 crazy.md families (Rifle, Helper, Turret) and SPRY carries 2 (Spread, Shotgun).
    constexpr unsigned kTypes[12] = {1, 2, 2, 2, 3, 3, 4, 6, 8, 9, 10, 11};
    return kTypes[uniform(h, 12)];
}

void variant_pair(unsigned sub, Variant& a, Variant& b) {
    switch (sub) {
    case 0: a = V::BuzzStorm; b = V::ThrownBlades; return;            // blades
    case 1: a = V::HotLead; b = V::RicochetRounds; return;            // helper pickup: default-gun variants
    case 2: a = V::WallOfLead; b = V::ShrapnelSpread; return;         // spray
    case 3: a = V::ClusterGrenade; b = V::NapalmGrenade; return;      // pod bombs
    case 4: a = V::Clone; b = V::LastStand; return;                   // extra man
    case 5: a = V::MortarBarrage; b = V::QuakeShell; return;          // grenade lobber
    case 6: a = V::Reflector; b = V::ShockwaveShield; return;         // force field
    case 7: a = V::TunnelRocket; b = V::TwinSeekers; return;          // non-stop rockets
    case 9: a = V::Afterburner; b = V::BulldozerBoots; return;        // shoes
    case 10: a = V::DoubleTap; b = V::GoldRushBomb; return;           // smart bomb
    default: a = b = V::None; return;
    }
}

namespace {
constexpr u16 kItemGrace = 20;   // dispatch passes an item emitter waits for its retail process
// Steering (curve, homing) stops after this many steps when a recipe sets no life,
// so a circling or orbiting rocket always straightens out and reaches a wall.
constexpr u16 kSteerCap = 120;
struct Ctx {
    Machine& m;
    Cpu& c;
    VariantState& s;
    // 16-bit fields may sit on byte boundaries (WPN_TYP is PDATA+152).
    u16 w(u32 a) { return u16(rfield(m, a, 16)); }
    u32 l(u32 a) { return rlong(m, a); }
    void ww(u32 a, u16 v) { wfield(m, a, v, 16); }
    void wl(u32 a, u32 v) { wlong(m, a, v); }
    // player 0/1 from a torso/legs process, or -1
    int player_of_proc(u32 p) {
        if (proc_slot(p) < 0) return -1;
        for (int k = 0; k < 2; ++k) if (l(kPlyrPrcs + k * 32) == p) return k;
        const u32 torso = l(p + TSO_PRC);
        for (int k = 0; k < 2; ++k) if (proc_slot(torso) >= 0 && l(kPlyrPrcs + k * 32) == torso) return k;
        return -1;
    }
    int player_of_obj(u32 o) {
        if (obj_slot(o) < 0) return -1;
        const u16 id = w(o + OID);
        if (id == 0x4101 || id == 0x4102) return id - 0x4101;
        return player_of_proc(l(o + OPLINK));
    }
    u32 torso_proc(int p) { return l(kPlyrPrcs + p * 32); }
    u32 torso_obj(int p) { const u32 o = l(kPlyrObjs + p * 32); return obj_slot(o) >= 0 ? o : 0; }
    Variant weapon(int p, unsigned type) {
        if (p < 0 || p > 1) return V::None;
        auto& pl = s.player[p];
        const u32 tp = torso_proc(p);
        if (!pl.weapon || pl.weapon_type != type || proc_slot(tp) < 0 || w(tp + WPN_TYP) != type) return V::None;
        return Variant(pl.weapon);
    }
    s32 cx(u32 o) { return s16(w(o + OXPOS)) + s32(w(o + OSIZEX)) / 2; }
    s32 cy(u32 o) { return s16(w(o + OYPOS)) + s32(w(o + OSIZEY)) / 2; }
    bool queue(VariantSpawnKind kind, Variant v, int owner, s32 x, s32 y, u16 age = 1, s32 vx = 0, s32 vy = 0, u8 flags = 0) {
        if (s.spawn_count >= s.spawn.size()) return false;
        s.spawn[s.spawn_count++] = {u8(kind), u8(owner + 1), flags, 0, vid(v), age, x, y, vx, vy};
        return true;
    }
    // ---- recipe engine helpers
    void arena(s32& x0, s32& y0, s32& x1, s32& y1) {
        const u32 tl = l(kWorldTL);
        const bool e = enhanced_scene(m);
        x0 = s16(tl) + (e ? 0x24 : 0x20); x1 = s16(tl) + (e ? 0x200 : 0x173);
        y0 = s16(tl >> 16) + 0x21; y1 = s16(tl >> 16) + 0xfc;
    }
    template <class Fn> void each_enemy(Fn&& f) {
        for (u32 n = l(kObjLst), guard = 0; n && guard < object_slots; n = l(n), ++guard) {
            const int e = obj_slot(n);
            if (e < 0) break;
            const u16 fl = w(n + OFLAGS);
            if (!(fl & 0x8000) || (fl & 0x0900)) continue;
            const u16 id = w(n + OID);
            if ((id & 0xe000) != 0x8000 && (!m.enhanced || id != 0x0b00)) continue;
            const unsigned type = (id >> 8) & 0x1f;
            if (type == 0x15 || type == 0x16 || type == 0x05) continue;
            if (type == 0x0a && (id & 0xff) == 0x40) continue;
            f(n, e, type);
        }
    }
    bool nearest_enemy(s32 x, s32 y, s32 range, s32& ex, s32& ey) {
        s64 best = s64(range) * range;
        bool found = false;
        each_enemy([&](u32 n, int, unsigned) {
            const s32 dx = cx(n) - x, dy = cy(n) - y;
            const s64 d = s64(dx) * dx + s64(dy) * dy;
            if (d < best) { best = d; ex = cx(n); ey = cy(n); found = true; }
        });
        return found;
    }
    bool random_enemy(u64 h, s32& ex, s32& ey) {
        unsigned count = 0;
        each_enemy([&](u32, int, unsigned) { ++count; });
        if (!count) return false;
        unsigned pick = unsigned(h % count), i = 0;
        bool found = false;
        each_enemy([&](u32 n, int, unsigned) { if (i++ == pick) { ex = cx(n); ey = cy(n); found = true; } });
        return found;
    }
    // The biggest live target in the arena (ROBO.EQU types): a boss, then tank / torso /
    // Mr. Shrapnel / hulk, then snake / orb / galaga / wall man, then anything else
    // (grunts, mines). Equal weights go to the one nearest (x, y), so an ordinary
    // grunt room still always has a target.
    static int enemy_weight(unsigned type) {
        if (boss_type(type)) return 3;
        if (type == 0x0e || type == 0x11 || type == 0x10 || type == 0x06) return 2;
        if (type == 0x12 || type == 0x04 || type == 0x09 || type == 0x08) return 1;
        return 0;
    }
    bool heavy_enemy(s32 x, s32 y, s32& ex, s32& ey) {
        int best_w = -1;
        s64 best = 0;
        each_enemy([&](u32 n, int, unsigned type) {
            const int wt = enemy_weight(type);
            const s32 dx = cx(n) - x, dy = cy(n) - y;
            const s64 d = s64(dx) * dx + s64(dy) * dy;
            if (wt > best_w || (wt == best_w && d < best)) { best_w = wt; best = d; ex = cx(n); ey = cy(n); }
        });
        return best_w >= 0;
    }
    // Aim of the last trigger (SHOTS B_DIR) as a compass unit vector (x100).
    void aim(s32& ax, s32& ay) {
        const u16 bdir = w(kBDir);
        const unsigned dir = bdir >= 1 && bdir <= 9 ? kConvert[bdir - 1] : 1;
        ax = kDirX[(dir - 1) & 7]; ay = kDirY[(dir - 1) & 7];
    }
    // Spawn a burst at world (x, y). (rx, ry) is the reference direction (forward,
    // backward, sides); parts: 1 = everything but pellets, 2 = pellets, 3 = all.
    // Every child is secondary: it never bursts again, so nothing chains forever.
    void burst(const VariantBurst& b, u16 v, int p, s32 x, s32 y, s32 rx, s32 ry, u16 phase, unsigned parts = 3) {
        const Variant var = Variant(v);
        if ((parts & 1) && b.blasts) {
            const s32 radius = b.blasts > 1 ? (b.radius ? b.radius : 12) : 0;
            if (!radius) {
                queue(VariantSpawnKind::Blast, var, p, x, y, 1, 0, 0, kVarSecondary);
            } else if (b.blasts >= 6 && radius >= 24) {
                // Concentric detonation (core + inner ring + outer ring) so mega-blasts fill the screen.
                queue(VariantSpawnKind::Blast, var, p, x, y, 1, 0, 0, kVarSecondary);
                const int inner = (b.blasts - 1) / 3;
                const int outer = int(b.blasts) - 1 - inner;
                const s32 r_in = radius / 2;
                for (int i = 0; i < inner; ++i) {
                    const int a = int(phase) * 29 + 180 / std::max(1, inner) + i * 360 / std::max(1, inner);
                    queue(VariantSpawnKind::Blast, var, p, x + cos_q15(a) * r_in / 32768, y + sin_q15(a) * r_in / 32768, 1, 0, 0, kVarSecondary);
                }
                for (int i = 0; i < outer; ++i) {
                    const int a = int(phase) * 29 + i * 360 / std::max(1, outer);
                    queue(VariantSpawnKind::Blast, var, p, x + cos_q15(a) * radius / 32768, y + sin_q15(a) * radius / 32768, 1, 0, 0, kVarSecondary);
                }
            } else {
                for (int i = 0; i < b.blasts; ++i) {
                    const int a = int(phase) * 29 + i * 360 / b.blasts;
                    queue(VariantSpawnKind::Blast, var, p, x + cos_q15(a) * radius / 32768, y + sin_q15(a) * radius / 32768, 1, 0, 0, kVarSecondary);
                }
            }
        }
        if ((parts & 2) && b.frags) {
            const s32 speed = s32(b.fspeed ? b.fspeed : 20) << 14;   // quarter pixels -> 16.16
            const u16 life = b.flife ? b.flife : 16;
            s32 bx = rx, by = ry;
            if (b.dir == 4) { s32 ex, ey; if (nearest_enemy(x, y, 260, ex, ey)) { bx = ex - x; by = ey - y; } }
            if (b.dir == 5) { s32 x0, y0, x1, y1; arena(x0, y0, x1, y1); bx = (x0 + x1) / 2 - x; by = (y0 + y1) / 2 - y; }
            if (b.dir == 2) { bx = -bx; by = -by; }
            const bool radial = b.dir == 0 || (bx == 0 && by == 0);
            for (int i = 0; i < b.frags; ++i) {
                s32 vx, vy;
                if (radial) {
                    vx = speed; vy = 0;
                    rotate_deg(vx, vy, int(phase) * 23 + i * 360 / b.frags);
                } else {
                    vx = bx; vy = by;
                    set_length(vx, vy, speed);
                    int off = 0;
                    if (b.dir == 3) {   // both sides: alternate +90 / -90, spread within each side
                        const int side = (i & 1) ? -90 : 90, per = (b.frags + 1) / 2, j = i / 2;
                        off = side + (b.cone && per > 1 ? -b.cone / 2 + b.cone * j / (per - 1) : 0);
                    } else if (b.cone && b.frags > 1) off = -b.cone / 2 + b.cone * i / (b.frags - 1);
                    rotate_deg(vx, vy, off);
                }
                queue(VariantSpawnKind::Fragment, var, p, x, y, life, vx, vy, kVarSecondary);
            }
        }
        if (!(parts & 1)) return;
        if (b.patch && live_children(VariantChild::Patch, p) < kPatchCap) queue(VariantSpawnKind::Patch, var, p, x, y, u16(b.patch * 2), 0, 0, kVarSecondary);
        if (b.cash) {
            const u64 h = mix64(m.frame_number * 0x9e3779b97f4a7c15ull ^ (u64(u32(x)) << 20) ^ (u64(u32(y)) << 40) ^ phase);
            if (b.cash == 1 || h % b.cash == 0) queue(VariantSpawnKind::Cash, var, p, x, y);
        }
        if (b.stun) stun(p, b.stun);
        if (b.shake) shake(var, p, b.shake);
    }
    // Hit point and reference direction both known: non-pellet parts at the target,
    // pellets from `from` toward it.
    void strike(const VariantBurst& b, u16 v, int p, s32 fx, s32 fy, s32 tx, s32 ty, u16 phase) {
        burst(b, v, p, tx, ty, tx - fx, ty - fy, phase, 1);
        VariantBurst aimed = b;
        if (aimed.dir == 0 || aimed.dir == 4) aimed.dir = 1;
        burst(aimed, v, p, fx, fy, tx - fx, ty - fy, phase, 2);
    }
    // Extra projectiles of a recipe volley: angle offset (degrees) and lane offset (px) of shot i.
    static void volley_slot(const VariantRecipe& r, int i, u64 h, int& angle, int& lane, bool& mirror) {
        const int k = i / 2 + 1, sign = (i & 1) ? -1 : 1;
        angle = 0; lane = 0; mirror = (i & 1) != 0;
        switch (r.pattern) {
        case 1: angle = 180 + (i ? sign * k * r.fan / 2 : 0); break;                 // rear
        case 2: angle = sign * 90 + (i >= 2 ? sign * (k - 1) * r.fan : 0); break;  // sides
        case 3: angle = (i + 1) * 360 / (r.extra + 1); break;                       // ring
        case 4: lane = sign * k * std::max<int>(r.fan, 6); break;                   // parallel lanes
        case 5: angle = int(h % (2u * r.fan + 1)) - r.fan; break;                   // jitter
        default: angle = sign * k * r.fan; break;                                   // fan
        }
    }
    // Recipe steering for one LP_TP / LPZ_TP step of object o (process slot k).
    void steer(const VariantRecipe& r, int k, u32 o) {
        if (obj_slot(o) < 0) return;
        s32 vx = s32(l(o + OXVEL)), vy = s32(l(o + OYVEL));
        const u16 step = ++s.proc_step[k];
        bool changed = false;
        const bool steering = step <= (r.life ? r.life : kSteerCap);
        if (r.curve && steering) {
            int deg = r.curve;
            if (r.wave && ((step / r.wave) & 1)) deg = -deg;
            if (s.proc_pad[k] & 1) deg = -deg;
            rotate_deg(vx, vy, deg); changed = true;
        }
        if (r.home && steering) {
            s32 ex, ey;
            if (nearest_enemy(cx(o), cy(o), 220, ex, ey)) {
                const s64 cross = s64(vx >> 8) * (ey - cy(o)) - s64(vy >> 8) * (ex - cx(o));
                rotate_deg(vx, vy, cross < 0 ? -r.home : r.home); changed = true;
            }
        }
        if (r.boomerang && step == r.boomerang) { vx = -vx; vy = -vy; s.proc_last[k] = 0; changed = true; }
        if (changed) { wl(o + OXVEL, u32(vx)); wl(o + OYVEL, u32(vy)); }
    }
    // Companion signature weapon steering (curve, sine wave, mild homing, boomerang).
    void steer_companion(const CompanionWeaponSpec& cw, int k, u32 o) {
        if (obj_slot(o) < 0) return;
        s32 vx = s32(l(o + OXVEL)), vy = s32(l(o + OYVEL));
        const u16 step = ++s.proc_step[k];
        bool changed = false;
        const bool steering = step <= (cw.life ? cw.life : kSteerCap);
        if (cw.curve && steering) {
            int deg = cw.curve;
            if (cw.wave && ((step / cw.wave) & 1)) deg = -deg;
            if (s.proc_pad[k] & 0x80u) deg = -deg;
            rotate_deg(vx, vy, deg); changed = true;
        }
        if (cw.home && steering) {
            s32 ex, ey;
            if (nearest_enemy(cx(o), cy(o), 220, ex, ey)) {
                const s64 cross = s64(vx >> 8) * (ey - cy(o)) - s64(vy >> 8) * (ex - cx(o));
                rotate_deg(vx, vy, cross < 0 ? -cw.home : cw.home); changed = true;
            }
        }
        if (cw.boomerang && step == cw.boomerang) { vx = -vx; vy = -vy; s.proc_last[k] = 0; changed = true; }
        if (changed) { wl(o + OXVEL, u32(vx)); wl(o + OYVEL, u32(vy)); }
    }
    // A recipe item's periodic emission from player p.
    void emit(const VariantRecipe& r, u16 v, int p, VariantAura& a) {
        const u32 t = torso_obj(p);
        if (!t) return;
        s32 ox = cx(t), oy = cy(t);
        if (r.origin == 1) {   // the POW2 helper satellite, when one is out
            const u32 tp = torso_proc(p);
            const u32 hob = proc_slot(tp) >= 0 ? l(tp + LSRPTR) : 0;
            if (obj_slot(hob) >= 0 && (w(hob + OID) & 0xff00) == 0x4f00) { ox = cx(hob); oy = cy(hob); }
        } else if (r.origin == 2) {
            s32 x0, y0, x1, y1; arena(x0, y0, x1, y1); ox = x0 + x1 - ox;
        } else if (r.origin == 3) { ox = a.x; oy = a.y; }
        s32 ax, ay; aim(ax, ay);
        const u16 ph = a.phase;
        const int n = std::max<int>(1, r.count);
        s32 x0, y0, x1, y1; arena(x0, y0, x1, y1);
        const u64 h0 = mix64(m.frame_number * 0x100000001b3ull ^ (u64(v) << 32) ^ (u64(p) << 48) ^ ph);
        switch (r.target) {
        case 1: case 2: {
            for (int j = 0; j < n; ++j) {
                s32 ex, ey;
                const bool ok = r.target == 1 ? nearest_enemy(ox, oy, 260, ex, ey) : random_enemy(mix64(h0 + u64(j)), ex, ey);
                if (ok) strike(r.emit, v, p, ox, oy, ex, ey, u16(ph + j));
            }
            break;
        }
        case 13: case 14: {   // the biggest target: 13 shoots it from the origin, 14 bursts from its position
            s32 ex, ey;
            if (!heavy_enemy(ox, oy, ex, ey)) break;
            for (int j = 0; j < n; ++j) {
                if (r.target == 13) strike(r.emit, v, p, ox, oy, ex, ey, u16(ph + j));
                else burst(r.emit, v, p, ex, ey, ex - ox, ey - oy, u16(ph + j));
            }
            break;
        }
        case 3: case 4: {
            VariantBurst b = r.emit;
            if (b.dir == 0) b.dir = 1;
            const s32 s = r.target == 3 ? 1 : -1;
            for (int j = 0; j < n; ++j) burst(b, v, p, ox, oy, ax * s, ay * s, u16(ph + j));
            break;
        }
        case 5:
            for (int j = 0; j < n; ++j) {
                const u64 h = mix64(h0 + u64(j) * 977);
                burst(r.emit, v, p, x0 + s32(h % u64(x1 - x0)), y0 + s32((h >> 24) % u64(y1 - y0)), ax, ay, u16(ph + j));
            }
            break;
        case 6: case 11: {   // sweeping rows / columns of strikes across the arena
            constexpr int kLanes = 6, kPoints = 5;
            const int lane = ph % kLanes;
            for (int j = 0; j < kPoints; ++j) {
                const s32 x = r.target == 6 ? x0 + (x1 - x0) * (2 * j + 1) / (2 * kPoints) : x0 + (x1 - x0) * (2 * lane + 1) / (2 * kLanes);
                const s32 y = r.target == 6 ? y0 + (y1 - y0) * (2 * lane + 1) / (2 * kLanes) : y0 + (y1 - y0) * (2 * j + 1) / (2 * kPoints);
                burst(r.emit, v, p, x, y, r.target == 6 ? 0 : 100, r.target == 6 ? 100 : 0, u16(ph + j));
            }
            break;
        }
        case 7: {   // ring expanding over successive emissions
            VariantBurst b = r.emit;
            b.radius = u8(std::min(250, int(b.radius ? b.radius : 20) * (1 + ph % 3)));
            burst(b, v, p, ox, oy, ax, ay, ph);
            break;
        }
        case 9:   // from the arena walls toward its centre
            for (int j = 0; j < n; ++j) {
                const u64 h = mix64(h0 + u64(j) * 131);
                const int side = int((ph + j) & 3);
                const s32 along = s32(h % 1000);
                const s32 x = side < 2 ? (side == 0 ? x0 + 4 : x1 - 4) : x0 + (x1 - x0) * along / 1000;
                const s32 y = side < 2 ? y0 + (y1 - y0) * along / 1000 : (side == 2 ? y0 + 4 : y1 - 4);
                VariantBurst b = r.emit;
                if (b.dir == 0) b.dir = 5;
                burst(b, v, p, x, y, 0, 0, u16(ph + j));
            }
            break;
        case 10: {   // every enemy near the origin, nearest first up to `count`
            int hits = 0;
            each_enemy([&](u32 e, int, unsigned) {
                const s32 dx = cx(e) - ox, dy = cy(e) - oy;
                if (hits < n && dx * dx + dy * dy <= 110 * 110) { strike(r.emit, v, p, ox, oy, cx(e), cy(e), u16(ph + hits)); ++hits; }
            });
            break;
        }
        case 12: burst(r.emit, v, p, ox - 2, oy + 18, -ax, -ay, ph); break;   // footprints
        default: burst(r.emit, v, p, ox, oy, ax, ay, ph); break;               // 0 origin, 8 spiral
        }
        ++a.phase;
    }
    bool saws_alive(int p, u16 v) {
        bool any = false;
        each_active([&](u32, int k) { if (s.proc_var[k] == v && s.proc_owner[k] == p + 1 && x_chainsaw(k)) any = true; });
        return any;
    }
    bool x_chainsaw(int k) { return s.proc_kind[k] == u8(VariantChild::None) || s.proc_kind[k] == u8(VariantChild::Thrown); }
    void arm_aura(int p, AuraSlot slot, u16 v, u16 timer) {
        const VariantRecipe* r = recipe_of(v);
        auto& a = s.player[p].aura[std::size_t(slot)];
        if (!r || !r->every) { a = {}; return; }
        a = {};
        a.var = v; a.timer = timer;
        if (const u32 t = torso_obj(p)) { a.x = cx(t); a.y = cy(t); }
    }
    template <class F> void each_active(F&& f) {
        u32 p = l(kActive);
        for (int guard = 0; p && guard < 240; ++guard) {
            if (proc_slot(p) < 0) return;
            f(p, proc_slot(p));
            p = l(p);
        }
    }
    // Free retail processes; variant extras keep a reserve so retail CREATEs never starve.
    int free_procs(int cap = 64) {
        int n = 0;
        for (u32 p = l(kFree); p && n < cap && proc_slot(p) >= 0; p = l(p)) ++n;
        return n;
    }
    static constexpr int kReserve = 24;
    int live_children(VariantChild kind, int owner) {
        int n = 0;
        each_active([&](u32, int k) { if (s.proc_kind[k] == u8(kind) && s.proc_owner[k] == owner + 1) ++n; });
        return n;
    }
    // Enemy freeze (soak 2026-12-01): a hit never extends a running freeze, and after a
    // freeze starts the same player's hits cannot start another for max(frames, 90) more
    // frames, so a freeze is at most frames / (frames + max(frames, 90)) of play (<= 50%).
    // The old max() refresh kept the room frozen for as long as the player kept firing
    // (Quake Shell measured 57% duty with a 1160-frame unbroken freeze).
    void stun(int p, u16 frames) {
        if (!frames || s.stun_timer) return;
        if (p >= 0 && p < 2) {
            auto& pl = s.player[p];
            if (pl.stun_cool) return;
            pl.stun_cool = u16(frames + std::max<u16>(frames, 90));
        }
        s.stun_timer = frames;
    }
    // Screen shake: one SHAKER per player at most every 2 * ticks + 30 frames, so
    // per-hit and per-shell shakes stop shaking the screen half of the time (soak:
    // up to 54% of frames for lobber/pod variants).
    void shake(Variant v, int p, u16 ticks) {
        if (p >= 0 && p < 2) {
            auto& pl = s.player[p];
            if (pl.shake_cool) return;
            pl.shake_cool = u16(ticks * 2 + 30);
        }
        queue(VariantSpawnKind::Shake, v, p, 0, 0, ticks);
    }
    // Live fire patches per player (was 5: a fast patch emitter showed almost nothing).
    static constexpr int kPatchCap = 12;
    // Variant children (blasts, patches, trails, fragments, pod shots) stop at this many
    // free processes. Retail explosions spawned by those children still draw from the
    // pool, and the 24-process reserve alone let heavy pod/rocket variants push the
    // free list down to 10 (soak 2026-12-01).
    static constexpr int kChildReserve = 48;
    void clear_proc(int k) {
        s.proc_var[k] = s.proc_kind[k] = s.proc_owner[k] = s.proc_flags[k] = 0;
        s.proc_aux[k] = s.proc_last[k] = s.proc_step[k] = 0;
        s.proc_count[k] = s.proc_bounce[k] = s.proc_pad[k] = 0;
        s.proc_x[k] = s.proc_y[k] = s.proc_vx[k] = s.proc_vy[k] = 0;
    }
    // A variant pickup names the variant; a retail pickup names its retail item.
    void notify(int p, Variant v, BasePickup base, int slot) {
        if (!m.on_variant_pickup) return;
        m.pickup_icon_for_slot(slot);   // the exact icon that was on the floor (frame, emblem, pens)
        m.on_variant_pickup(p, v != V::None ? vid(v) : u16(kBasePickupToast + u8(base)));
    }
};
} // namespace

bool Machine::variant_state_empty() const {
    static const VariantState empty{};
    return std::memcmp(&variants, &empty, sizeof empty) == 0;
}

// 16:9: the floor's side edges in page x for Machine::dma_draw's enemy clip. A whole sprite gives the
// world -> page offset; the floor is a player's own LFTBND..RGTBND reach (torso PDATA+640/672) as torso
// centres, or the room's fixed floor when nobody is on it. A door's depth of margin either side.
void Machine::enemy_floor_dma(u32 node, u16 command, int xpos, int width, int height) {
    if (!enhanced_combat(*this) || obj_slot(node) < 0 || width <= 0 || height <= 0) return;
    if (width != int(rw(node + OSIZEX)) || height != int(rw(node + OSIZEY))) return;
    const int cal = ((command & 0x10) ? xpos - (width - 1) : xpos) - s16(rw(node + OXPOS));
    Ctx x{*this, c, variants};
    const u32 tl = rlong(*this, kWorldTL);
    s32 x0 = s16(tl) + 0x40, x1 = s16(tl) + (enhanced_scene(*this) ? 0x1f0 : 0x160);
    for (int p = 0; p < 2; ++p) {
        const u32 tp = x.torso_proc(p), o = x.torso_obj(p);
        if (proc_slot(tp) < 0 || !o) continue;
        const s32 hx = s32(rw(o + OSIZEX)) / 2;
        const s32 l0 = s16(rlong(*this, tp + 0x280) >> 16) + hx, l1 = s16(rlong(*this, tp + 0x2a0) >> 16) + hx;
        if (l1 - l0 >= 96 && l1 - l0 < 1024) { x0 = l0; x1 = l1; break; }
    }
    enemy_floor_x0 = x0 + cal - 14; enemy_floor_x1 = x1 + cal + 14;
    // Rear gate leaves (OFLAGS 0x0800 images 20-30 lines tall at WAVEYX+8..22, 40 wide shut, 4 retracted),
    // as the effects scene reads them. Another flagged image at a jamb reads wider, so keep the narrowest.
    const s32 oy = s16(rlong(*this, 0x010ee080u) >> 16);
    struct Leaf { int x, w; };
    Leaf leaf[8]; int leaves = 0, top = 1 << 30;
    for (u32 a = rlong(*this, 0x01000040u), n = 0; a && n < 420 && leaves < 8; a = rlong(*this, a), ++n) {
        if (obj_slot(a) < 0) break;
        if (!(rw(a + OFLAGS) & 0x0800)) continue;
        const int w = rw(a + OSIZEX), h = rw(a + OSIZEY), lyy = s16(rw(a + OYPOS));
        if (h < 20 || h > 30 || w < 1 || w > 40 || lyy < oy + 8 || lyy > oy + 22) continue;
        leaf[leaves++] = {s16(rw(a + OXPOS)), w}; top = std::min(top, lyy);
    }
    int lx = 1 << 30, rx = -(1 << 30), lw = 0, rw_ = 0;
    for (int i = 0; i < leaves; ++i) { lx = std::min(lx, leaf[i].x); rx = std::max(rx, leaf[i].x + leaf[i].w); }
    for (int i = 0; i < leaves; ++i) {
        if (leaf[i].x <= lx + 4) lw = lw ? std::min(lw, leaf[i].w) : leaf[i].w;
        if (leaf[i].x + leaf[i].w >= rx - 4) rw_ = rw_ ? std::min(rw_, leaf[i].w) : leaf[i].w;
    }
    enemy_gate = lw > 0 && rw_ > 0 && rx - lx >= 40 && rx - lx <= 200;
    enemy_gate_x0 = lx + lw; enemy_gate_x1 = rx - rw_; enemy_gate_top = top;
    enemy_floor_top = oy + 46; enemy_cal = cal;
    // Side gate leaves: one tall narrow image per side (12 wide shut, 8 open), pinned at the doorway's
    // outer jamb. Only a leaf next to its floor edge counts, so a room without a side door keeps the cut.
    for (int side = 0; side < 2; ++side) {
        const u32 g = rlong(*this, side ? 0x010dd830u : 0x010dd810u);
        enemy_side[side] = false;
        if (obj_slot(g) < 0) continue;
        const int gx = s16(rw(g + OXPOS)), gw = rw(g + OSIZEX), gy = s16(rw(g + OYPOS)), gh = rw(g + OSIZEY);
        if (gw < 1 || gw > 16 || gh < 40 || gh > 100) continue;
        const int edge = side ? gx - 1 : gx + gw, floor_edge = side ? x1 + 14 : x0 - 14;
        if (std::abs(edge - floor_edge) > 24) continue;
        enemy_side[side] = true;
        enemy_side_x[side] = edge + cal; enemy_side_y0[side] = gy; enemy_side_y1[side] = gy + gh;
        // Open (leaf retracted to 8 wide): retail draws enemies above the gate art (Z 159 > 132) from
        // the screen edge in, so they walk in from outside through the doorway, over the leaf. Shut
        // (12 wide): keep the inner-face cut so a queue never shows over the closed door.
        enemy_side_open[side] = gw <= 8;
        enemy_side_out[side] = (side ? gx + gw + 48 : gx - 48) + cal;
    }
    enemy_floor_frame = frame_number;
}

void Machine::variant_object_inserted(u32 node) {
    const int k = obj_slot(node);
    if (k >= 0) variants.icon[std::size_t(k)] = 0;
    if (k >= 0 && std::size_t(k) < icon_capture_ok.size()) icon_capture_ok[std::size_t(k)] = 0;
}

u32 Machine::variant_spawn(u32 prev, u16 pid, u32 wake, u32 a8, u32 a9, u32 a10, u32 a11) {
    // MPROC GETPRC/XFERPRC0, natively: unlink FREE, link after prev, stuff wake/regs/stack.
    const u32 p = rlong(*this, kFree);
    const int k = proc_slot(p);
    if (k < 0 || (prev != kActive && proc_slot(prev) < 0)) return 0;
    if (Ctx{*this, c, variants}.free_procs(Ctx::kReserve) < Ctx::kReserve) return 0;
    wlong(*this, kFree, rlong(*this, p));
    wlong(*this, p, rlong(*this, prev));
    wlong(*this, prev, p);
    wlong(*this, p + PWAKE, wake); wlong(*this, p + PA8, a8); wlong(*this, p + PA9, a9);
    wlong(*this, p + PA10, a10); wlong(*this, p + PA11, a11); wlong(*this, p + PSPTR, p + kProcStride);
    ww(p + PTIME, 1); ww(p + PROCID, pid);
    shot_aim[std::size_t(k)] = 0;
    shot_muzzles[std::size_t(k)] = 1;   // independent emitter: no muzzle snap, no analog re-aim
    Ctx{*this, c, variants}.clear_proc(k);
    return p;
}

u32 Machine::variant_draw_tint(u32 node) const {
    const int k = obj_slot(node);
    if (k < 0) return 0;
    auto& self = const_cast<Machine&>(*this);
    const u16 id = self.rw(node + OID);
    if ((id & 0x1f00) == 0x0c00) {
        const u16 v = variants.icon[std::size_t(k)];
        if (!v) return 0;
        return variant_info(Variant(v)).tint;   // steady: the emblem draw decides any animation
    }
    // MINE.ASM AMINE dies right after BEGINOBJ2, so a mine's OPLINK names a freed process;
    // once a tagged weapon process reuses that slot the mine took the weapon's recolour.
    if ((id & 0x1f00) == 0x1700) return 0;   // TYPMINE
    const int pk = proc_slot(rlong(self, node + OPLINK));
    if (pk < 0 || !variants.proc_var[std::size_t(pk)]) return 0;
    const u16 pv = variants.proc_var[std::size_t(pk)];
    if (const auto* cw = companion_spec_of(pv)) return cw->tint;
    return variant_info(Variant(pv)).tint;
}

int Machine::variant_icon_slot(u32 node) {
    const int k = obj_slot(node);
    if (k < 0 || (rw(node + OID) & 0x1f00) != 0x0c00) return -1;
    if (icon_capture.empty()) {
        icon_capture.assign(variants.icon.size() * kEmblemIcon * kEmblemIcon, 0);
        icon_capture_ok.assign(variants.icon.size(), 0);
        icon_page_x.assign(variants.icon.size(), 0);
        icon_page_y.assign(variants.icon.size(), 0);
    }
    icon_capture_ok[std::size_t(k)] = 0;   // set again once the whole icon has been drawn
    return k;
}

bool Machine::pickup_icon_for_slot(int k) {
    pickup_icon_valid = false;
    if (k < 0 || std::size_t(k) >= icon_capture_ok.size() || !icon_capture_ok[std::size_t(k)]) return false;
    const u16* w = &icon_capture[std::size_t(k) * kEmblemIcon * kEmblemIcon];
    for (std::size_t i = 0; i < pickup_icon.size(); ++i)
        pickup_icon[i] = w[i] ? 0xff000000u | (pens[(((w[i] & 0xc000) >> 8) | (w[i] & 0x0f3f)) & 0x0fff] & 0xffffff) : 0;
    pickup_icon_valid = true;
    return true;
}

void Machine::variant_icon_vanished(u32 node) {
    const int k = obj_slot(node);
    if (k < 0 || std::size_t(k) >= icon_capture_ok.size() || !icon_capture_ok[std::size_t(k)]) return;
    icon_capture_ok[std::size_t(k)] = 0;
    VanishFx fx;
    fx.page_x = icon_page_x[std::size_t(k)];
    fx.page_y = icon_page_y[std::size_t(k)];
    fx.start = frame_number;
    fx.grade = u8(variant_grade(Variant(variants.icon[std::size_t(k)])));
    const u16* w = &icon_capture[std::size_t(k) * kEmblemIcon * kEmblemIcon];
    for (std::size_t i = 0; i < fx.pen.size(); ++i)
        fx.pen[i] = w[i] ? u16(0x8000 | (((w[i] & 0xc000) >> 8) | (w[i] & 0x0f3f))) : 0;
    const auto nearest = [&](u32 t) {   // any displayed pen: the retail palette is fixed during play
        u16 best = 1;
        long best_d = 0x7fffffff;
        for (u16 q = 1; q < 4096; ++q) {
            const u32 c2 = pens[q];
            const long dr = long((c2 >> 16) & 255) - long((t >> 16) & 255), dg = long((c2 >> 8) & 255) - long((t >> 8) & 255),
                       db = long(c2 & 255) - long(t & 255);
            const long d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
            if (d < best_d) { best_d = d; best = q; }
        }
        return best;
    };
    fx.white = nearest(0xffffff); fx.gold = nearest(0xffd040); fx.hot = nearest(0xff6a00); fx.red = nearest(0xc01818);
    if (vanish_fx.size() >= 8) vanish_fx.erase(vanish_fx.begin());
    vanish_fx.push_back(fx);
}

int Machine::variant_emblem_begin(u32 node, u16 command, int width, int height, int dx, u32 off, s32 rowbytes,
                                  u16 pal) {
    dma_emblem = nullptr;
    dma_emblem_grade = 0;
    const int k = obj_slot(node);
    if (k < 0 || (rw(node + OID) & 0x1f00) != 0x0c00 || !variants.icon[std::size_t(k)]) return 0;
    const Variant v = Variant(variants.icon[std::size_t(k)]);
    const EmblemRow* e = variant_emblem(v);
    (void)dx;   // flipped icons mirror the emblem in dma_draw
    if (!e || (command & 0x0f) != 0x02 || !emblem_icon_box(width, height) || (pal & 0x3f)) return 1;
    const s64 back = s64(off) + s64(kEmblemBackY) * s64(rowbytes) + s64(kEmblemBackX);
    const u8 bp = back >= 0 && std::size_t(back) < gfx.size() ? gfx[std::size_t(back)] : 0;
    if (!bp) return 1;   // not a framed icon image
    const auto rgb = [&](u16 p) { const u16 w = u16(pal | p); return pens[(((w & 0xc000) >> 8) | (w & 0x0f3f)) & 0x0fff]; };
    const auto nearest = [&](u32 t, u16 skip) {
        u16 best = bp;
        long best_d = 0x7fffffff;
        for (u16 p = 1; p < 64; ++p) {   // the record's own palette bank (icon pens are 6-bit)
            if (p == skip) continue;
            const u32 c2 = rgb(p);
            const long dr = long((c2 >> 16) & 255) - long((t >> 16) & 255), dg = long((c2 >> 8) & 255) - long((t >> 8) & 255),
                       db = long(c2 & 255) - long(t & 255);
            const long d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
            if (d < best_d) { best_d = d; best = p; }
        }
        return u16(pal | best);
    };
    const bool same_bank = emblem_cache_epoch == palette_epoch && emblem_cache_pal == pal;
    if (!same_bank) {
        for (std::size_t i = 0; i < kEmblemKeyCount; ++i) dma_emblem_pen[i] = nearest(kEmblemRgb[i], 0);
        emblem_cache_epoch = palette_epoch;
        emblem_cache_pal = pal;
        emblem_cache_glow = false;
        emblem_cache_tint = ~0u;
    }
    dma_emblem_back = u16(pal | bp);
    dma_emblem = e->rows;
    dma_emblem_grade = variant_grade(v);
    if (dma_emblem_grade > 0) {
        if (!emblem_cache_glow) {
            for (u16 p = 1; p < 64; ++p) {
                const u32 c = rgb(p);
                const u32 lift = (((c >> 16) & 255) + 2 * 255) / 3 << 16 | (((c >> 8) & 255) + 2 * 230) / 3 << 8 | ((c & 255) + 2 * 150) / 3;
                dma_glow_bright[p] = nearest(lift, p);
                dma_glow_red[p] = ((c >> 16) & 255) > 200 && ((c >> 8) & 255) < 60 && (c & 255) < 60;
            }
            dma_glow_hot = nearest(0xff4a00, 0);
            dma_glow_gold = nearest(0xe7ad31, 0); dma_glow_peach = nearest(0xefad7b, 0);
            dma_glow_white = nearest(0xffffff, 0);
            emblem_cache_glow = true;
        }
        const u32 vtint = variant_info(v).tint;
        if (emblem_cache_tint != vtint) {
            dma_glow_tint = nearest(vtint, 0);
            emblem_cache_tint = vtint;
        }
    }
    return 2;
}

u16 Machine::variant_pen(u16 word, u32 tint) {
    if (variant_pen_cache.size() != 4096) variant_pen_cache.assign(4096, {});
    const u32 h = (u32(word) * 0x9e3779b1u) ^ (tint * 0x85ebca6bu);
    const u32 key = u32(word) | (tint & 0x1000000u);
    const u32 rgb_tint = tint & 0xffffffu;
    u32 store_slot = h & 4095;
    bool found_free = false;
    for (u32 probe = 0; probe < 4; ++probe) {
        const u32 idx = (h + probe) & 4095;
        const auto& e = variant_pen_cache[idx];
        if (e.epoch == palette_epoch) {
            if (e.key == key && e.tint == rgb_tint) return e.value;
        } else if (!found_free) {
            store_slot = idx;
            found_free = true;
        }
    }
    const u16 pen = u16(((word & 0xc000) >> 8) | (word & 0x0f3f));
    const u32 rgb = pens[pen & 0x0fff];
    const int r = (rgb >> 16) & 255, g = (rgb >> 8) & 255, b = rgb & 255;
    const int lum = (r * 77 + g * 150 + b * 29) >> 8;
    int t[3] = {int((tint >> 16) & 255), int((tint >> 8) & 255), int(tint & 255)};
    for (int& v : t) {
        v = std::min(255, v * (64 + lum * 3 / 2) / 256);
        if (tint & 0x1000000u) v = (v + 255 + lum) / 3;   // flash: toward white
    }
    u16 best = pen;
    long best_d = 0x7fffffff;
    for (u16 q = 1; q < 4096; ++q) {
        const u32 c2 = pens[q];
        const long dr = long((c2 >> 16) & 255) - t[0], dg = long((c2 >> 8) & 255) - t[1], db = long(c2 & 255) - t[2];
        const long d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
        if (d < best_d) { best_d = d; best = q; }
    }
    const u16 out = u16((best & 0x0f3f) | ((best & 0xc0) << 8));
    variant_pen_cache[store_slot] = {palette_epoch, key, rgb_tint, out};
    return out;
}

// A blast, patch or fragment keeps the kill with players 3/4 (body slots 4/5) who fired it. AI
// companions' children carry no slot, as before, so games without players 3/4 keep their state.
static u8 extra_shot_pad(u8 pad) { return (pad & 7u) >= unsigned(kMaxCompanions) ? u8(pad & 7u) : u8(0); }

u32 Machine::variant_hook(u32 pc) {
    Ctx x{*this, c, variants};
    auto& s = variants;
    switch (pc) {
    // ------------------------------------------------------------ per dispatch pass
    case H_TICK: {
        if (x.w(kGameState) == 0x30) {   // attract mode after a game: nothing carries into the next credit
            s.player = {};
            s.spawn_count = 0;
            s.stun_timer = 0;
            s.stun_key = {}; s.stun_vx = {}; s.stun_vy = {};
            return 0;
        }
        extra_players_collect(*this);
        for (int p = 0; p < 2; ++p) {
            auto& pl = s.player[p];
            if (pl.gun_timer && !--pl.gun_timer) pl.gun = 0;
            if (pl.throw_cooldown) --pl.throw_cooldown;
            if (pl.pump) --pl.pump;
            if (pl.grace) --pl.grace;
            if (pl.stun_cool) --pl.stun_cool;
            if (pl.shake_cool) --pl.shake_cool;
            if (pl.gold_timer) --pl.gold_timer;
            if (pl.double_tap_timer && !--pl.double_tap_timer) {
                const u32 obj = pl.double_tap_obj;
                if (obj_slot(obj) >= 0 && (x.w(obj + OID) == 0x4101 + p)) x.queue(VariantSpawnKind::SmartBomb, V::DoubleTap, p, 0, 0);
            }
            if (pl.bomb_left && pl.bomb_timer && !--pl.bomb_timer) {   // recipe smart bomb repeats
                if (x.torso_obj(p)) x.queue(VariantSpawnKind::SmartBomb, Variant(pl.bomb_var), p, 0, 0);
                if (--pl.bomb_left) if (const VariantRecipe* r = recipe_of(pl.bomb_var)) pl.bomb_timer = std::max<u16>(1, r->gap);
            }
            if (pl.ring_timer == 1) if (const VariantRecipe* r = recipe_of(pl.ring)) {   // recipe shield ends
                if (const u32 o = x.torso_obj(p); o && !burst_empty(r->impact)) {
                    s32 ax, ay; x.aim(ax, ay);
                    x.burst(r->impact, pl.ring, p, x.cx(o), x.cy(o), ax, ay, 0);
                }
                pl.ring = 0; pl.ring_timer = 0;
            }
            // Recipe emitters (companions, traps, shield pulses, saw sprays, perks, map events).
            for (std::size_t slot = 0; slot < pl.aura.size(); ++slot) {
                auto& a = pl.aura[slot];
                if (!a.var) continue;
                const VariantRecipe* r = recipe_of(a.var);
                bool alive = r != nullptr;
                switch (AuraSlot(slot)) {
                // Saws/Shield/Boots live while their retail item does. The retail
                // DOSAWS/RINGS processes created by the pickup first run on a later
                // dispatch pass, so `timer` is a start-up grace (kItemGrace passes)
                // that keeps the emitter armed until the item reports in.
                case AuraSlot::Saws: alive = alive && pl.blade == a.var && (x.saws_alive(p, a.var) || (a.timer && --a.timer)); break;
                case AuraSlot::Shield: alive = alive && pl.ring == a.var && (pl.ring_timer || (a.timer && --a.timer)); break;
                case AuraSlot::Boots: {
                    const u32 tp = x.torso_proc(p);
                    const u32 legs = proc_slot(tp) >= 0 ? x.l(tp + LEG_PRC) : 0;
                    alive = alive && pl.shoe == a.var && ((proc_slot(legs) >= 0 && x.w(legs + SHOECNT)) || (a.timer && --a.timer));
                    break;
                }
                default: alive = alive && a.timer && --a.timer; break;
                }
                if (!alive) { a = {}; continue; }
                if (++a.tick >= r->every) { a.tick = 0; x.emit(*r, a.var, p, a); }
            }
            if (pl.shoe > kLegacyVariants) {   // recipe shoes end with the retail SHOECNT
                const u32 tp = x.torso_proc(p);
                const u32 legs = proc_slot(tp) >= 0 ? x.l(tp + LEG_PRC) : 0;
                if (proc_slot(legs) < 0 || !x.w(legs + SHOECNT)) pl.shoe = 0;
            }
            if (pl.ring_timer && !--pl.ring_timer && pl.ring == vid(V::ShockwaveShield)) {
                // Shockwave: a blast ring around the player plus one on each enemy within ~1/4 screen.
                if (const u32 o = x.torso_obj(p)) {
                    const s32 px = x.cx(o), py = x.cy(o);
                    for (int d = 0; d < 8; ++d) x.queue(VariantSpawnKind::Blast, V::ShockwaveShield, p, px + kDirX[d] * 44 / 100, py + kDirY[d] * 44 / 100);
                    for (u32 e = x.l(kObjLst), guard = 0; e && guard < object_slots; e = x.l(e), ++guard) {
                        if (obj_slot(e) < 0) break;
                        const u16 fl = x.w(e + OFLAGS);
                        if (!(fl & 0x8000) || (fl & 0x0900)) continue;
                        const u16 id = x.w(e + OID);
                        const bool hit_ok = (id & 0xe000) == 0x8000 ? (((id >> 8) & 0x1f) != 0x15) : (enhanced && id == 0x0b00);
                        if (!hit_ok) continue;
                        const s32 dx = x.cx(e) - px, dy = x.cy(e) - py;
                        if (dx * dx + dy * dy <= 80 * 80) x.queue(VariantSpawnKind::Blast, V::ShockwaveShield, p, x.cx(e), x.cy(e));
                    }
                }
                pl.ring = 0;
            }
            if (pl.clone_timer && !--pl.clone_timer) {
                // Clone time is up: the helper leaves as after a hit (POW2 LSHIT).
                x.each_active([&](u32 proc, int k) {
                    if (!is_clone(s.proc_var[k]) || s.proc_owner[k] != p + 1 || x.w(proc + PROCID) != LSRPID) return;
                    const u32 tp = x.torso_proc(p);
                    if (proc_slot(tp) >= 0) { const u32 hob = x.l(tp + LSRPTR); if (obj_slot(hob) >= 0) x.ww(hob + OID, 0); x.wl(tp + LSRPTR, 0); }
                    x.wl(proc + PWAKE, LASERDIE);
                    s.proc_var[k] = 0;
                });
                pl.clone = 0;
            }
            // Afterburner: a short flame trail while the shoes run.
            if (pl.shoe == vid(V::Afterburner)) {
                const u32 tp = x.torso_proc(p);
                const u32 legs = proc_slot(tp) >= 0 ? x.l(tp + LEG_PRC) : 0;
                if (proc_slot(legs) >= 0 && x.w(legs + SHOECNT)) {
                    if (++pl.trail_timer >= 8) {
                        pl.trail_timer = 0;
                        const u32 o = x.torso_obj(p);
                        if (o && x.live_children(VariantChild::Trail, p) < 4)
                            x.queue(VariantSpawnKind::Trail, V::Afterburner, p, x.cx(o) - 4, x.cy(o) + 18, 14);
                    }
                } else pl.shoe = 0;
            } else if (pl.shoe == vid(V::BulldozerBoots)) {
                const u32 tp = x.torso_proc(p);
                const u32 legs = proc_slot(tp) >= 0 ? x.l(tp + LEG_PRC) : 0;
                if (proc_slot(legs) < 0 || !x.w(legs + SHOECNT)) pl.shoe = 0;
            }
        }
        if (s.stun_timer) {
            // Hold every enemy still, remembering its own velocity. ROBOTS/HULKS gang
            // members still outside the player bounds only "continue current direction"
            // (NOSPN -> BAD), so a zero they never replace would strand them behind the
            // door, keep RBTA_CNT/HULK_CNT at MAXRBTA and stop the wave's spawns.
            const bool release = --s.stun_timer == 0;
            bool on_objlst[object_slots]{};
            for (u32 e = x.l(kObjLst), guard = 0; e && guard < object_slots; e = x.l(e), ++guard) {
                const int k = obj_slot(e);
                if (k < 0) break;
                on_objlst[k] = true;
            }
            for (int k = 0; k < int(object_slots); ++k) {
                const u32 e = object_pool_base + u32(k) * object_stride;
                const u16 id = x.w(e + OID);
                const u32 key = ((u32(id) << 16) ^ x.l(e + OPLINK)) | 1u;
                const bool is_arena_razor = enhanced && id == 0x0b00 && proc_slot(x.l(e + OPLINK)) >= 0 &&
                                            (rb(*this, x.l(e + OPLINK) + 0x150u) & 0x08u) != 0u;
                const bool held = on_objlst[k] && (x.w(e + OFLAGS) & 0x8000) && !(x.w(e + OFLAGS) & 0x0100) &&
                                  (is_arena_razor ||
                                   ((id & 0xe000) == 0x8000 &&
                                    ((id >> 8) & 0x1f) != 0x15 && ((id >> 8) & 0x1f) != 0x16 &&   // shots keep flying
                                    !boss_type((id >> 8) & 0x1f)));   // bosses are never frozen (their movement scripts own velocity)
                if (!held || (s.stun_key[k] && s.stun_key[k] != key)) s.stun_key[k] = 0;   // gone or slot reused
                if (!held) continue;
                if (!s.stun_key[k]) { s.stun_key[k] = key; s.stun_vx[k] = s32(x.l(e + OXVEL)); s.stun_vy[k] = s32(x.l(e + OYVEL)); }
                if (!release) { x.wl(e + OXVEL, 0); x.wl(e + OYVEL, 0); continue; }
                // Restore only where the enemy's own logic has not chosen a new velocity.
                if (!x.l(e + OXVEL) && !x.l(e + OYVEL)) { x.wl(e + OXVEL, u32(s.stun_vx[k])); x.wl(e + OYVEL, u32(s.stun_vy[k])); }
            }
            if (release) { s.stun_key = {}; s.stun_vx = {}; s.stun_vy = {}; }
        }
        // Create queued children (linked at the head of the active list).
        const u16 n = s.spawn_count;
        int child_free = x.free_procs(240);   // full count: decremented per child created below
        s.spawn_count = 0;
        // SHAKER sets SHK_ON only when it runs, so two shakes queued in one pass would
        // both start; their SHAKELPs share XSET/YSET and permanently drift WORLDTLX/Y.
        bool shaking = rb(*this, kShkOn) != 0;
        for (u16 i = 0; i < n; ++i) {
            const VariantSpawn q = s.spawn[i];
            const auto qk = VariantSpawnKind(q.kind);
            if (qk == VariantSpawnKind::Blast || qk == VariantSpawnKind::Patch || qk == VariantSpawnKind::Trail ||
                qk == VariantSpawnKind::Fragment || qk == VariantSpawnKind::PodShot ||
                qk == VariantSpawnKind::CompanionRifle || qk == VariantSpawnKind::CompanionRocket) {
                // A human trigger must still work once the AI stops firing.
                // Keep the larger reserve for splash, fragments and other fan-out.
                const bool companion = (q.flags & kVarCompanionFlag) != 0;
                const bool human_shot = companion && (q.flags & kVarShot) && extra_player_slot_human(*this, q.pad & 7);
                const int reserve = human_shot ? 32 : companion ? 64 : Ctx::kChildReserve;
                if (child_free < reserve) continue;   // dropped: keep the retail pool healthy
                --child_free;
            }
            const int owner = q.owner - 1;
            const u32 torso = owner >= 0 && owner < 2 ? x.torso_obj(owner) : 0;
            const u32 a8 = torso ? torso : object_pool_base;
            if ((q.flags & kVarCompanionFlag) && (x.w(kBDir) == 0 || x.w(kBDir) > 9))
                x.ww(kBDir, 1);   // ensure L_ffe35e90 has a valid compass index before human fires
            u32 proc = 0;
            VariantChild kind = VariantChild::None;
            switch (VariantSpawnKind(q.kind)) {
            case VariantSpawnKind::Blast: kind = VariantChild::Blast; proc = variant_spawn(kActive, BULPID, WPN3, a8, 0, 0, u32(q.owner)); break;
            case VariantSpawnKind::Patch: kind = VariantChild::Patch; proc = variant_spawn(kActive, BULPID, WPN3, a8, 0, 0, u32(q.owner)); break;
            case VariantSpawnKind::Trail: kind = VariantChild::Trail; proc = variant_spawn(kActive, BULPID, WPN3, a8, 0, 0, u32(q.owner)); break;
            case VariantSpawnKind::Fragment: kind = VariantChild::Fragment; proc = variant_spawn(kActive, BULPID, WPN2, a8, 0, 0, u32(q.owner)); break;
            case VariantSpawnKind::PodShot: kind = VariantChild::PodShot; proc = variant_spawn(kActive, BULPID, WPN3, a8, 0, 0, u32(q.owner)); break;
            case VariantSpawnKind::CompanionRifle: kind = VariantChild::CompanionRifle; proc = variant_spawn(kActive, BULPID, WPN1, a8, 0, 0, u32(q.owner)); break;
            case VariantSpawnKind::CompanionRocket: kind = VariantChild::CompanionRocket; proc = variant_spawn(kActive, BULPID, WPN5, a8, 0, 0, u32(q.owner)); break;
            case VariantSpawnKind::Shake:
                if (!shaking) shaking = variant_spawn(kActive, 0, SHAKE_CALL, 0, 0, u32(q.age), 0) != 0;
                break;
            case VariantSpawnKind::SmartBomb:
                if (torso) { variant_spawn(kActive, 0, SBSND, 0, 0, 0, 0); variant_spawn(kActive, 0, SBOMB, 0, torso, 0, 0); }
                break;
            case VariantSpawnKind::Cash: {
                const u32 tl = rlong(*this, kWorldTL);
                const s32 sx = q.x - s16(tl), sy = q.y - s16(tl >> 16);
                variant_spawn(kActive, 0, CASH_LPQ, 0, 1, u32(std::clamp(sx - 37, 40, 300)), u32(std::clamp(sy - 25, 50, 190)));
                break;
            }
            case VariantSpawnKind::CloneHelper:
                if (torso && !rlong(*this, kLasrX)) {
                    proc = variant_spawn(kActive, LSRPID, LASER, 0, torso, 0, 0);
                    if (const int k = proc_slot(proc); k >= 0) shot_muzzles[std::size_t(k)] = 0;
                }
                break;
            case VariantSpawnKind::OpenGate: {
                // Guest-safe retail Williams steel gate open/hold (ROBODOOR.ASM: 0=Left, 1=Right, 2=Top).
                // Never open while HALT is active (prevents INIT_RAM clearing KP_* while OPEN*SIDE sleeps
                // in SL2, which would underflow KP_* from 0 -> 0xFF permanently), only operates when the
                // live KEEP_*_GATE object belongs to the requested doorway, never overwrites an exit door
                // held open indefinitely (KP_* & 0x80), and never interrupts a closing gate (KP_* == 1).
                if (rw(0x010eb7f0u) != 0u) break;
                const unsigned door = q.pad;
                if (door < 3u) {
                    static constexpr u32 kGateAddr[3]   = {0x010ee9b8u, 0x010ee9c0u, 0x010ee9c8u}; // KP_LS/RS/TS
                    static constexpr u32 kGateKeep[3]   = {0x010dd810u, 0x010dd830u, 0x010dd850u}; // KEEP_LFT/RGT/TOPL_GATE
                    static constexpr u16 kGatePid[3]    = {225u, 226u, 227u};                      // DRLPID/DRRPID/DRTOPID
                    static constexpr u32 kGateOpenPc[3] = {0xffed0720u, 0xffed0d90u, 0xffed1dd0u}; // OPENLSIDE/OPENRSIDE/OPENTOP
                    const u32 keep = rlong(*this, kGateKeep[door]);
                    const bool top_ok = (door != 2u) || (obj_slot(rlong(*this, 0x010dd870u)) >= 0 &&
                                                         (x.w(rlong(*this, 0x010dd870u) + OFLAGS) & 0x8000u) != 0u);
                    if (obj_slot(keep) >= 0 && (x.w(keep + OFLAGS) & 0x8000u) && top_ok) {
                        const s32 gx = s16(x.w(keep + OXPOS)) + s32(x.w(keep + OSIZEX)) / 2;
                        const s32 gy = s16(x.w(keep + OYPOS)) + s32(x.w(keep + OSIZEY)) / 2;
                        if (std::abs(gx - q.x) <= 140 && std::abs(gy - q.y) <= 140) {
                            const u8 hold = u8(std::clamp<u16>(q.age, 4u, 40u));
                            const u8 kp = rb(*this, kGateAddr[door]);
                            if (kp & 0x80u) {
                                // Exit gate held open indefinitely by ENDWAVE: leave untouched.
                            } else if (kp > 1u) {
                                if (kp < hold) wb(*this, kGateAddr[door], hold);
                            } else if (kp == 0u && child_free >= 28) {
                                bool exists = false;
                                x.each_active([&](u32 p, int) {
                                    if (x.w(p + PROCID) == kGatePid[door]) exists = true;
                                });
                                if (!exists && variant_spawn(kActive, kGatePid[door], kGateOpenPc[door], 0, 0, hold, 0))
                                    --child_free;
                            }
                        }
                    }
                }
                break;
            }
            default: break;
            }
            if (const int k = proc_slot(proc); k >= 0) {
                s.proc_var[k] = q.variant; s.proc_kind[k] = u8(kind); s.proc_owner[k] = q.owner;
                s.proc_flags[k] = q.flags; s.proc_pad[k] = q.pad;
                s.proc_aux[k] = q.age; s.proc_x[k] = q.x; s.proc_y[k] = q.y; s.proc_vx[k] = q.vx; s.proc_vy[k] = q.vy;
            }
        }
        return 0;
    }
    // ------------------------------------------------------------ process creation (GETPRC)
    case H_GETPRC: {
        const int k = proc_slot(c.a[0]);
        if (k < 0) return 0;
        x.clear_proc(k);
        const u32 wake = c.a[7];
        const int owner = int(c.a[11] & 0xff) - 1;
        auto tag = [&](Variant v, int p) {
            if (v == V::None) return;
            s.proc_var[k] = vid(v); s.proc_owner[k] = u8(p + 1);
        };
        switch (wake) {
        case WPN1: case WPN1A:
            if (owner >= 0 && owner < 2 && s.player[owner].gun_timer) tag(Variant(s.player[owner].gun), owner);
            break;
        case WPN2: case WPN2A: {
            const Variant v = x.weapon(owner, 1);
            tag(v, owner);
            if (wake == WPN2 && v == V::WallOfLead && c.a[10] >= 3 && c.a[10] <= 8) { s.proc_aux[k] = u16(c.a[10]); c.a[10] = 0; }
            break;
        }
        case WPN3: case WPN3A: tag(x.weapon(owner, 2), owner); break;
        case WPN4: tag(x.weapon(owner, 3), owner); if (owner >= 0 && owner < 2) s.proc_aux[k] = s.player[owner].fire_loop; break;
        case WPN5: case WPN5A: tag(x.weapon(owner, 4), owner); if (owner >= 0 && owner < 2 && wake == WPN5) s.proc_aux[k] = s.player[owner].fire_loop; break;
        case CHAINSAW: {
            const int p = int(c.a[8] & 0xff) - 1;
            if (p >= 0 && p < 2 && s.player[p].blade) {
                tag(Variant(s.player[p].blade), p);
                if (is_thrown(s.player[p].blade)) s.proc_kind[k] = u8(VariantChild::Thrown);
            }
            break;
        }
        case RINGS: {
            const int p = int(c.a[9] & 0xff) - 1;
            if (p >= 0 && p < 2 && s.player[p].ring_pending) {
                s.player[p].ring_pending = 0;
                tag(Variant(s.player[p].ring), p);
            }
            break;
        }
        default: break;
        }
        return 0;
    }
    // ------------------------------------------------------------ icon spawn: roll
    case H_PICK: {   // A14 = type read from the room table; 0 never reaches here
        if (!variant_mode) return 0;   // P3/P4 hooks with the classic arsenal keep the retail drop
        const unsigned t = c.a[14];
        if (force_variant && t && t != 7 && t <= 11 && x.w(kGameState) != 0x30) {   // test hook: the forced variant's pickup
            const int sub = variant_subtype(Variant(force_variant));
            // ICINIT type of an icon subtype: RING/NSTP/KEY objects are subtypes 6/7/8 but types 8/9/7.
            constexpr u8 kSubType[11] = {1, 2, 3, 4, 5, 6, 8, 9, 7, 10, 11};
            if (sub >= 0 && sub < 11) { c.a[14] = kSubType[sub]; return 0; }
        }
        if (t == 0 || t == 7 || t > 11 || x.w(kGameState) == 0x30) return 0;   // keys and attract stay retail
        const u64 h = mix64(frame_number * 0x100000001b3ull ^ (u64(c.a[0]) << 8) ^ (u64(c.a[10] & 0xffff) << 40) ^
                            (u64(c.a[11] & 0xffff) << 52) ^ c.cyc);
        if (t == 5) {   // extra man: retail chance. HARD keeps 3 of 4 and INSANE 1 of 2; the rest roll a weapon pickup.
            const DifficultyTuning& tune = difficulty_tuning(difficulty);
            if (tune.extra_man_keep >= tune.extra_man_of ||
                uniform(mix64(h ^ 0x5851f42d4c957f2dull), tune.extra_man_of) < tune.extra_man_keep) return 0;
        }
        c.a[14] = pickup_type_roll(h);
        return 0;
    }
    case H_ICON: {
        const u32 node = c.a[0];
        const int k = obj_slot(node);
        if (k < 0) return 0;
        s.icon[k] = 0;
        const u16 id = x.w(node + OID);
        if (variant_mode && x.w(kGameState) == 0x30) s.run = {};   // attract demo: the next game starts a new drop memory
        if ((id & 0x1f00) != 0x0c00 || x.w(kGameState) == 0x30) return 0;   // no variants in the attract demo
        const u64 h = mix64(frame_number * 0x100000001b3ull ^ (u64(node) << 20) ^ (u64(x.w(node + OXPOS)) << 40) ^
                            (u64(x.w(node + OYPOS)) << 52) ^ c.cyc);
        // Drop memory: a new game when the attract demo rolls an icon (above) or the
        // season/circuit goes backwards; tier stage = circuit, +1 with a boss on, 3 in encores.
        const bool boss = rb(*this, kBossOn) != 0;
        const unsigned season = enhanced_season(*this), circuit = x.w(kCircuit);
        const u16 progress = variant_run_progress(season, circuit);
        if (variant_mode && s.run.progress && progress < s.run.progress) s.run = {};
        if (variant_mode) s.run.progress = progress;
        // INSANE rolls one tier stage richer (more Powerful and Ultra offers) from the first room.
        const unsigned stage = season ? 3u : std::min(3u, std::min(circuit, 2u) + (boss ? 1u : 0u) + difficulty_tuning(difficulty).tier_shift);
        s.icon[k] = vid(variant_roll(id & 0x3f, variant_mode, boss, h, variant_mode ? &s.run : nullptr, stage));
        if (force_variant && variant_subtype(Variant(force_variant)) == int(id & 0x3f)) s.icon[k] = force_variant;   // test hook
        return 0;
    }
    case H_VANISH1: case H_VANISH2:   // the icon timed out uncollected: presentation only
        variant_icon_vanished(c.a[8]);
        return 0;
    // ------------------------------------------------------------ pickups (COLL2 ICONTBL)
    case H_POW1ON: case H_POW2ON: case H_SPRAYON: case H_PODON: case H_EXTRA: case H_GRENON:
    case H_RINGON: case H_NSTPON: case H_SHOEON: case H_SMRTON: {
        const int k = obj_slot(c.a[8]);
        Variant v = V::None;
        if (k >= 0) { v = Variant(s.icon[k]); s.icon[k] = 0; }
        const int p = x.player_of_obj(c.a[0]);
        if (p < 0) return 0;
        auto& pl = s.player[p];
        auto weapon = [&](unsigned type) { pl.weapon = vid(v); pl.weapon_type = u8(type); pl.fire_loop = 0; pl.pump = 0; };
        const VariantRecipe* r = recipe_of(vid(v));
        switch (pc) {
        case H_POW1ON: pl.blade = vid(v); x.arm_aura(p, AuraSlot::Saws, vid(v), kItemGrace); break;
        case H_POW2ON:   // the helper pickup: rifle modifications, companions, or deployable turrets
            if (v == V::HotLead || v == V::RicochetRounds) { pl.gun = vid(v); pl.gun_timer = 600; }
            else if (fam(r, F::Rifle)) { pl.gun = vid(v); pl.gun_timer = r->time; }
            else if (fam(r, F::Helper)) x.arm_aura(p, AuraSlot::Helper, vid(v), r->time);
            else if (fam(r, F::Turret)) {
                const s32 tx = obj_slot(c.a[8]) >= 0 ? x.cx(c.a[8]) : x.cx(c.a[0]);
                const s32 ty = obj_slot(c.a[8]) >= 0 ? x.cy(c.a[8]) : x.cy(c.a[0]);
                turrets_deploy(*this, p, vid(v), tx, ty);
            }
            break;
        case H_SPRAYON: weapon(1); break;
        case H_PODON: weapon(2); break;
        case H_GRENON: weapon(3); break;
        case H_NSTPON: weapon(4); break;
        case H_RINGON: pl.ring = vid(v); pl.ring_pending = v != V::None; x.arm_aura(p, AuraSlot::Shield, vid(v), kItemGrace); break;
        case H_SHOEON: pl.shoe = vid(v); x.arm_aura(p, AuraSlot::Boots, vid(v), kItemGrace); break;
        case H_EXTRA: pl.extra_pending = vid(v); break;
        case H_SMRTON:
            pl.smart_var = vid(v);
            xplayers.bomb_by = 0;   // P1/P2's bomb: its victims are theirs
            if (v == V::DoubleTap && pl.double_tap_circuit != x.w(kCircuit) + 1) {
                pl.double_tap_timer = 120; pl.double_tap_obj = c.a[0]; pl.double_tap_circuit = u8(x.w(kCircuit) + 1);
            } else if (v == V::GoldRushBomb) { pl.gold_timer = 90; pl.gold_drops = 0; pl.gold_max = 4; }
            else if (r) {   // recipe map event: repeats, cash per victim, an opening burst and the event emitter
                if (r->bombs) { pl.bomb_var = vid(v); pl.bomb_left = r->bombs; pl.bomb_timer = std::max<u16>(1, r->gap); }
                if (r->gold) { pl.gold_timer = 90; pl.gold_drops = 0; pl.gold_max = r->gold; }
                if (const u32 o = x.torso_obj(p); o && !burst_empty(r->impact)) {
                    s32 ax, ay; x.aim(ax, ay);
                    x.burst(r->impact, vid(v), p, x.cx(o), x.cy(o), ax, ay, 0);
                }
                x.arm_aura(p, AuraSlot::Smart, vid(v), r->time);
            }
            break;
        default: break;
        }
        BasePickup base = BasePickup::Blades;
        switch (pc) {
        case H_POW2ON: base = BasePickup::OrbitingLaser; break;
        case H_SPRAYON: base = BasePickup::Spread; break;
        case H_PODON: base = BasePickup::Pods; break;
        case H_EXTRA: base = BasePickup::ExtraMan; break;
        case H_GRENON: base = BasePickup::Lobber; break;
        case H_RINGON: base = BasePickup::ForceField; break;
        case H_NSTPON: base = BasePickup::Rockets; break;
        case H_SHOEON: base = BasePickup::SpeedShoes; break;
        case H_SMRTON: base = BasePickup::SmartBomb; break;
        default: break;
        }
        x.notify(p, v, base, k);
        return 0;
    }
    case H_EXTRA_DO: {   // SCORE EXTRA: CALLR DO_EXTRA, A4 = PNUM
        const int p = int(c.a[4] & 0xff) - 1;
        if (p < 0 || p > 1 || !s.player[p].extra_pending) return 0;
        auto& pl = s.player[p];
        const Variant v = Variant(pl.extra_pending);
        pl.extra_pending = 0;
        if (v == V::LastStand) { pl.last_stand = std::max<u8>(pl.last_stand, 1); return 0; }   // banked on top of the retail extra life
        const VariantRecipe* r = recipe_of(vid(v));
        if (r) {   // every recipe extra man also keeps the retail life
            if (r->rescue) { pl.last_stand = u8(std::min(3, pl.last_stand + r->rescue)); pl.rescue_var = vid(v); }
            if (const u32 o = x.torso_obj(p); o && !burst_empty(r->impact)) {
                s32 ax, ay; x.aim(ax, ay);
                x.burst(r->impact, vid(v), p, x.cx(o), x.cy(o), ax, ay, 0);
            }
            if (r->every) x.arm_aura(p, AuraSlot::Extra, vid(v), r->time);
            if (!r->clone) return 0;
        }
        if (is_clone(vid(v))) {
            pl.clone = 1; pl.clone_timer = r ? r->time : 600;
            const u32 hob = proc_slot(x.torso_proc(p)) >= 0 ? x.l(x.torso_proc(p) + LSRPTR) : 0;
            if (obj_slot(hob) >= 0) {   // a helper is already out: it becomes the clone
                const int hk = proc_slot(x.l(hob + OPLINK));
                if (hk >= 0) { s.proc_var[hk] = vid(v); s.proc_owner[hk] = u8(p + 1); }
            } else {
                x.queue(VariantSpawnKind::CloneHelper, v, p, 0, 0);
            }
            return 0;   // the Clone comes with the retail extra life
        }
        return 0;   // every extra-man drop grants the retail life (arcade free-life rate)
    }
    case H_FILL: {   // SCORE GETCNT before MOVE A0,*A10(SHOTCNT): runs on all 6 meter segments (FILLUP and METERS)
        const int p = x.player_of_proc(c.a[10]);
        if (p < 0) return 0;
        const unsigned type = x.w(c.a[10] + WPN_TYP);
        const Variant v = x.weapon(p, type);
        int pct = 100;
        switch (v) {
        case V::ShrapnelSpread: pct = 85; break;
        case V::TunnelRocket: pct = 75; break;
        case V::NapalmGrenade: pct = 70; break;
        case V::WallOfLead: case V::ClusterGrenade: case V::TwinSeekers: pct = 65; break;
        case V::MortarBarrage: pct = 55; break;
        case V::QuakeShell: c.a[0] = 1u; return 0;   // 1 shell per meter bar x 6 bars = 6 Quake Shells
        default:
            if (const VariantRecipe* r = recipe_of(vid(v)); r && r->pct) pct = r->pct;
            break;
        }
        pct = pct * int(difficulty_tuning(difficulty).ammo_pct) / 100;   // HARD: 90% of every special weapon's charges
        if (pct == 100) return 0;
        const u32 shots = c.a[0] & 0xffffu;
        c.a[0] = std::max<u32>(1u, shots * u32(pct) / 100u);
        return 0;
    }
    // ------------------------------------------------------------ firing (STRT_WPN)
    case H_FIRE: {
        const int p = x.player_of_proc(c.a[13]);
        if (p < 0) return 0;
        auto& pl = s.player[p];
        if (is_thrown(pl.blade) && !pl.throw_cooldown) {
            u32 pick = 0;
            int pick_k = -1, index = 0, first_k = -1;
            u32 first = 0;
            const VariantRecipe* br = recipe_of(pl.blade);
            const int ring = br && br->saws ? br->saws : 3;
            x.each_active([&](u32 proc, int k) {
                if (s.proc_kind[k] != u8(VariantChild::Thrown) || s.proc_owner[k] != p + 1 || (s.proc_flags[k] & 4)) return;
                if (first_k < 0) { first = proc; first_k = k; }
                if (index++ == pl.throw_rr % ring && pick_k < 0) { pick = proc; pick_k = k; }
            });
            if (pick_k < 0) { pick = first; pick_k = first_k; }
            if (pick_k >= 0) {
                (void)pick;
                const u16 bdir = x.w(kBDir);
                const unsigned dir = bdir >= 1 && bdir <= 9 ? kConvert[bdir - 1] : 1;
                s.proc_flags[pick_k] |= 4; s.proc_aux[pick_k] = 0;
                s.proc_vx[pick_k] = kDirX[(dir - 1) & 7]; s.proc_vy[pick_k] = kDirY[(dir - 1) & 7];
                pl.throw_rr = u8(pl.throw_rr + 1); pl.throw_cooldown = 12;
            }
        }
        if (x.weapon(p, 1) == V::WallOfLead && (++pl.fire_count & 3) == 0) return R_RETS;   // slightly slower fire
        // Pump action: a shotgun blast, then `cool` frames in which the trigger does nothing (and costs no shell).
        if (const VariantRecipe* r = recipe_of(vid(x.weapon(p, 1))); r && r->cool) {
            if (pl.pump) return R_RETS;
            pl.pump = r->cool;
        }
        return 0;
    }
    case H_SPRAY_LOOP: {
        const int p = x.player_of_proc(c.a[13]);
        if (p < 0 || x.weapon(p, 1) != V::WallOfLead) return 0;
        auto& pl = s.player[p];
        if (pl.fire_loop < 6 && x.free_procs(x.kReserve) >= x.kReserve) { c.a[10] = 3u + pl.fire_loop; ++pl.fire_loop; return R_SPRAY_CREATE; }
        pl.fire_loop = 0;
        return 0;
    }
    case H_ROCKET_LOOP: case H_GREN_LOOP: {
        const int p = x.player_of_proc(c.a[13]);
        const bool rocket = pc == H_ROCKET_LOOP;
        if (p < 0) return 0;
        const Variant v = x.weapon(p, rocket ? 4 : 3);
        int extra = 0;
        if (rocket && v == V::TwinSeekers) extra = 1;
        else if (!rocket && v == V::MortarBarrage) extra = 2;
        else if (const VariantRecipe* r = recipe_of(vid(v))) extra = r->extra;
        if (!extra) return 0;
        auto& pl = s.player[p];
        if (pl.fire_loop < extra && x.free_procs(x.kReserve) >= x.kReserve) { ++pl.fire_loop; return rocket ? R_ROCKET_CREATE : R_GREN_CREATE; }
        pl.fire_loop = 0;
        return 0;
    }
    // ------------------------------------------------------------ spray / default bullets
    case H_NEED_END: {
        const int k = proc_slot(c.a[13]);
        if (k < 0 || s.proc_var[k] != vid(V::WallOfLead) || s.proc_aux[k] < 3 || s.proc_aux[k] > 8) return 0;
        s32 vx = s32(c.a[6]), vy = s32(c.a[7]);
        rotate(vx, vy, kFan[s.proc_aux[k] - 3]);
        c.a[6] = u32(vx); c.a[7] = u32(vy);
        return 0;
    }
    case H_DOIT: {
        const int k = proc_slot(c.a[13]);
        if (k < 0) return 0;
        if (s.proc_kind[k] == u8(VariantChild::Fragment) || s.proc_kind[k] == u8(VariantChild::CompanionRifle)) {
            c.a[0] = u32(s.proc_x[k]) << 16; c.a[1] = u32(s.proc_y[k]) << 16;
            c.a[6] = u32(s.proc_vx[k]); c.a[7] = u32(s.proc_vy[k]);
            // Companion WPN1 bolts rotate smoothly to their exact 360-deg analog velocity via draw_aimed_sprite.
            if (s.proc_kind[k] == u8(VariantChild::CompanionRifle)) shot_aim[std::size_t(k)] = 0x8000u;
            return 0;
        }
        // A recipe rifle / spread / shotgun round: speed, then the extra volley once per trigger.
        const VariantRecipe* r = recipe_of(s.proc_var[k]);
        if (!r || s.proc_kind[k] || !(fam(r, F::Rifle) || fam(r, F::Spread) || fam(r, F::Shotgun))) return 0;
        s32 vx = s32(c.a[6]), vy = s32(c.a[7]);
        if (r->speed) { vx = s32(s64(vx) * r->speed / 100); vy = s32(s64(vy) * r->speed / 100); c.a[6] = u32(vx); c.a[7] = u32(vy); }
        s.proc_flags[k] |= kVarShot;
        const int p = s.proc_owner[k] - 1;
        if (p < 0 || p > 1 || !r->extra) return 0;
        auto& pl = s.player[p];
        const u16 stamp = u16(frame_number | 1);
        if (pl.extra_frame == stamp) return 0;
        pl.extra_frame = stamp;
        const u64 len = isqrt(u64(s64(vx) * vx + s64(vy) * vy));
        if (!fam(r, F::Rifle)) {   // spray pellets fan out themselves: the volley follows the trigger aim
            s32 ax, ay; x.aim(ax, ay);
            vx = ax; vy = ay; set_length(vx, vy, s32(len));
        }
        const s32 px = s32(c.a[0]) >> 16, py = s32(c.a[1]) >> 16;
        const u16 life = r->life ? r->life : 40;
        const bool cloud = fam(r, F::Shotgun) && r->pattern == 5;   // buckshot: ragged pellet speeds, not a tidy line
        if (!burst_empty(r->muzzle)) {   // the blast off the barrel, a short step ahead of the muzzle
            s32 mx = vx, my = vy;
            set_length(mx, my, 22 << 16);
            x.burst(r->muzzle, s.proc_var[k], p, px + (mx >> 16), py + (my >> 16), vx, vy, u16(frame_number));
        }
        for (int i = 0; i < r->extra; ++i) {
            int angle, lane; bool mirror;
            Ctx::volley_slot(*r, i, mix64(frame_number * 31 + u64(i) * 0x9e37 + u64(k)), angle, lane, mirror);
            s32 ex = vx, ey = vy;
            rotate_deg(ex, ey, angle);
            if (cloud) set_length(ex, ey, s32(len * (78 + mix64(frame_number * 131 + u64(i) * 0x51ed + u64(k)) % 48) / 100));
            s32 lx = -vy, ly = vx;
            if (lane) set_length(lx, ly, lane); else lx = ly = 0;
            if (x.queue(VariantSpawnKind::Fragment, Variant(s.proc_var[k]), p, px + lx, py + ly, life, ex, ey, kVarShot))
                s.spawn[s.spawn_count - 1].pad = mirror ? 1 : 0;
        }
        return 0;
    }
    case H_LPTP: {
        const int k = proc_slot(c.a[13]);
        if (k < 0) return 0;
        if (const CompanionWeaponSpec* cw = companion_spec_of(s.proc_var[k])) {
            if (s.proc_flags[k] & kVarShot) x.steer_companion(*cw, k, c.a[8]);
            if (s.proc_kind[k] == u8(VariantChild::Fragment) || s.proc_kind[k] == u8(VariantChild::CompanionRifle)) {
                if (s.proc_aux[k] && --s.proc_aux[k]) return 0;
                c.a[10] = 1;
                return R_REGEXPNO;
            }
            return 0;
        }
        const VariantRecipe* r = recipe_of(s.proc_var[k]);
        if (r && (s.proc_flags[k] & kVarShot)) {
            x.steer(*r, k, c.a[8]);
            if (!s.proc_kind[k] && r->life && s.proc_step[k] >= r->life) { c.a[10] = 1; return R_REGEXPNO; }
        }
        if (s.proc_kind[k] != u8(VariantChild::Fragment)) return 0;
        if (s.proc_aux[k] && --s.proc_aux[k]) return 0;
        c.a[10] = 1;   // REGEXPNO selects BULL_EXP_LIST by wall
        return R_REGEXPNO;
    }
    case H_LP_WALL: {   // SCRTSTG reported wall A0 (1 left, 2 right, 3 up, 4 down)
        const int k = proc_slot(c.a[13]);
        if (k < 0) return 0;
        const u32 o = c.a[8];
        auto reflect = [&] {
            s32 vx = s32(x.l(o + OXVEL)), vy = s32(x.l(o + OYVEL));
            if (c.a[0] == 1 || c.a[0] == 2) vx = -vx; else vy = -vy;
            x.wl(o + OXVEL, u32(vx)); x.wl(o + OYVEL, u32(vy));
            x.wl(o + OXVAL, x.l(o + OXVAL) + u32(vx) * 2); x.wl(o + OYVAL, x.l(o + OYVAL) + u32(vy) * 2);
        };
        if (s.proc_var[k] == vid(V::RicochetRounds)) {
            if (s.proc_flags[k] & 1) return 0;
            reflect();
            s.proc_flags[k] |= 1;
            return R_C1;
        }
        if (const CompanionWeaponSpec* cw = companion_spec_of(s.proc_var[k])) {
            if (!(s.proc_flags[k] & kVarShot) || obj_slot(o) < 0) return 0;
            if (s.proc_bounce[k] < cw->bounce) {
                ++s.proc_bounce[k];
                s.proc_last[k] = 0;
                reflect();
                return R_C1;
            }
            return 0;
        }
        const VariantRecipe* r = recipe_of(s.proc_var[k]);
        if (!r || !(s.proc_flags[k] & kVarShot) || obj_slot(o) < 0) return 0;
        const int p = s.proc_owner[k] - 1;
        const bool impact = !burst_empty(r->impact) && !(s.proc_flags[k] & kVarBurst);
        if (impact) {   // first wall contact: the burst points back into the room
            s.proc_flags[k] |= kVarBurst;
            x.burst(r->impact, s.proc_var[k], p, x.cx(o), x.cy(o), -s32(x.l(o + OXVEL)), -s32(x.l(o + OYVEL)), u16(k));
        }
        if (s.proc_bounce[k] < r->bounce) {
            ++s.proc_bounce[k];
            s.proc_last[k] = 0;
            s.proc_flags[k] &= u8(~kVarBurst);
            reflect();
            return R_C1;
        }
        return 0;
    }
    // ------------------------------------------------------------ pod bombs
    case H_POD_DOME: {
        const int k = proc_slot(c.a[13]);
        if (k < 0) return 0;
        const auto kind = VariantChild(s.proc_kind[k]);
        // Allow single-shot Widescreen mine blasts (e.g. Spinning Razor detonation) even when Variants are OFF.
        if (!variants_active()) {
            if (kind != VariantChild::Blast) return 0;
            c.a[0] = u32(s.proc_x[k] - 8) << 16; c.a[1] = u32(s.proc_y[k] - 8) << 16;
            c.a[6] = c.a[7] = 0;
            x.ww(c.a[13] + AGE, std::max<u16>(1, s.proc_aux[k]));
            s.proc_kind[k] = 0;
            return 0;
        }
        if (kind == VariantChild::PodShot) {   // a recipe pod beside the retail one: own path, retail fuse
            c.a[0] = u32(s.proc_x[k] - 8) << 16; c.a[1] = u32(s.proc_y[k] - 8) << 16;
            c.a[6] = u32(s.proc_vx[k]); c.a[7] = u32(s.proc_vy[k]);
            return 0;
        }
        if (kind == VariantChild::None) {
            const VariantRecipe* r = recipe_of(s.proc_var[k]);
            if (!fam(r, F::Pod)) return 0;
            s32 vx = s32(c.a[6]), vy = s32(c.a[7]);
            const s32 px = s32(c.a[0]) >> 16, py = s32(c.a[1]) >> 16;
            if (r->home) {   // the pod launches straight at the nearest enemy
                s32 ex, ey;
                if (x.nearest_enemy(px, py, 220, ex, ey)) {
                    const u64 len = isqrt(u64(s64(vx) * vx + s64(vy) * vy));
                    vx = ex - px; vy = ey - py; set_length(vx, vy, s32(len));
                }
            }
            if (r->speed) { vx = s32(s64(vx) * r->speed / 100); vy = s32(s64(vy) * r->speed / 100); }
            c.a[6] = u32(vx); c.a[7] = u32(vy);
            s.proc_flags[k] |= kVarShot; s.proc_vx[k] = vx; s.proc_vy[k] = vy;
            const int p = s.proc_owner[k] - 1;
            if (p < 0 || p > 1 || !r->extra) return 0;
            auto& pl = s.player[p];
            const u16 stamp = u16(frame_number | 1);
            if (pl.extra_frame == stamp) return 0;
            pl.extra_frame = stamp;
            for (int i = 0; i < r->extra; ++i) {
                int angle, lane; bool mirror;
                Ctx::volley_slot(*r, i, mix64(frame_number * 37 + u64(i) * 0x7f4a + u64(k)), angle, lane, mirror);
                s32 ex = vx, ey = vy;
                rotate_deg(ex, ey, angle);
                s32 lx = -vy, ly = vx;
                if (lane) set_length(lx, ly, lane); else lx = ly = 0;
                x.queue(VariantSpawnKind::PodShot, Variant(s.proc_var[k]), p, px + 8 + lx, py + 8 + ly, 1, ex, ey, kVarShot);
            }
            return 0;
        }
        if (kind != VariantChild::Blast && kind != VariantChild::Patch && kind != VariantChild::Trail) return 0;
        c.a[0] = u32(s.proc_x[k] - 8) << 16; c.a[1] = u32(s.proc_y[k] - 8) << 16;
        c.a[6] = c.a[7] = 0;
        x.ww(c.a[13] + AGE, std::max<u16>(1, s.proc_aux[k]));
        return 0;
    }
    case H_POD_OBJ: {
        const int k = proc_slot(c.a[13]);
        if (k >= 0 && s.proc_kind[k] == u8(VariantChild::Patch) && obj_slot(c.a[8]) >= 0) x.ww(c.a[8] + OID, 0x4205);  // pierce
        return 0;
    }
    case H_POD_BOOM: {
        const int k = proc_slot(c.a[13]);
        if (k < 0 || obj_slot(c.a[8]) < 0) return 0;
        if (const CompanionWeaponSpec* cw = companion_spec_of(s.proc_var[k])) {
            if (s.proc_kind[k] == u8(VariantChild::PodShot) && cw->blast_frags && !(s.proc_flags[k] & kVarSecondary)) {
                const int p = std::clamp(int(s.proc_owner[k]) - 1, 0, 1);
                const s32 px = x.cx(c.a[8]), py = x.cy(c.a[8]);
                const int nf = std::min<int>(cw->blast_frags, 4);
                const s32 spd = 22 << 14;
                for (int i = 0; i < nf; ++i) {
                    s32 vx = spd, vy = 0;
                    rotate_deg(vx, vy, int(k) * 29 + i * 360 / nf);
                    if (x.queue(VariantSpawnKind::Fragment, Variant(s.proc_var[k]), p, px, py, 12, vx, vy, u8(kVarSecondary | kVarCompanionFlag)))
                        s.spawn[s.spawn_count - 1].pad = extra_shot_pad(s.proc_pad[k]);
                }
            }
            return 0;
        }
        if (const VariantRecipe* r = recipe_of(s.proc_var[k]); fam(r, F::Pod) && (s.proc_flags[k] & kVarShot) &&
            (s.proc_kind[k] == u8(VariantChild::None) || s.proc_kind[k] == u8(VariantChild::PodShot))) {
            if (!burst_empty(r->impact))
                x.burst(r->impact, s.proc_var[k], s.proc_owner[k] - 1, x.cx(c.a[8]), x.cy(c.a[8]), s.proc_vx[k], s.proc_vy[k], u16(k));
            return 0;
        }
        if (s.proc_kind[k]) return 0;
        const int p = s.proc_owner[k] - 1;
        const s32 px = x.cx(c.a[8]), py = x.cy(c.a[8]);
        if (s.proc_var[k] == vid(V::ClusterGrenade)) {
            for (int d = 0; d < 8; d += 2) x.queue(VariantSpawnKind::Blast, V::ClusterGrenade, p, px + kDirX[d] / 5, py + kDirY[d] / 5);
        } else if (s.proc_var[k] == vid(V::NapalmGrenade) && x.live_children(VariantChild::Patch, p) < 4) {
            x.queue(VariantSpawnKind::Patch, V::NapalmGrenade, p, px, py, 120);
        }
        return 0;
    }
    // ------------------------------------------------------------ grenade lobber
    case H_GREN_OBJ: {
        const int k = proc_slot(c.a[13]);
        if (k < 0 || !s.proc_aux[k]) return 0;
        const VariantRecipe* r = recipe_of(s.proc_var[k]);
        if (s.proc_var[k] != vid(V::MortarBarrage) && !fam(r, F::Lobber)) return 0;
        const unsigned dir = x.w(c.a[13] + BLTDIR);
        if (dir < 1 || dir > 8) return 0;
        s32 ox, oy;
        if (r && r->pattern == 2) {   // a sideways line of shells
            const int i = s.proc_aux[k] - 1, sign = (i & 1) ? -1 : 1, kk = i / 2 + 1;
            const s32 d = sign * kk * std::max<int>(r->fan, 12);
            ox = -kDirY[dir - 1] * d / 100; oy = kDirX[dir - 1] * d / 100;
        } else {                      // shells walk further along the aim
            const s32 d = (r ? std::max<int>(r->fan, 12) : 30) * s.proc_aux[k];
            ox = kDirX[dir - 1] * d / 100; oy = kDirY[dir - 1] * d / 100;
        }
        c.a[0] += u32(ox) << 16;
        c.a[1] += u32(oy) << 16;
        wlong(*this, c.sp, c.a[0]);   // WPN4 pops the saved X for the ground shadow
        return 0;
    }
    case H_GREN_BOOM: {
        const int k = proc_slot(c.a[13]);
        if (k < 0 || obj_slot(c.a[8]) < 0) return 0;
        const int p = s.proc_owner[k] - 1;
        const s32 px = x.cx(c.a[8]), py = x.cy(c.a[8]) + 6;
        if (const VariantRecipe* r = recipe_of(s.proc_var[k]); fam(r, F::Lobber) && !s.proc_kind[k]) {
            const unsigned dir = x.w(c.a[13] + BLTDIR);
            const s32 rx = dir >= 1 && dir <= 8 ? kDirX[dir - 1] : 0, ry = dir >= 1 && dir <= 8 ? kDirY[dir - 1] : 0;
            if (!burst_empty(r->impact)) x.burst(r->impact, s.proc_var[k], p, px, py, rx, ry, u16(k));
            return 0;
        }
        if (s.proc_var[k] == vid(V::MortarBarrage)) {
            x.queue(VariantSpawnKind::Blast, V::MortarBarrage, p, px, py);
            for (int d = 2; d < 8; d += 4) x.queue(VariantSpawnKind::Blast, V::MortarBarrage, p, px + kDirX[d] / 5, py + kDirY[d] / 5);
        } else if (s.proc_var[k] == vid(V::QuakeShell)) {
            x.shake(V::QuakeShell, p, 30);
            for (int d = 0; d < 8; d += 2) x.queue(VariantSpawnKind::Blast, V::QuakeShell, p, px + kDirX[d] / 4, py + kDirY[d] / 4);
            x.stun(p, 30);
        }
        return 0;
    }
    // ------------------------------------------------------------ rockets
    case H_MISS: {
        const int k = proc_slot(c.a[13]);
        if (k < 0) return 0;
        if (s.proc_kind[k] == u8(VariantChild::CompanionRocket)) {
            c.a[0] = u32(s.proc_x[k]) << 16; c.a[1] = u32(s.proc_y[k]) << 16;
            c.a[6] = u32(s.proc_vx[k]); c.a[7] = u32(s.proc_vy[k]);
            shot_aim[std::size_t(k)] = 0x8000u;   // 360-deg analog rocket sprite rotation
            return 0;
        }
        s32 vx = s32(c.a[6]), vy = s32(c.a[7]);
        if (s.proc_var[k] == vid(V::TunnelRocket)) { vx = vx * 3 / 2; vy = vy * 3 / 2; }
        else if (s.proc_var[k] == vid(V::TwinSeekers)) rotate(vx, vy, kSplay[s.proc_aux[k] & 1]);
        else if (const VariantRecipe* r = recipe_of(s.proc_var[k]); fam(r, F::Rocket) && !s.proc_kind[k]) {
            if (r->speed) { vx = s32(s64(vx) * r->speed / 100); vy = s32(s64(vy) * r->speed / 100); }
            if (s.proc_aux[k]) {   // CREATE re-entry index: splay the extra rockets
                int angle, lane; bool mirror;
                Ctx::volley_slot(*r, s.proc_aux[k] - 1, mix64(frame_number + u64(k)), angle, lane, mirror);
                rotate_deg(vx, vy, angle + lane / 3);
                s.proc_pad[k] = mirror ? 1 : 0;
            }
            s.proc_flags[k] |= kVarShot;
        } else return 0;
        c.a[6] = u32(vx); c.a[7] = u32(vy);
        return 0;
    }
    case H_MISS_LOOP: {
        const int k = proc_slot(c.a[13]);
        if (k < 0) return 0;
        if (const CompanionWeaponSpec* cw = companion_spec_of(s.proc_var[k]); cw && s.proc_kind[k] == u8(VariantChild::CompanionRocket)) {
            if (s.proc_flags[k] & kVarShot) x.steer_companion(*cw, k, c.a[8]);
            if (s.proc_aux[k] && !--s.proc_aux[k]) {
                c.a[10] = 1;
                return R_REGEXPNO;
            }
            return 0;
        }
        if (const VariantRecipe* r = recipe_of(s.proc_var[k]); r && (s.proc_flags[k] & kVarShot)) {
            x.steer(*r, k, c.a[8]);
            // A recipe rocket with a life ends there like a rifle round (LPZ_TP shares
            // REGEXPNO): its impact burst, then the retail wall explosion.
            if (r->life && !s.proc_kind[k] && s.proc_step[k] >= r->life && obj_slot(c.a[8]) >= 0) {
                if (!(s.proc_flags[k] & kVarBurst) && !burst_empty(r->impact)) {
                    s.proc_flags[k] |= kVarBurst;
                    const u32 o = c.a[8];
                    x.burst(r->impact, s.proc_var[k], s.proc_owner[k] - 1, x.cx(o), x.cy(o), s32(x.l(o + OXVEL)), s32(x.l(o + OYVEL)), u16(k));
                }
                c.a[10] = 1;
                return R_REGEXPNO;
            }
            return 0;
        }
        if (s.proc_var[k] != vid(V::TwinSeekers) || obj_slot(c.a[8]) < 0) return 0;
        const u32 o = c.a[8];
        const s32 ox = x.cx(o), oy = x.cy(o);
        s64 best = 180 * 180;
        s32 tx = 0, ty = 0;
        bool found = false;
        for (u32 n = x.l(kObjLst), guard = 0; n && guard < object_slots; n = x.l(n), ++guard) {
            if (obj_slot(n) < 0) break;
            const u16 fl = x.w(n + OFLAGS);
            if (!(fl & 0x8000) || (fl & 0x0900)) continue;
            const u16 id = x.w(n + OID);
            if ((id & 0xe000) != 0x8000) continue;
            const unsigned type = (id >> 8) & 0x1f;
            if (type == 0x15 || type == 0x16 || type == 0x05) continue;
            if (type == 0x0a && (id & 0xff) == 0x40) continue;
            const s32 dx = x.cx(n) - ox, dy = x.cy(n) - oy;
            const s64 d = s64(dx) * dx + s64(dy) * dy;
            if (d < best) { best = d; tx = dx; ty = dy; found = true; }
        }
        if (!found) return 0;
        s32 vx = s32(x.l(o + OXVEL)), vy = s32(x.l(o + OYVEL));
        const s64 cross = s64(vx >> 8) * ty - s64(vy >> 8) * tx;
        rotate(vx, vy, kSteer[cross < 0 ? 1 : 0]);
        x.wl(o + OXVEL, u32(vx)); x.wl(o + OYVEL, u32(vy));
        return 0;
    }
    case H_MISS_WALL: {
        const int k = proc_slot(c.a[13]);
        if (k < 0 || obj_slot(c.a[8]) < 0) return 0;
        if (const CompanionWeaponSpec* cw = companion_spec_of(s.proc_var[k]); cw && s.proc_kind[k] == u8(VariantChild::CompanionRocket)) {
            if (cw->blast_blasts && !(s.proc_flags[k] & kVarBurst)) {
                s.proc_flags[k] |= kVarBurst;
                const u32 o = c.a[8];
                const int p = std::clamp(int(s.proc_owner[k]) - 1, 0, 1);
                if (x.queue(VariantSpawnKind::Blast, Variant(s.proc_var[k]), p, x.cx(o), x.cy(o), 1, 0, 0, u8(kVarSecondary | kVarCompanionFlag)))
                    s.spawn[s.spawn_count - 1].pad = extra_shot_pad(s.proc_pad[k]);
            }
            return 0;
        }
        if (const VariantRecipe* r = recipe_of(s.proc_var[k]); r && (s.proc_flags[k] & kVarShot)) {
            if (!(s.proc_flags[k] & kVarBurst) && !burst_empty(r->impact)) {
                s.proc_flags[k] |= kVarBurst;
                const u32 o = c.a[8];
                x.burst(r->impact, s.proc_var[k], s.proc_owner[k] - 1, x.cx(o), x.cy(o), -s32(x.l(o + OXVEL)), -s32(x.l(o + OYVEL)), u16(k));
            }
            return 0;
        }
        if (s.proc_var[k] != vid(V::TunnelRocket) || (s.proc_flags[k] & 2)) return 0;
        s.proc_flags[k] |= 2;
        const u32 o = c.a[8];
        const s32 vx = s32(x.l(o + OXVEL)) >> 16, vy = s32(x.l(o + OYVEL)) >> 16;
        const s32 px = x.cx(o) - vx * 3, py = x.cy(o) - vy * 3;
        const int p = s.proc_owner[k] - 1;
        x.queue(VariantSpawnKind::Blast, V::TunnelRocket, p, px, py);
        x.queue(VariantSpawnKind::Blast, V::TunnelRocket, p, px - vy * 3, py + vx * 3);
        x.queue(VariantSpawnKind::Blast, V::TunnelRocket, p, px + vy * 3, py - vx * 3);
        return 0;
    }
    // ------------------------------------------------------------ collisions (COLL2 ColLists)
    case H_COLL: {
        u32 b1 = c.b[1], b2 = c.b[2];
        // A recipe item touching a live non-boss enemy: knockback, then its kill burst
        // (at most once per enemy every 6 frames, so overlapping shots cannot stack).
        auto x_hit = [&](const VariantRecipe& r, u16 v, int p, u32 self, u32 other, int ko) {
            s32 rx = s32(x.l(self + OXVEL)), ry = s32(x.l(self + OYVEL));
            if (!rx && !ry) { rx = x.cx(other) - x.cx(self); ry = x.cy(other) - x.cy(self); }
            if (r.knock && (rx || ry)) {
                s32 kx = rx, ky = ry;
                set_length(kx, ky, s32(r.knock) << 16);
                x.wl(other + OXVAL, x.l(other + OXVAL) + u32(kx)); x.wl(other + OYVAL, x.l(other + OYVAL) + u32(ky));
            }
            if (burst_empty(r.kill)) return;
            const u16 mark = u16(frame_number | 1);
            if (s.obj_mark[ko] && u16(mark - s.obj_mark[ko]) <= 6) return;
            s.obj_mark[ko] = mark;
            x.burst(r.kill, v, p, x.cx(other), x.cy(other), rx, ry, u16(ko));
        };
        auto apply = [&](u32 self, u32 other, u32& bself, u32& bother) {
            const int ks = obj_slot(self), ko = obj_slot(other);
            if (ks < 0 || ko < 0) return;
            const u16 sid = x.w(self + OID), so = x.w(other + OID);
            const bool enemy = (so & 0xe000) == 0x8000;
            const bool is_razor = enhanced && so == 0x0b00;
            const bool target = enemy || is_razor;
            const unsigned otype = (so >> 8) & 0x1f;
            // Widescreen boss armour (Ruleset 30): an accumulator keeps 100 of every boss_armour_pct
            // shot contacts, which offsets the faster fire and larger arsenal so a boss lasts about as
            // long as in Classic (include/stv/gsp/difficulty.hpp). Shots are still consumed.
            if ((sid & 0xff00) == 0x4200 && enemy && bother && boss_type(otype) && enhanced) {
                const u32 circuit = std::min<u32>(x.w(kCircuit), 2u);
                const u32 which = circuit == 0 ? kBossMutoid : circuit == 1 ? kBossScarface : otype == 0x0au ? kBossCobra : kBossFinalMutoid;
                const int humans = extra_players_humans(*this, x.w(0x010ee600u));
                const u32 pct = std::max<u32>(100u, boss_armour_pct(which, humans >= 2, difficulty, enhanced_season(*this)) *
                                                    kExtraHumanBossPct[which][humans > 2 ? humans - 2 : 0] / 100u);
                constexpr u32 kDen = 240u;   // the accumulator is held below this, in a byte of the snapshot
                const u32 num = std::max<u32>(1u, (100u * kDen + pct / 2u) / pct);
                auto& acc = s.player[0].boss_armor;
                const u32 next = u32(acc) + num;
                if (next >= kDen) acc = std::uint16_t(next - kDen);
                else { acc = std::uint16_t(next); bother = 0; }
            }
            if ((sid & 0xff00) == 0x4200 && target) {
                const int k = proc_slot(x.l(self + OPLINK));
                if (k < 0) return;
                const Variant v = Variant(s.proc_var[k]);
                const auto kind = VariantChild(s.proc_kind[k]);
                const bool boss = enemy && boss_type(otype);
                const int p = s.proc_owner[k] - 1;
                if (const CompanionWeaponSpec* cw = companion_spec_of(vid(v))) {
                    const bool secondary = (s.proc_flags[k] & kVarSecondary) != 0;
                    // Players 3/4 fire on companion slots: the kill award that follows this hit is theirs.
                    extra_players_note_hit(*this, int(s.proc_pad[k] & 7u), other);
                    if (boss) {
                        const unsigned cad = std::max<unsigned>(1u, cw->boss_cadence);
                        if (p < 0 || (++s.player[p].damage_count % cad) != 0) bother = 0;
                        return;
                    }
                    if (s.proc_last[k] != u16(ko + 1)) {
                        s.proc_last[k] = u16(ko + 1);
                        if (s.proc_count[k] < 255) ++s.proc_count[k];
                        if (!is_razor || (proc_slot(x.l(other + OPLINK)) >= 0 && rb(*this, x.l(other + OPLINK) + 0x130u) != 0u))
                            companions_note_kill(*this, int(s.proc_pad[k] & 7u));
                        if (cw->knock) {
                            s32 kx = s32(x.l(self + OXVEL)), ky = s32(x.l(self + OYVEL));
                            if (!kx && !ky) { kx = x.cx(other) - x.cx(self); ky = x.cy(other) - x.cy(self); }
                            if (kx || ky) {
                                set_length(kx, ky, s32(cw->knock) << 16);
                                x.wl(other + OXVAL, x.l(other + OXVAL) + u32(kx));
                                x.wl(other + OYVAL, x.l(other + OYVAL) + u32(ky));
                            }
                        }
                        if (!secondary && p >= 0 && (cw->blast_blasts || cw->patch_life)) {
                            const u16 mark = u16(frame_number | 1);
                            if (!s.obj_mark[ko] || u16(mark - s.obj_mark[ko]) > 8) {
                                s.obj_mark[ko] = mark;
                                const u8 sflags = u8(kVarSecondary | kVarCompanionFlag);
                                if (cw->blast_blasts && cw->kind != CompanionWeaponKind::Shotgun)
                                    if (x.queue(VariantSpawnKind::Blast, v, p, x.cx(other), x.cy(other), 1, 0, 0, sflags))
                                        s.spawn[s.spawn_count - 1].pad = extra_shot_pad(s.proc_pad[k]);
                                if (cw->patch_life && x.live_children(VariantChild::Patch, p) < 4 &&
                                    x.queue(VariantSpawnKind::Patch, v, p, x.cx(other), x.cy(other), cw->patch_life, 0, 0, sflags))
                                    s.spawn[s.spawn_count - 1].pad = extra_shot_pad(s.proc_pad[k]);
                            }
                        }
                    }
                    if (bself == KILL_BULL && s.proc_count[k] <= cw->pierce) bself = 0;
                    return;
                }
                if (const VariantRecipe* r = recipe_of(vid(v))) {
                    const bool secondary = (s.proc_flags[k] & kVarSecondary) != 0;
                    if (boss) {   // children hurt bosses only on the recipe cadence (main rounds stay retail)
                        if (kind != VariantChild::None && (p < 0 || !r->boss || (++s.player[p].damage_count % r->boss) != 0)) bother = 0;
                        return;
                    }
                    if (s.proc_last[k] != u16(ko + 1)) {
                        s.proc_last[k] = u16(ko + 1);
                        if (s.proc_count[k] < 255) ++s.proc_count[k];
                        if (!secondary && p >= 0) x_hit(*r, vid(v), p, self, other, ko);
                        // A companion's own shots carry its knockback (no kill burst: children never chain).
                        else if (p >= 0 && r->knock && r->family == u8(VariantFamily::Helper) && kind == VariantChild::Fragment) {
                            s32 kx = s32(x.l(self + OXVEL)), ky = s32(x.l(self + OYVEL));
                            if (kx || ky) {
                                set_length(kx, ky, s32(r->knock) << 16);
                                x.wl(other + OXVAL, x.l(other + OXVAL) + u32(kx)); x.wl(other + OYVAL, x.l(other + OYVAL) + u32(ky));
                            }
                        }
                    }
                    if (bself == KILL_BULL && s.proc_count[k] <= r->pierce) bself = 0;
                    return;
                }
                if (v == V::HotLead && bself == KILL_BULL && !boss) {
                    if (s.proc_last[k] != ko + 1) { s.proc_last[k] = u16(ko + 1); ++s.proc_aux[k]; }
                    if (s.proc_aux[k] <= 2) bself = 0;   // pierce two enemies
                }
                if (v == V::RicochetRounds && (s.proc_flags[k] & 1) && boss && p >= 0 && (++s.player[p].damage_count & 1)) bother = 0;
                if (v == V::ShrapnelSpread && kind == VariantChild::None && !(s.proc_flags[k] & 2) && bself == KILL_BULL && !boss) {
                    s.proc_flags[k] |= 2;
                    for (const Rot& r : kShard) {
                        s32 vx = s32(x.l(self + OXVEL)) * 4 / 5, vy = s32(x.l(self + OYVEL)) * 4 / 5;
                        rotate(vx, vy, r);
                        x.queue(VariantSpawnKind::Fragment, V::ShrapnelSpread, p, x.cx(self), x.cy(self), 10, vx, vy);
                    }
                }
                if (kind == VariantChild::Fragment && boss) bother = 0;   // fragments do not hurt bosses
                if (v == V::TwinSeekers && boss && p >= 0) { const unsigned n = ++s.player[p].damage_count % 5; if (n == 1 || n == 2 || n == 4) bother = 0; }
                return;
            }
            // Recipe saws and shields: their kill burst on every enemy (and Spinning Razor) they touch.
            if (target && !(enemy && (boss_type(otype) || otype == 0x15 || otype == 0x16)) && ((sid & 0xff00) == 0x4d00 || sid == 0x4103 || sid == 0x4104)) {
                const int k = proc_slot(x.l(self + OPLINK));
                if (k >= 0) if (const VariantRecipe* r = recipe_of(s.proc_var[k]); r && s.proc_owner[k])
                    x_hit(*r, s.proc_var[k], s.proc_owner[k] - 1, self, other, ko);
                return;
            }
            // Reflector: an enemy shot that touches the ring flies back as a player shot.
            if ((sid & 0xe000) == 0x8000 && ((sid >> 8) & 0x1f) == 0x15 && bself == KILL_CBALL && (so & 0xff00) == 0x4100) {
                const int rk = proc_slot(x.l(other + OPLINK));
                if (rk < 0) return;
                const VariantRecipe* rr = recipe_of(s.proc_var[rk]);
                if (s.proc_var[rk] != vid(V::Reflector) && !(rr && rr->reflect)) return;
                bself = 0;
                x.wl(self + OXVEL, 0u - x.l(self + OXVEL)); x.wl(self + OYVEL, 0u - x.l(self + OYVEL));
                x.ww(self + OID, 0x4201);
                if (const int ck = proc_slot(x.l(self + OPLINK)); ck >= 0) {
                    s.proc_var[ck] = rr ? u16(0) : vid(V::Reflector); s.proc_owner[ck] = s.proc_owner[rk];
                    shot_aim[std::size_t(ck)] = 0;   // drawn as an ordinary retail rifle shot
                }
                return;
            }
            // Bulldozer boots: grunts and hulks the player runs into are flattened.
            if ((sid == 0x4101 || sid == 0x4102) && bself == KILL_PLYR && enemy && (otype == 0x03 || otype == 0x06)) {
                const int p = sid - 0x4101;
                const VariantRecipe* rr = recipe_of(s.player[p].shoe);
                if (s.player[p].shoe != vid(V::BulldozerBoots) && !(rr && rr->ram)) return;
                const u32 tp = x.torso_proc(p);
                const u32 legs = proc_slot(tp) >= 0 ? x.l(tp + LEG_PRC) : 0;
                if (proc_slot(legs) < 0 || !x.w(legs + SHOECNT)) return;
                bself = 0; bother = 0;
                const u16 mark = u16(frame_number | 1);
                if (!s.obj_mark[ko] || u16(mark - s.obj_mark[ko]) > 12) {
                    s.obj_mark[ko] = mark;
                    x.queue(VariantSpawnKind::Blast, Variant(s.player[p].shoe), p, x.cx(other), x.cy(other), 1, 0, 0, rr ? kVarSecondary : u8(0));
                    if (rr && !burst_empty(rr->kill)) {
                        x.burst(rr->kill, s.player[p].shoe, p, x.cx(other), x.cy(other), x.cx(other) - x.cx(self), x.cy(other) - x.cy(self), u16(ko));
                    }
                }
            }
        };
        apply(c.a[1], c.a[2], b1, b2);
        apply(c.a[2], c.a[1], b2, b1);
        c.b[1] = b1; c.b[2] = b2;
        return 0;
    }
    case H_RBTEXP: {   // ROBOTS RBT_EXP: A10 = killer process, A9 = killer OID
        const int k = proc_slot(c.a[10]);
        if (k < 0) return 0;
        if (const CompanionWeaponSpec* cw = companion_spec_of(s.proc_var[k]); cw && cw->burn) { c.a[9] = 0; return 0; }
        const VariantRecipe* r = recipe_of(s.proc_var[k]);
        if (s.proc_var[k] == vid(V::HotLead) || (r && r->burn)) c.a[9] = 0;   // explode (burn) instead of shattering
        return 0;
    }
    case H_KILLPLYR: {   // KILL_PLYR "YES, KILL THIS PLYR": A7 = player process, A8 = player object
        const int p = x.player_of_proc(c.a[7]);
        if (p < 0) return 0;
        auto& pl = s.player[p];
        if (pl.grace) return R_GAMOK;   // the free smart bomb is on its way
        if (!pl.last_stand) return 0;
        --pl.last_stand;
        pl.grace = 45;
        if (const u32 o = x.torso_obj(p)) {
            x.queue(VariantSpawnKind::SmartBomb, pl.rescue_var ? Variant(pl.rescue_var) : V::LastStand, p, 0, 0);
            if (const VariantRecipe* r = recipe_of(pl.rescue_var); r && !burst_empty(r->impact)) {
                s32 ax, ay; x.aim(ax, ay);
                x.burst(r->impact, pl.rescue_var, p, x.cx(o), x.cy(o), ax, ay, 1);
            }
        }
        if (!pl.last_stand) pl.rescue_var = 0;
        return R_GAMOK;
    }
    case H_RINGS: {   // RINGS entry: A10 = time, A9 = player
        const int k = proc_slot(c.a[13]);
        const int p = int(c.a[9] & 0xff) - 1;
        if (k < 0 || p < 0 || p > 1 || !s.proc_var[k]) return 0;
        if (s.proc_var[k] == vid(V::Reflector)) c.a[10] = std::max<u32>(60, c.a[10] * 9 / 10);
        else if (const VariantRecipe* r = recipe_of(s.proc_var[k]); r && r->pct) c.a[10] = std::max<u32>(60, c.a[10] * r->pct / 100);
        s.player[p].ring_timer = u16(std::min<u32>(c.a[10], 0xffff));
        return 0;
    }
    case H_SHOECNT: {   // SHOEON: A0 = legs process, A1 = shoe time
        for (int p = 0; p < 2; ++p) {
            const u32 tp = x.torso_proc(p);
            if (proc_slot(tp) < 0 || x.l(tp + LEG_PRC) != c.a[0]) continue;
            if (s.player[p].shoe == vid(V::Afterburner)) c.a[1] = std::max<u32>(60, c.a[1] * 19 / 20);
            else if (s.player[p].shoe == vid(V::BulldozerBoots)) c.a[1] = 480;
            else if (const VariantRecipe* r = recipe_of(s.player[p].shoe); r && r->pct) c.a[1] = std::max<u32>(60, c.a[1] * r->pct / 100);
        }
        return 0;
    }
    case H_STUFFVEL: {   // STUFF_VEL: A13 = legs process, A0/A1 = velocity
        const int p = x.player_of_proc(c.a[13]);
        if (p < 0 || !x.w(c.a[13] + SHOECNT)) return 0;
        int pct = 0;
        if (s.player[p].shoe == vid(V::Afterburner)) pct = 125;
        else if (const VariantRecipe* r = recipe_of(s.player[p].shoe); r && r->move) pct = r->move;
        if (!pct) return 0;
        c.a[0] = u32(s32(c.a[0]) * pct / 100); c.a[1] = u32(s32(c.a[1]) * pct / 100);
        return 0;
    }
    // ------------------------------------------------------------ blades
    case H_SAWS: {   // DOSAWS: A8 = player number; A11 = saw count (set by the retail MOVK)
        const int p = int(c.a[8] & 0xff) - 1;
        if (p < 0 || p > 1) return 0;
        if (s.player[p].blade == vid(V::BuzzStorm)) c.a[11] = 5;
        else if (s.player[p].blade == vid(V::ThrownBlades)) c.a[11] = 3;
        else if (const VariantRecipe* r = recipe_of(s.player[p].blade); r && r->saws) c.a[11] = r->saws;
        return 0;
    }
    case H_ORBIT1: case H_ORBIT2: {   // after the retail orbit multiplier load (A0)
        const int k = proc_slot(c.a[13]);
        if (k >= 0 && s.proc_var[k] == vid(V::BuzzStorm)) c.a[0] += 3;
        else if (const VariantRecipe* r = k >= 0 ? recipe_of(s.proc_var[k]) : nullptr; r && r->orbit) c.a[0] = u32(std::max<s32>(1, s32(c.a[0]) + r->orbit));
        return 0;
    }
    case H_CHAINHIT: {   // CHAINHIT: A1 = hits, before CMPI MAXHITS
        const int k = proc_slot(c.a[13]);
        if (k < 0) return 0;
        if (s.proc_var[k] == vid(V::BuzzStorm)) c.a[1] *= 2;                         // half duration
        else if (s.proc_var[k] == vid(V::ThrownBlades)) c.a[1] = c.a[1] >= 10 ? 5u : 0u;   // breaks after 10 kills
        else if (const VariantRecipe* r = recipe_of(s.proc_var[k]); r && r->wear) c.a[1] /= 2;   // lasts twice as long
        return 0;
    }
    case H_ENCIRCLE: {   // after ENCIRCLE stored the saw position: thrown saws fly out and back
        const int k = proc_slot(c.a[13]);
        const u32 o = c.a[8];
        if (k < 0 || s.proc_kind[k] != u8(VariantChild::Thrown) || !(s.proc_flags[k] & 4) || obj_slot(o) < 0) return 0;
        const int p = s.proc_owner[k] - 1;
        const u32 t = p >= 0 ? x.torso_obj(p) : 0;
        if (!t) { s.proc_flags[k] &= ~4; return 0; }
        const s32 bx = s32(x.l(t + OXVAL)), by = s32(x.l(t + OYVAL));
        if (s.proc_aux[k] == 0) { s.proc_x[k] = s32(x.l(o + OXVAL)) - bx; s.proc_y[k] = s32(x.l(o + OYVAL)) - by; }
        const s32 a = ++s.proc_aux[k];
        constexpr s32 kFrames = 40;
        const s32 dist = a >= kFrames ? 0 : 120 * 4 * a * (kFrames - a) / (kFrames * kFrames);   // parabola, out and back
        x.wl(o + OXVAL, u32(bx + s.proc_x[k] + ((s.proc_vx[k] * dist / 100) << 16)));
        x.wl(o + OYVAL, u32(by + s.proc_y[k] + ((s.proc_vy[k] * dist / 100) << 16)));
        if (a >= kFrames) { s.proc_flags[k] &= ~4; s.proc_aux[k] = 0; }
        return 0;
    }
    case H_HELPER: {   // POW2 ENCIRCLE end: the Clone mirrors the player across the arena
        const int k = proc_slot(c.a[13]);
        if (k < 0 || !is_clone(s.proc_var[k]) || obj_slot(c.a[8]) < 0) return 0;
        const int p = s.proc_owner[k] - 1;
        const u32 t = p >= 0 ? x.torso_obj(p) : 0;
        if (!t) return 0;
        const s32 left = enhanced_scene(*this) ? 0x24 : 0x20, right = enhanced_scene(*this) ? 0x200 : 0x173;
        const s32 cxw = s16(rlong(*this, kWorldTL)) + (left + right) / 2;
        const s32 mx = 2 * cxw - x.cx(t) - s32(x.w(c.a[8] + OSIZEX)) / 2;
        x.wl(c.a[8] + OXVAL, u32(mx) << 16);
        x.wl(c.a[8] + OYVAL, x.l(t + OYVAL));
        return 0;
    }
    case H_SBVICTIM: {   // SBOMB victim: A8 = victim, A9 = P1DATA/P2DATA of the bomber
        extra_players_bomb_victim(*this, c.a[8]);
        const int p = c.a[9] == kP1Data ? 0 : 1;
        auto& pl = s.player[p];
        if (!pl.gold_timer || pl.gold_drops >= (pl.gold_max ? pl.gold_max : 4) || obj_slot(c.a[8]) < 0) return 0;
        ++pl.gold_drops;
        x.queue(VariantSpawnKind::Cash, pl.smart_var ? Variant(pl.smart_var) : V::GoldRushBomb, p, x.cx(c.a[8]), x.cy(c.a[8]));
        return 0;
    }
    default: return 0;
    }
}

} // namespace stv::gsp
