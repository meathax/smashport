#include "stv/gsp/turrets.hpp"
#include "stv/gsp/machine.hpp"
#include "stv/gsp/ops.hpp"
#include "stv/gsp/scene.hpp"
#include "stv/gsp/turret_packs.inc"
#include "stv/gsp/variants.hpp"

#include <algorithm>
#include <cstdlib>

namespace stv::gsp {
namespace {

constexpr u32 kObjLst = 0x01000040u;
constexpr u32 kWorldTL = 0x01000280u;
constexpr u32 kGameState = 0x010865a0u;
constexpr u32 kEndOn = 0x010dd7d0u;
constexpr u32 kBossOn = 0x010de430u;
constexpr u32 kWaveWord = 0x010eb600u;
constexpr u32 kCircuitWord = 0x010eb610u;
constexpr u32 kRealWaveWord = 0x010eb630u;
constexpr u32 kRbFlg = 0x010f31e0u;
constexpr u32 kFaceOn = 0x010f31f0u;
constexpr u32 kCobFlg = 0x010f49f0u;
constexpr u32 kSoundLatch = 0x01e00000u;
constexpr u32 OXVEL = 0x20u, OYVEL = 0x40u, OXPOS = 0x70u, OYPOS = 0x90u, OFLAGS = 0xb0u, OSIZEX = 0xf0u, OSIZEY = 0x100u, OID = 0x150u;

// Verified Williams SOUNDS.ASM command bytes (MC6809E sound board)
constexpr u8 kSfxClang    = 0x9Au; // TING2: metallic deploy/ricochet
constexpr u8 kSfxSmallExp = 0xC2u; // EXP1: mortar / rail / heavy blast
constexpr u8 kSfxBigExp   = 0xC0u; // EXP3: Ultra deploy / turret finale detonation
constexpr u8 kSfxJackpot  = 0x81u; // GIFT: cash turret / Jackpot Fortress payout
constexpr u8 kSfxZap      = 0xCFu; // SHKSND: Tesla / Spark / Obelisk electric arc

inline u16 rw16(Machine& m, u32 a) { return u16(rfield(m, a, 16)); }
inline u8 rb8(Machine& m, u32 a) {
    const u16 w = rw16(m, a & ~15u);
    return u8((a & 8u) ? (w >> 8) : (w & 0xffu));
}
inline bool valid_obj_addr(u32 o) {
    return o >= object_pool_base && o < object_pool_base + object_slots * object_stride &&
           ((o - object_pool_base) % object_stride) == 0u;
}
inline s32 obj_cx(Machine& m, u32 o) { return s16(rw16(m, o + OXPOS)) + s32(rw16(m, o + OSIZEX)) / 2; }
inline s32 obj_cy(Machine& m, u32 o) { return s16(rw16(m, o + OYPOS)) + s32(rw16(m, o + OSIZEY)) / 2; }

inline void play_turret_sfx(Machine& m, u8 cmd, u32 min_gap = 4) {
    if (!m.on_sound_write) return;
    const u32 fn = u32(m.frame_number);
    if (fn >= m.turrets.last_sfx_frame && fn - m.turrets.last_sfx_frame < min_gap) return;
    m.turrets.last_sfx_frame = fn;
    m.on_sound_write(kSoundLatch, u16(0xfd00u | cmd));   // strobe low: the board latches on this edge
    m.on_sound_write(kSoundLatch, u16(0xff00u | cmd));
}

inline u32 next_rng(TurretState& st) {
    u32 x = st.rng_state ? st.rng_state : 0x54555254u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    st.rng_state = x;
    return x;
}

inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

inline s32 sin_q15(int deg) {
    deg %= 360;
    if (deg < 0) deg += 360;
    if (deg <= 90) return kSinQ15[deg];
    if (deg <= 180) return kSinQ15[180 - deg];
    if (deg <= 270) return -kSinQ15[deg - 180];
    return -kSinQ15[360 - deg];
}
inline s32 cos_q15(int deg) { return sin_q15(deg + 90); }

int iatan2_deg(s32 dy, s32 dx) {
    if (dx == 0 && dy == 0) return 0;
    const s32 ax = std::abs(dx), ay = std::abs(dy);
    int deg = 0;
    if (ax >= ay) {
        const s64 t = (s64(ay) << 12) / std::max<s32>(1, ax);
        const s64 inv = (1 << 12) - t;
        deg = int((45 * t + ((14 * t * inv) >> 12)) >> 12);
    } else {
        const s64 t = (s64(ax) << 12) / std::max<s32>(1, ay);
        const s64 inv = (1 << 12) - t;
        deg = 90 - int((45 * t + ((14 * t * inv) >> 12)) >> 12);
    }
    if (dx < 0 && dy >= 0) deg = 180 - deg;
    else if (dx < 0 && dy < 0) deg = 180 + deg;
    else if (dx >= 0 && dy < 0) deg = 360 - deg;
    return (deg % 360 + 360) % 360;
}

bool turrets_combat_active(Machine& m) {
    if (!m.enhanced || !m.variant_mode) return false;
    const u16 gs = rw16(m, kGameState);
    return gs == 0x0010u || gs == 0x0018u;
}

void arena_world_bounds(Machine& m, s32& x0, s32& y0, s32& x1, s32& y1) {
    const u32 tl = rlong(m, kWorldTL);
    const s32 tlx = s16(tl & 0xffffu);
    const s32 tly = s16((tl >> 16) & 0xffffu);
    x0 = tlx + 56;
    x1 = tlx + (enhanced_scene(m) ? 480 : 344);
    y0 = tly + 52;
    y1 = tly + 216;
}

bool queue_spawn(Machine& m, VariantSpawnKind kind, u16 variant, int owner,
                 s32 x, s32 y, u16 age = 1, s32 vx = 0, s32 vy = 0, u8 flags = 0) {
    auto& s = m.variants;
    if (s.spawn_count >= s.spawn.size()) return false;
    s.spawn[s.spawn_count++] = {u8(kind), u8(owner + 1), flags, 0, variant, age, x, y, vx, vy};
    return true;
}

void spawn_fx(TurretState& st, u8 kind, u8 bank, u8 accent_slot, s16 lx, s16 ly, u8 max_ticks) {
    for (auto& f : st.fx) {
        if (!f.active) {
            f = {};
            f.active = 1; f.kind = kind; f.bank = bank; f.accent_slot = accent_slot;
            f.tick = 0; f.max_ticks = max_ticks; f.x = lx; f.y = ly;
            return;
        }
    }
}

void spawn_beam(TurretState& st, u8 kind, u8 bank, u8 accent_slot,
                s16 x0, s16 y0, s16 x1, s16 y1, u8 life, u8 width = 2) {
    for (auto& b : st.beams) {
        if (!b.active) {
            b = {};
            b.active = 1; b.kind = kind; b.bank = bank; b.accent_slot = accent_slot;
            b.life = life; b.max_life = life; b.width = width;
            b.x0 = x0; b.y0 = y0; b.x1 = x1; b.y1 = y1;
            return;
        }
    }
}

bool boss_type(unsigned type) { return type == 0x0a || type == 0x18 || type == 0x19; }

int enemy_weight(unsigned type) {
    if (boss_type(type)) return 3;
    if (type == 0x0e || type == 0x11 || type == 0x10 || type == 0x06 || type == 0x0b) return 2;
    if (type == 0x12 || type == 0x04 || type == 0x09 || type == 0x08) return 1;
    return 0;
}

struct TargetInfo {
    s32 x{}, y{};
    s32 lead_x{}, lead_y{};
};

bool boss_dying_or_wait(Machine& m, unsigned type) {
    if (!boss_type(type)) return false;
    if (rb8(m, kEndOn) != 0) return true;
    const bool face_on = rw16(m, kFaceOn) != 0;
    const u16 rbflg = rw16(m, kRbFlg);
    if (face_on && (rbflg == 1u || rbflg == 3u) && type == 0x19u) return true;
    const bool boss_on = rb8(m, kBossOn) != 0;
    if (boss_on && rw16(m, kCircuitWord) == 2u && rw16(m, kRealWaveWord) == 7u && rw16(m, kCobFlg) != 0u) return true;
    return false;
}

bool valid_turret_target(Machine& m, u32 n, s32 tlx, s32 tly, unsigned& out_type, s32& out_ex, s32& out_ey) {
    const u16 fl = rw16(m, n + OFLAGS);
    if (!(fl & 0x8000u) || (fl & 0x0900u)) return false; // must be M_INUSE, collidable, and visible (not M_NOCOLL/M_NODIS)
    const u16 id = rw16(m, n + OID);
    const bool is_chaser = (id == 0x0b00u);
    const bool is_neut_tank = (id == 0x0e00u);
    const bool is_enemy_cls = ((id & 0xe000u) == 0x8000u);
    if (!is_chaser && !is_neut_tank && !is_enemy_cls) return false;
    const unsigned type = is_chaser ? 0x0bu : is_neut_tank ? 0x0eu : ((id >> 8) & 0x1fu);
    if (type == 0x15u || type == 0x16u || type == 0x05u) return false;
    if (type == 0x0au && (id & 0xffu) == 0x40u) return false; // Cobra flame shot
    if (!is_chaser && boss_dying_or_wait(m, type)) return false;
    const s32 ex = obj_cx(m, n), ey = obj_cy(m, n);
    if (ex < tlx - 32 || ex > tlx + 568 || ey < tly - 32 || ey > tly + 288) return false;
    out_type = type;
    out_ex = ex;
    out_ey = ey;
    return true;
}

struct TurretEnemySnap {
    struct Entry {
        u32 node;
        s32 ex, ey;
        s32 lead_x, lead_y;
        int weight;
    };
    Entry items[object_slots];
    int count = 0;
};

void build_enemy_snapshot(Machine& m, s32 tlx, s32 tly, TurretEnemySnap& snap) {
    snap.count = 0;
    for (u32 n = rlong(m, kObjLst), guard = 0; n && guard < object_slots; n = rlong(m, n), ++guard) {
        if (!valid_obj_addr(n)) break;
        unsigned type = 0;
        s32 ex = 0, ey = 0;
        if (!valid_turret_target(m, n, tlx, tly, type, ex, ey)) continue;
        const s32 vx = clampi(s32(rlong(m, n + OXVEL)) >> 14, -18, 18);
        const s32 vy = clampi(s32(rlong(m, n + OYVEL)) >> 14, -18, 18);
        snap.items[snap.count++] = {n, ex, ey, ex + vx, ey + vy, enemy_weight(type)};
    }
}

bool find_target_from_snap(Machine& m, const TurretEnemySnap& snap, s32 ox, s32 oy, bool prefer_heavy, TargetInfo& out) {
    bool found = false;
    int best_w = -1;
    s64 best_d = 540LL * 540LL;
    for (int i = 0; i < snap.count; ++i) {
        const auto& e = snap.items[i];
        const u16 fl = rw16(m, e.node + OFLAGS);
        if (!(fl & 0x8000u) || (fl & 0x0900u)) continue;
        const s32 dx = e.ex - ox, dy = e.ey - oy;
        const s64 d = s64(dx) * dx + s64(dy) * dy;
        const int wt = prefer_heavy ? e.weight : 0;
        if (wt > best_w || (wt == best_w && d < best_d)) {
            best_w = wt; best_d = d;
            out.x = e.ex; out.y = e.ey;
            out.lead_x = e.lead_x;
            out.lead_y = e.lead_y;
            found = true;
        }
    }
    return found;
}

int find_chain_targets_from_snap(Machine& m, const TurretEnemySnap& snap, s32 start_x, s32 start_y, int max_n, s32* out_x, s32* out_y) {
    struct Cand { s32 x, y; bool used; };
    Cand cands[64];
    int n_cands = 0;
    for (int i = 0; i < snap.count && n_cands < 56; ++i) {
        const auto& e = snap.items[i];
        const u16 fl = rw16(m, e.node + OFLAGS);
        if (!(fl & 0x8000u) || (fl & 0x0900u)) continue;
        cands[n_cands++] = {e.ex, e.ey, false};
    }
    int count = 0;
    s32 cx = start_x, cy = start_y;
    for (int step = 0; step < max_n; ++step) {
        int best = -1;
        s64 best_d = (step == 0 ? 360LL * 360LL : 160LL * 160LL);
        for (int i = 0; i < n_cands; ++i) {
            if (cands[i].used) continue;
            const s32 dx = cands[i].x - cx, dy = cands[i].y - cy;
            const s64 d = s64(dx) * dx + s64(dy) * dy;
            if (d < best_d) { best_d = d; best = i; }
        }
        if (best < 0) break;
        cands[best].used = true;
        cx = cands[best].x; cy = cands[best].y;
        out_x[count] = cx; out_y[count] = cy;
        ++count;
    }
    return count;
}

// Find nearest (or heaviest) live enemy with velocity leading in retail OBJLST.
bool find_target(Machine& m, s32 ox, s32 oy, bool prefer_heavy, TargetInfo& out) {
    const u32 tl = rlong(m, kWorldTL);
    const s32 tlx = s16(tl & 0xffffu), tly = s16((tl >> 16) & 0xffffu);
    bool found = false;
    int best_w = -1;
    s64 best_d = 540LL * 540LL;
    for (u32 n = rlong(m, kObjLst), guard = 0; n && guard < object_slots; n = rlong(m, n), ++guard) {
        if (!valid_obj_addr(n)) break;
        unsigned type = 0;
        s32 ex = 0, ey = 0;
        if (!valid_turret_target(m, n, tlx, tly, type, ex, ey)) continue;
        const s32 dx = ex - ox, dy = ey - oy;
        const s64 d = s64(dx) * dx + s64(dy) * dy;
        const int wt = prefer_heavy ? enemy_weight(type) : 0;
        if (wt > best_w || (wt == best_w && d < best_d)) {
            best_w = wt; best_d = d;
            out.x = ex; out.y = ey;
            // Lead moving enemies by ~6 frames (clamped so we never overshoot wildly)
            const s32 vx = clampi(s32(rlong(m, n + OXVEL)) >> 14, -18, 18);
            const s32 vy = clampi(s32(rlong(m, n + OYVEL)) >> 14, -18, 18);
            out.lead_x = ex + vx;
            out.lead_y = ey + vy;
            found = true;
        }
    }
    return found;
}

// Collect up to `max_n` distinct live enemies in nearest-neighbor chain order for real chain lightning!
int find_chain_targets(Machine& m, s32 start_x, s32 start_y, int max_n, s32* out_x, s32* out_y) {
    struct Cand { s32 x, y; bool used; };
    Cand cands[64];
    int n_cands = 0;
    const u32 tl = rlong(m, kWorldTL);
    const s32 tlx = s16(tl & 0xffffu), tly = s16((tl >> 16) & 0xffffu);
    for (u32 n = rlong(m, kObjLst), guard = 0; n && guard < object_slots && n_cands < 56; n = rlong(m, n), ++guard) {
        if (!valid_obj_addr(n)) break;
        unsigned type = 0;
        s32 ex = 0, ey = 0;
        if (!valid_turret_target(m, n, tlx, tly, type, ex, ey)) continue;
        cands[n_cands++] = {ex, ey, false};
    }
    int count = 0;
    s32 cx = start_x, cy = start_y;
    for (int step = 0; step < max_n; ++step) {
        int best = -1;
        s64 best_d = (step == 0 ? 360LL * 360LL : 160LL * 160LL);
        for (int i = 0; i < n_cands; ++i) {
            if (cands[i].used) continue;
            const s32 dx = cands[i].x - cx, dy = cands[i].y - cy;
            const s64 d = s64(dx) * dx + s64(dy) * dy;
            if (d < best_d) { best_d = d; best = i; }
        }
        if (best < 0) break;
        cands[best].used = true;
        cx = cands[best].x; cy = cands[best].y;
        out_x[count] = cx; out_y[count] = cy;
        ++count;
    }
    return count;
}

void damage_razors_on_beam(Machine& m, int owner, s32 x0, s32 y0, s32 x1, s32 y1, int dmg) {
    const s64 vx = x1 - x0, vy = y1 - y0;
    const s64 len2 = vx * vx + vy * vy;
    if (len2 <= 0) return;
    for (u32 n = rlong(m, kObjLst), guard = 0; n && guard < object_slots; n = rlong(m, n), ++guard) {
        if (!valid_obj_addr(n)) break;
        if (rw16(m, n + OID) != 0x0b00u) continue;
        const u16 fl = rw16(m, n + OFLAGS);
        if (!(fl & 0x8000u) || (fl & 0x0900u)) continue;
        const s32 ex = obj_cx(m, n), ey = obj_cy(m, n);
        const s64 px = ex - x0, py = ey - y0;
        const s64 dot = px * vx + py * vy;
        if (dot < 0 || dot > len2) continue;
        const s64 cross = std::abs(px * vy - py * vx);
        if (cross * cross <= 256LL * len2)
            enhanced_chaser_damage_obj(m, n, dmg, unsigned(owner & 1));
    }
}

void fire_pellet(Machine& m, const TurretActor& t, s32 mx, s32 my, int deg, int fspeed, u16 life, u8 flags = kVarShot) {
    const s32 spd16 = s32(fspeed) * 16384;
    const s32 vx = s32(s64(cos_q15(deg)) * spd16 / 32767);
    const s32 vy = s32(s64(sin_q15(deg)) * spd16 / 32767);
    queue_spawn(m, VariantSpawnKind::Fragment, t.variant, t.owner, mx, my, life, vx, vy, flags);
}

void fire_ring_blasts(Machine& m, const TurretActor& t, s32 cx, s32 cy, int count, int radius) {
    if (count <= 1) {
        queue_spawn(m, VariantSpawnKind::Blast, t.variant, t.owner, cx, cy, 1, 0, 0, kVarSecondary);
        return;
    }
    for (int i = 0; i < count; ++i) {
        const int a = (i * 360 / count + int(t.phase * 23)) % 360;
        const s32 bx = cx + s32(cos_q15(a) * radius / 32767);
        const s32 by = cy + s32(sin_q15(a) * radius / 32767);
        queue_spawn(m, VariantSpawnKind::Blast, t.variant, t.owner, bx, by, 1, 0, 0, kVarSecondary);
    }
}

void fire_chain_lightning(Machine& m, TurretState& st, const TurretActor& t, int max_hops, u8 width, bool blast_each,
                          const TurretEnemySnap* snap = nullptr) {
    const auto& vis = turret_pack::kTurretVisual[t.type];
    const u32 tl = rlong(m, kWorldTL);
    const s32 tlx = s16(tl & 0xffffu), tly = s16((tl >> 16) & 0xffffu);
    s32 hx[6], hy[6];
    const int hops = snap ? find_chain_targets_from_snap(m, *snap, t.wx, t.wy, std::min(max_hops, 6), hx, hy)
                          : find_chain_targets(m, t.wx, t.wy, std::min(max_hops, 6), hx, hy);
    if (hops <= 0) return;
    s32 px = t.wx, py = t.wy - 4;
    for (int i = 0; i < hops; ++i) {
        spawn_beam(st, 1, vis.pal_bank, vis.accent_slot,
                   s16(px - tlx), s16(py - tly), s16(hx[i] - tlx), s16(hy[i] - tly), 10, width);
        damage_razors_on_beam(m, t.owner, px, py, hx[i], hy[i], 2 + t.tier);
        if (blast_each || i == 0)
            queue_spawn(m, VariantSpawnKind::Blast, t.variant, t.owner, hx[i], hy[i], 1, 0, 0, kVarSecondary);
        px = hx[i]; py = hy[i];
    }
    play_turret_sfx(m, kSfxZap, 6);
}

void fire_turret_volley(Machine& m, TurretState& st, TurretActor& t, bool has_target, const TargetInfo& tgt,
                        const TurretEnemySnap* snap = nullptr) {
    const auto& vis = turret_pack::kTurretVisual[t.type];
    const u32 tl = rlong(m, kWorldTL);
    const s32 tlx = s16(tl & 0xffffu), tly = s16((tl >> 16) & 0xffffu);
    const int ang = int(t.angle_deg);
    const s32 muzzle_dist = (t.tier == 4) ? 13 : 10;
    const s32 mx = t.wx + s32(cos_q15(ang) * muzzle_dist / 32767);
    const s32 my = t.wy + s32(sin_q15(ang) * muzzle_dist * 84 / (32767 * 100)) - 2;
    const s16 lmx = s16(mx - tlx), lmy = s16(my - tly);

    t.recoil = 8;
    ++t.phase;
    spawn_fx(st, 1, vis.pal_bank, vis.accent_slot, lmx, lmy, 6);

    const VariantRecipe& r = variant_recipe(Variant(t.variant));
    const u16 flife = r.emit.flife ? r.emit.flife : 24;
    const int fspd = r.emit.fspeed ? r.emit.fspeed : 26;

    switch (t.type) {
    case 0: // Auto Sentry — crisp high-speed alternating twin-barrel stream
        fire_pellet(m, t, mx, my, ang + ((t.phase & 1) ? 3 : -3), fspd, flife);
        break;
    case 1: // Twin Pea-Shooter — 3-way spread fan
        for (int i = -1; i <= 1; ++i) fire_pellet(m, t, mx, my, ang + i * 14, fspd, flife);
        break;
    case 2: // Ricochet Post — twin bouncing cyan bolts
        fire_pellet(m, t, mx, my, ang - 7, fspd, flife);
        fire_pellet(m, t, mx, my, ang + 7, fspd, flife);
        break;
    case 3: // Flak Tripod — 5-pellet buckshot blast + muzzle shock
        for (int i = -2; i <= 2; ++i)
            fire_pellet(m, t, mx, my, ang + i * 9 + int((next_rng(st) % 5) - 2), fspd - (std::abs(i) * 2), flife);
        queue_spawn(m, VariantSpawnKind::Blast, t.variant, t.owner, mx, my, 1, 0, 0, kVarSecondary);
        break;
    case 4: // Spark Pillar — piercing electric darts + 2-hop chain lightning!
        fire_pellet(m, t, mx, my, ang - 6, fspd, flife);
        fire_pellet(m, t, mx, my, ang + 6, fspd, flife);
        if (has_target) fire_chain_lightning(m, st, t, 2, 1, false, snap);
        break;
    case 5: // Cash Dispenser — twin golden slugs + periodic Smash TV cash payout + jackpot chime!
        fire_pellet(m, t, mx, my, ang - 5, fspd, flife);
        fire_pellet(m, t, mx, my, ang + 5, fspd, flife);
        if ((t.phase % 5) == 0 && has_target) {
            queue_spawn(m, VariantSpawnKind::Cash, t.variant, t.owner, tgt.x, tgt.y);
            play_turret_sfx(m, kSfxJackpot, 10);
        }
        break;
    case 6: // Flame Grill — 4-way flamethrower cone + burning floor napalm patch
        for (int i = 0; i < 4; ++i)
            fire_pellet(m, t, mx, my, ang - 18 + i * 12, fspd, flife);
        if (has_target && (t.phase & 1) == 0)
            queue_spawn(m, VariantSpawnKind::Patch, t.variant, t.owner, tgt.x, tgt.y, 44, 0, 0, kVarSecondary);
        break;
    case 7: // Cryo Beacon — 4-way freezing ice shards + periodic chill blast
        for (int i = 0; i < 4; ++i)
            fire_pellet(m, t, mx, my, ang - 18 + i * 12, fspd, flife);
        if (has_target && (t.phase % 3) == 0)
            queue_spawn(m, VariantSpawnKind::Blast, t.variant, t.owner, tgt.x, tgt.y, 1, 0, 0, kVarSecondary);
        break;
    case 8: // Acid Sprayer — toxic spread + sizzling floor acid pool
        for (int i = 0; i < 4; ++i)
            fire_pellet(m, t, mx, my, ang - 15 + i * 10, fspd, flife);
        if (has_target)
            queue_spawn(m, VariantSpawnKind::Patch, t.variant, t.owner, tgt.x, tgt.y, 52, 0, 0, kVarSecondary);
        break;
    case 9: // Saw Mill — twin high-speed piercing razor disks
        fire_pellet(m, t, mx, my, ang - 5, fspd, flife);
        fire_pellet(m, t, mx, my, ang + 5, fspd, flife);
        break;
    case 10: // Bunker Mortar — artillery barrage right onto target cluster!
        if (has_target) {
            fire_ring_blasts(m, t, tgt.x, tgt.y, 3, 14);
            for (int i = 0; i < 4; ++i) fire_pellet(m, t, tgt.x, tgt.y, i * 90 + int(t.phase * 19), 22, 14, kVarSecondary);
            queue_spawn(m, VariantSpawnKind::Shake, t.variant, t.owner, tgt.x, tgt.y, 2);
            play_turret_sfx(m, kSfxSmallExp, 8);
        }
        break;
    case 11: { // Sniper Perch — hyper-piercing rail slug + blazing full-room laser beam!
        fire_pellet(m, t, mx, my, ang, fspd, flife);
        fire_pellet(m, t, mx, my, ang, fspd - 4, flife);
        const s32 ex = t.wx + s32(cos_q15(ang) * 380 / 32767);
        const s32 ey = t.wy + s32(sin_q15(ang) * 380 / 32767);
        spawn_beam(st, 0, vis.pal_bank, vis.accent_slot, lmx, lmy, s16(ex - tlx), s16(ey - tly), 9, 2);
        damage_razors_on_beam(m, t.owner, mx, my, ex, ey, 4);
        play_turret_sfx(m, kSfxSmallExp, 8);
        break;
    }
    case 12: // Seeker Pod — twin homing micro-missiles!
        fire_pellet(m, t, mx, my, ang - 22, fspd, flife);
        fire_pellet(m, t, mx, my, ang + 22, fspd, flife);
        break;
    case 13: // Pinwheel Gun — continuous 4-way spinning sprinkler!
        for (int arm = 0; arm < 4; ++arm) {
            const int a = (ang + arm * 90) % 360;
            const s32 ax = t.wx + s32(cos_q15(a) * 9 / 32767);
            const s32 ay = t.wy + s32(sin_q15(a) * 8 / 32767) - 2;
            fire_pellet(m, t, ax, ay, a, fspd, flife);
        }
        break;
    case 14: // Vulcan Tripod — 6-barrel Gatling storm (3-shot jitter burst every 6 frames!)
        for (int i = -1; i <= 1; ++i)
            fire_pellet(m, t, mx, my, ang + i * 7 + int((next_rng(st) % 7) - 3), fspd, flife);
        break;
    case 15: // Tesla Spire — REAL 4-hop chain lightning across the room + electric darts!
        for (int i = -1; i <= 1; ++i)
            fire_pellet(m, t, mx, my, ang + i * 16, fspd, flife);
        if (has_target) fire_chain_lightning(m, st, t, 4, 2, true, snap);
        break;
    case 16: // Cluster Howitzer — 5-blast cluster ring + 6 shrapnel shards!
        if (has_target) {
            fire_ring_blasts(m, t, tgt.x, tgt.y, 5, 20);
            for (int i = 0; i < 6; ++i) fire_pellet(m, t, tgt.x, tgt.y, i * 60 + int(t.phase * 13), 24, 16, kVarSecondary);
            queue_spawn(m, VariantSpawnKind::Shake, t.variant, t.owner, tgt.x, tgt.y, 3);
            play_turret_sfx(m, kSfxSmallExp, 8);
        }
        break;
    case 17: // Inferno Kiln — expanding firestorm ring + molten patches!
        fire_ring_blasts(m, t, t.wx, t.wy, 4, 24);
        for (int i = 0; i < 8; ++i)
            fire_pellet(m, t, t.wx, t.wy, i * 45 + int(t.phase * 17), fspd, flife);
        if (has_target)
            queue_spawn(m, VariantSpawnKind::Patch, t.variant, t.owner, tgt.x, tgt.y, 56, 0, 0, kVarSecondary);
        break;
    case 18: // Rail Twin — twin parallel full-room piercing laser beams!
        for (int side : {-1, 1}) {
            const s32 px = -sin_q15(ang) * (side * 4) / 32767;
            const s32 py = cos_q15(ang) * (side * 4) / 32767;
            fire_pellet(m, t, mx + px, my + py, ang, fspd, flife);
            const s32 ex = mx + px + s32(cos_q15(ang) * 420 / 32767);
            const s32 ey = my + py + s32(sin_q15(ang) * 420 / 32767);
            spawn_beam(st, 0, vis.pal_bank, vis.accent_slot, s16(mx + px - tlx), s16(my + py - tly),
                       s16(ex - tlx), s16(ey - tly), 9, 2);
            damage_razors_on_beam(m, t.owner, mx + px, my + py, ex, ey, 3);
        }
        if (has_target) queue_spawn(m, VariantSpawnKind::Blast, t.variant, t.owner, tgt.x, tgt.y, 1, 0, 0, kVarSecondary);
        play_turret_sfx(m, kSfxZap, 8);
        break;
    case 19: // Shredder Mill — 4-way bouncing piercing buzzsaw cyclone!
        for (int arm = 0; arm < 4; ++arm) {
            const int a = (ang + arm * 90) % 360;
            fire_pellet(m, t, t.wx, t.wy, a, fspd, flife);
        }
        break;
    case 20: // SAM Battery — triple homing rocket salvo + target blast!
        for (int i = -1; i <= 1; ++i)
            fire_pellet(m, t, mx, my, ang + i * 24, fspd, flife);
        if (has_target && (t.phase & 1) == 0) {
            fire_ring_blasts(m, t, tgt.x, tgt.y, 2, 14);
            play_turret_sfx(m, kSfxSmallExp, 10);
        }
        break;

    // =================== TIER 4 ULTRA: INSANELY AWESOME OVER-THE-TOP SHOWSTOPPERS! ===================
    case 21: { // DOOMSDAY OBELISK — twin orbital laser beams + 5-HOP CHAIN LIGHTNING + radial shockwaves!
        for (int side : {-1, 1}) {
            const s32 px = -sin_q15(ang) * (side * 5) / 32767;
            const s32 py = cos_q15(ang) * (side * 5) / 32767;
            fire_pellet(m, t, mx + px, my + py, ang, fspd, flife);
            fire_pellet(m, t, mx + px, my + py, ang + side * 8, fspd - 4, flife);
            const s32 ex = mx + px + s32(cos_q15(ang) * 440 / 32767);
            const s32 ey = my + py + s32(sin_q15(ang) * 440 / 32767);
            spawn_beam(st, 0, vis.pal_bank, vis.accent_slot, s16(mx + px - tlx), s16(my + py - tly),
                       s16(ex - tlx), s16(ey - tly), 10, 3);
            damage_razors_on_beam(m, t.owner, mx + px, my + py, ex, ey, 5);
        }
        if (has_target) {
            fire_chain_lightning(m, st, t, 5, 2, true, snap);
            if ((t.phase % 2) == 0) {
                fire_ring_blasts(m, t, tgt.x, tgt.y, 4, 22);
                queue_spawn(m, VariantSpawnKind::Shake, t.variant, t.owner, tgt.x, tgt.y, 4);
            }
        }
        break;
    }
    case 22: { // APOCALYPSE VULCAN — 6-barrel explosive fire Gatling hurricane + twin homing rocket pods + carpet blasts!
        for (int i = -2; i <= 2; ++i)
            fire_pellet(m, t, mx, my, ang + i * 7 + int((next_rng(st) % 7) - 3), fspd, flife);
        if ((t.phase % 3) == 0) {
            fire_pellet(m, t, t.wx, t.wy, ang - 42, 26, 30);
            fire_pellet(m, t, t.wx, t.wy, ang + 42, 26, 30);
            if (has_target) {
                fire_ring_blasts(m, t, tgt.x, tgt.y, 3, 18);
                queue_spawn(m, VariantSpawnKind::Patch, t.variant, t.owner, tgt.x, tgt.y, 44, 0, 0, kVarSecondary);
                queue_spawn(m, VariantSpawnKind::Shake, t.variant, t.owner, tgt.x, tgt.y, 3);
                play_turret_sfx(m, kSfxSmallExp, 8);
            }
        }
        break;
    }
    case 23: { // SOLAR FLARE PRISM — FOUR simultaneous 360° full-room solar beams + supernova blast rings!
        for (int arm = 0; arm < 4; ++arm) {
            const int a = (ang + arm * 90) % 360;
            const s32 ax = t.wx + s32(cos_q15(a) * 12 / 32767);
            const s32 ay = t.wy + s32(sin_q15(a) * 10 / 32767) - 2;
            fire_pellet(m, t, ax, ay, a, fspd, flife);
            const s32 ex = ax + s32(cos_q15(a) * 420 / 32767);
            const s32 ey = ay + s32(sin_q15(a) * 420 / 32767);
            spawn_beam(st, 2, vis.pal_bank, vis.accent_slot, s16(ax - tlx), s16(ay - tly),
                       s16(ex - tlx), s16(ey - tly), 8, 3);
            damage_razors_on_beam(m, t.owner, ax, ay, ex, ey, 4);
        }
        if ((t.phase % 3) == 0) {
            fire_ring_blasts(m, t, t.wx, t.wy, 5, 28);
            if (has_target) queue_spawn(m, VariantSpawnKind::Patch, t.variant, t.owner, tgt.x, tgt.y, 52, 0, 0, kVarSecondary);
            queue_spawn(m, VariantSpawnKind::Shake, t.variant, t.owner, t.wx, t.wy, 4);
            play_turret_sfx(m, kSfxSmallExp, 10);
        }
        break;
    }
    case 24: { // JACKPOT FORTRESS — 5-way piercing gold cannon + homing missiles + blast rings + CASH FOUNTAIN!
        for (int i = -2; i <= 2; ++i)
            fire_pellet(m, t, mx, my, ang + i * 10, fspd, flife);
        if ((t.phase % 2) == 0 && has_target) {
            fire_ring_blasts(m, t, tgt.x, tgt.y, 3, 18);
            queue_spawn(m, VariantSpawnKind::Shake, t.variant, t.owner, tgt.x, tgt.y, 3);
        }
        if ((t.phase % 3) == 0) {
            const s32 cx = has_target ? tgt.x : (t.wx + int((next_rng(st) % 60) - 30));
            const s32 cy = has_target ? tgt.y : (t.wy + int((next_rng(st) % 40) - 20));
            queue_spawn(m, VariantSpawnKind::Cash, t.variant, t.owner, cx, cy);
            play_turret_sfx(m, kSfxJackpot, 10);
        }
        break;
    }
    default: break;
    }
}

void retire_turret(Machine& m, TurretState& st, TurretActor& t) {
    const auto& vis = turret_pack::kTurretVisual[t.type];
    const u32 tl = rlong(m, kWorldTL);
    const s32 tlx = s16(tl & 0xffffu), tly = s16((tl >> 16) & 0xffffu);
    spawn_fx(st, 2, vis.pal_bank, vis.accent_slot, s16(t.wx - tlx), s16(t.wy - tly), 14);
    const int blasts = (t.tier == 4) ? 8 : (t.tier == 3 ? 4 : (t.tier == 2 ? 2 : 1));
    fire_ring_blasts(m, t, t.wx, t.wy, blasts, t.tier == 4 ? 28 : 16);
    if (t.tier >= 3) {
        queue_spawn(m, VariantSpawnKind::Shake, t.variant, t.owner, t.wx, t.wy, t.tier == 4 ? 8 : 4);
        play_turret_sfx(m, kSfxBigExp, 2);
    } else {
        play_turret_sfx(m, kSfxSmallExp, 4);
    }
    t.active = 0;
}

inline bool is_hud_pixel(const Machine& m, std::size_t off) {
    if (m.presentation_frame.empty()) return false;
    return (m.presentation_frame[off] >> 12) == Machine::overlay_ink;
}

// Match the footprint used by the lighting casters (7.5 / 9 pixels below
// the pivot). Deployment lifts the artwork, never the ground contact.
int foot_y(const TurretActor& t) { return t.wy + (t.tier == 4 ? 9 : 7); }

struct TurretLayer {
    s32 depth;
    u16 tag;
};
constexpr TurretLayer floor_layer{Machine::kDepthBackground, 0};
constexpr TurretLayer effect_layer{Machine::kDepthHud, Machine::static_foreground_tag};

void put_solid(Machine& m, std::size_t off, u16 pen, TurretLayer layer) {
    if (is_hud_pixel(m, off)) return;
    const u16 pv = u16(pen | (u16(Machine::world_ink) << 12));
    if (layer.tag != Machine::static_foreground_tag && !m.presentation_depth.empty()) {
        auto& depth = m.presentation_depth[off];
        if (depth > layer.depth) {
            // A gliding sprite can uncover the stationary turret between frames.
            // Keep its visible pixels, tag and depth intact.
            if (!m.presentation_back.empty() && !m.presentation_tag.empty() &&
                m.presentation_tag[off] && m.presentation_tag[off] <= object_slots)
                m.presentation_back[off] = pv;
            return;
        }
        depth = layer.depth;
    }
    m.frame[off] = pen;
    if (!m.presentation_frame.empty()) m.presentation_frame[off] = pv;
    if (!m.presentation_without_blobs.empty()) m.presentation_without_blobs[off] = pv;
    if (!m.presentation_tag.empty()) m.presentation_tag[off] = layer.tag;
    if (!m.presentation_back.empty()) m.presentation_back[off] = pv;
}

// shadow_mode: 0 = normal (all pens solid), 1 = base (pen 1 is translucent floor shadow),
//              2 = shadow pass only (pen 1 only), 3 = solid pass only (skip pen 1).
void blit_rle_turret(Machine& m, const turret_pack::RleFrame& fr, int screen_x, int screen_y,
                     u8 pal_bank_idx, u8 accent_slot, int shadow_mode, TurretLayer layer) {
    if (fr.w == 0 || fr.h == 0) return;
    const u8* ptr = turret_pack::kRleBlob + fr.offset;
    const u8* end = ptr + fr.length;
    const u16 base_pen = u16(turret_pal_bank(pal_bank_idx) << 6);
    const bool has_pres = !m.presentation_frame.empty();

    int idx = 0;
    int sx_local = 0, sy_local = 0;
    const int w = int(fr.w);
    const int total = w * int(fr.h);
    while (ptr + 1 < end && idx < total) {
        int run = ptr[0];
        const u8 raw_pen = ptr[1];
        ptr += 2;
        if (raw_pen == 0) {
            idx += run;
            sx_local += run;
            if (sx_local >= w) {
                sy_local += sx_local / w;
                sx_local %= w;
            }
            continue;
        }
        const bool is_shadow = (shadow_mode == 1 || shadow_mode == 2) && raw_pen == 1;
        if ((shadow_mode == 2 && !is_shadow) || (shadow_mode == 3 && raw_pen == 1)) {
            idx += run;
            sx_local += run;
            if (sx_local >= w) {
                sy_local += sx_local / w;
                sx_local %= w;
            }
            continue;
        }
        const u8 mapped_pen = (raw_pen >= 16 && raw_pen < 22)
                                  ? u8(16 + accent_slot * 6 + (raw_pen - 16))
                                  : raw_pen;
        const u16 out_pen = u16(base_pen | mapped_pen);
        while (run-- > 0 && idx < total) {
            const int dx = screen_x + sx_local;
            const int dy = screen_y + sy_local;
            ++idx;
            if (++sx_local == w) { sx_local = 0; ++sy_local; }
            if (dx < VIS_MINX || dx >= int(m.vram_w) || dy < VIS_MINY || dy > VIS_MAXY) continue;
            const std::size_t off = std::size_t(dy) * m.vram_w + std::size_t(dx);
            if (is_shadow) {
                // Keep floor pen and darken cleanly via shadow bit 13 (DXR ignores it and casts 3D shadows).
                // Never stamp floor shadows over existing sprites, turrets, or Ultra floor auras.
                if (has_pres) {
                    if (m.presentation_frame[off] & 0x9000u) continue;   // figures and the front wall
                    m.presentation_frame[off] |= 0x2000u;
                } else {
                    m.frame[off] = out_pen;
                }
                continue;
            }
            put_solid(m, off, out_pen, layer);
        }
    }
}

void put_px(Machine& m, int x, int y, u16 pen, TurretLayer layer = effect_layer) {
    if (x < VIS_MINX || x >= int(m.vram_w) || y < VIS_MINY || y > VIS_MAXY) return;
    const std::size_t off = std::size_t(y) * m.vram_w + std::size_t(x);
    put_solid(m, off, pen, layer);
}

void draw_beam_line(Machine& m, int x0, int y0, int x1, int y1, u16 glow_pen, u16 outer_pen, u16 core_pen,
                    int width, u8 kind, u8 life, u8 max_life, u32 seed) {
    const int sx0 = x0, sy0 = y0, sx1 = x1, sy1 = y1;
    const bool jagged = (kind == 1);
    const bool solar = (kind == 2);
    const bool sight = (kind == 3);
    const bool rail = (kind == 0);
    // Smooth lifetime taper: full blazing core on discharge, slimming into a sharp afterimage.
    const int eff_w = (max_life > 2 && life <= max_life / 3) ? std::max(1, width - 1) : width;

    int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int step = 0;
    for (;;) {
        int ox = 0, oy = 0;
        if (jagged && step > 3) {
            const u32 h = (seed ^ u32(step * 2654435761u)) >> 24;
            ox = int(h % 5) - 2;
            oy = int((h >> 3) % 5) - 2;
        }
        const int px = x0 + ox, py = y0 + oy;
        if (!sight || (step & 3) != 3) {
            if (eff_w >= 3) {
                put_px(m, px - 2, py, glow_pen);
                put_px(m, px + 2, py, glow_pen);
                put_px(m, px, py - 2, glow_pen);
                put_px(m, px, py + 2, glow_pen);
                if (solar && (step & 1) == 0) {
                    put_px(m, px - 1, py - 1, glow_pen);
                    put_px(m, px + 1, py + 1, glow_pen);
                    put_px(m, px - 1, py + 1, glow_pen);
                    put_px(m, px + 1, py - 1, glow_pen);
                }
            }
            if (eff_w >= 2) {
                put_px(m, px - 1, py, outer_pen);
                put_px(m, px + 1, py, outer_pen);
                put_px(m, px, py - 1, outer_pen);
                put_px(m, px, py + 1, outer_pen);
            }
            // Dual-strand crackling secondary arc on lightning discharges
            if (jagged && step > 4 && (step & 1) == 0) {
                const u32 h2 = ((seed * 3u) ^ u32(step * 1597334677u)) >> 24;
                const int ox2 = int(h2 % 7) - 3;
                const int oy2 = int((h2 >> 3) % 7) - 3;
                put_px(m, x0 + ox2, y0 + oy2, outer_pen);
            }
            // Travelling plasma energy nodes along Rail & Solar beams
            if ((rail || solar) && eff_w >= 2 && step > 6 && ((step + int(life) * 6) % 16) == 0) {
                put_px(m, px - 2, py - 1, outer_pen);
                put_px(m, px + 2, py + 1, outer_pen);
                put_px(m, px - 1, py + 2, outer_pen);
                put_px(m, px + 1, py - 2, outer_pen);
                put_px(m, px - 1, py, core_pen);
                put_px(m, px + 1, py, core_pen);
            }
            put_px(m, px, py, core_pen);
        }
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
        if (++step > 640) break;
    }

    if (sight) {
        // Crisp target-lock crosshair diamond at the sniper sight endpoint
        put_px(m, sx1 - 2, sy1, outer_pen); put_px(m, sx1 + 2, sy1, outer_pen);
        put_px(m, sx1, sy1 - 2, outer_pen); put_px(m, sx1, sy1 + 2, outer_pen);
        put_px(m, sx1, sy1, core_pen);
    } else if (life >= max_life / 2) {
        // Hot star flares at muzzle and impact endpoints on combat beams & lightning hops
        const int r = (eff_w >= 3) ? 4 : 3;
        for (int k = -r; k <= r; ++k) {
            const u16 c = (std::abs(k) <= 1) ? core_pen : outer_pen;
            put_px(m, sx0 + k, sy0, c); put_px(m, sx0, sy0 + k, c);
            put_px(m, sx1 + k, sy1, c); put_px(m, sx1, sy1 + k, c);
        }
        if (eff_w >= 3) {
            put_px(m, sx0 - 2, sy0 - 2, glow_pen); put_px(m, sx0 + 2, sy0 + 2, glow_pen);
            put_px(m, sx0 - 2, sy0 + 2, glow_pen); put_px(m, sx0 + 2, sy0 - 2, glow_pen);
            put_px(m, sx1 - 2, sy1 - 2, glow_pen); put_px(m, sx1 + 2, sy1 + 2, glow_pen);
            put_px(m, sx1 - 2, sy1 + 2, glow_pen); put_px(m, sx1 + 2, sy1 - 2, glow_pen);
        }
    }
}

// The recipe's `time` is how long a turret fires in all: its charges are that time in shots, and only a shot spends one.
u16 turret_max_ammo(u16 time, u16 every) { return u16(clampi(int(time) / std::max(4, every ? int(every) : 14), 20, 560)); }

bool turret_palettes_need_install(const Machine& m) {
    if (!m.enhanced || m.pens.size() < 4096) return false;
    for (int b = 0; b < turret_pack::kPalBankCount; ++b) {
        const std::size_t base = std::size_t(turret_pal_bank(u8(b))) * 64u;
        if (m.pens[base + 2u] != turret_pack::kPalettes[b][2] ||
            m.pens[base + 3u] != turret_pack::kPalettes[b][3])
            return true;
    }
    return false;
}

} // namespace

void turrets_reset(Machine& m) {
    m.turrets = {};
}

void turrets_install_palettes(Machine& m) {
    if (!m.enhanced || m.pens.size() < 4096) return;
    for (int b = 0; b < turret_pack::kPalBankCount; ++b) {
        const std::size_t base = std::size_t(turret_pal_bank(u8(b))) * 64u;
        for (int p = 0; p < 64; ++p)
            m.pens[base + std::size_t(p)] = turret_pack::kPalettes[b][p];
    }
    ++m.palette_epoch;
}

void turrets_deploy(Machine& m, int player, u16 variant_id, s32 world_x, s32 world_y) {
    if (!m.enhanced || variant_id < kFirstTurretVariant || variant_id >= kFirstTurretVariant + kTurretTypeCount) return;
    auto& st = m.turrets;
    st.active_circuit = rw16(m, kCircuitWord);
    st.active_wave = rw16(m, kWaveWord);

    s32 x0, y0, x1, y1;
    arena_world_bounds(m, x0, y0, x1, y1);
    const s32 wx = clampi(world_x, x0, x1);
    const s32 wy = clampi(world_y, y0, y1);

    int slot = -1;
    u32 lowest_pct = 0xffffffffu;
    // At the live cap the turret with the fewest charges left is replaced.
    const int live_cap = std::clamp<int>(difficulty_tuning(m.difficulty).turrets, 1, TurretState::kMaxTurrets);
    for (int i = 0; i < live_cap; ++i) {
        if (!st.turrets[i].active) { slot = i; break; }
        const u32 pct = st.turrets[i].max_ammo
                            ? (u32(st.turrets[i].ammo) * 1000u / u32(st.turrets[i].max_ammo))
                            : u32(st.turrets[i].life);
        if (pct < lowest_pct) { lowest_pct = pct; slot = i; }
    }
    if (slot < 0) slot = 0;
    if (st.turrets[slot].active) retire_turret(m, st, st.turrets[slot]);

    const u8 type = u8(variant_id - kFirstTurretVariant);
    const VariantRecipe& r = variant_recipe(Variant(variant_id));
    const u8 tier = r.tier ? r.tier : 1;
    const u16 base_life = r.time ? r.time : 1200;
    const u16 life = u16(std::max<u32>(u32(base_life) * 2u, 3600u));
    const u16 max_ammo = turret_max_ammo(base_life, r.every);
    const auto& vis = turret_pack::kTurretVisual[type];

    auto& t = st.turrets[slot];
    t = {};
    t.active = 1;
    t.type = type;
    t.owner = u8(clampi(player, 0, 1));
    t.tier = tier;
    t.variant = variant_id;
    t.life = life;
    t.max_life = life;
    t.ammo = max_ammo;
    t.max_ammo = max_ammo;
    t.fire_cd = 10;
    t.deploy_tick = 12;
    t.wx = wx;
    t.wy = wy;

    TargetInfo tgt{};
    if (find_target(m, wx, wy, r.target == 13, tgt)) {
        t.angle_deg = u16(iatan2_deg(tgt.lead_y - wy, tgt.lead_x - wx));
        t.target_deg = t.angle_deg;
    }

    const u32 tl = rlong(m, kWorldTL);
    const s16 lx = s16(wx - s16(tl & 0xffffu));
    const s16 ly = s16(wy - s16((tl >> 16) & 0xffffu));
    spawn_fx(st, 0, vis.pal_bank, vis.accent_slot, lx, ly, 12);

    if (t.tier == 4) {
        queue_spawn(m, VariantSpawnKind::Shake, variant_id, t.owner, wx, wy, 7);
        fire_ring_blasts(m, t, wx, wy, 4, 24);
        play_turret_sfx(m, kSfxBigExp, 0);
    } else if (t.tier == 3) {
        play_turret_sfx(m, kSfxSmallExp, 0);
    } else {
        play_turret_sfx(m, kSfxClang, 0);
    }
}

void turrets_tick(Machine& m) {
    auto& st = m.turrets;
    if (st.empty()) return;

    if (!turrets_combat_active(m)) {
        turrets_reset(m);
        return;
    }

    const u16 circuit = rw16(m, kCircuitWord);
    const u16 wave = rw16(m, kWaveWord);
    if (st.active_circuit != circuit || st.active_wave != wave) {
        turrets_reset(m);
        return;
    }

    if (turret_palettes_need_install(m))
        turrets_install_palettes(m);

    if (m.skip_presentation_pixels && m.skip_frame_pixels) {
        for (int i = 0; i < TurretState::kMaxTurrets; ++i) {
            const auto& t = st.turrets[i];
            if (!t.active) continue;
            const u16 tag = u16(Machine::turret_tag_base + i);
            if (tag < m.presentation_motion_ext.size())
                m.presentation_motion_ext[tag] = {0.f, 0.f, 0.f, -float(Machine::pack_sprite_depth(159, foot_y(t)))};
        }
        return;
    }

    const u32 tl = rlong(m, kWorldTL);
    const s32 tlx = s16(tl & 0xffffu), tly = s16((tl >> 16) & 0xffffu);

    TurretEnemySnap snap;
    bool snap_built = false;

    for (auto& t : st.turrets) {
        if (!t.active) continue;
        ++t.anim_tick;
        if (t.deploy_tick) --t.deploy_tick;
        if (t.recoil) --t.recoil;

        if (t.life == 0 || --t.life == 0) {
            retire_turret(m, st, t);
            continue;
        }

        if (!snap_built) {
            build_enemy_snapshot(m, tlx, tly, snap);
            snap_built = true;
        }

        const VariantRecipe& r = variant_recipe(Variant(t.variant));
        const bool continuous_spin = (r.target == 8 || t.type == 13 || t.type == 19 || t.type == 23);

        TargetInfo tgt{t.wx + 80, t.wy, t.wx + 80, t.wy};
        const bool has_target = find_target_from_snap(m, snap, t.wx, t.wy, r.target == 13, tgt);

        if (continuous_spin) {
            const int spin_speed = (t.type == 23) ? 4 : (t.type == 19 ? 6 : 5);
            t.angle_deg = u16((t.angle_deg + spin_speed) % 360);
        } else if (has_target) {
            t.target_deg = u16(iatan2_deg(tgt.lead_y - t.wy, tgt.lead_x - t.wx));
            int diff = int(t.target_deg) - int(t.angle_deg);
            while (diff > 180) diff -= 360;
            while (diff < -180) diff += 360;
            const int turn = (t.tier >= 3) ? 16 : 12;
            if (std::abs(diff) <= turn) t.angle_deg = t.target_deg;
            else t.angle_deg = u16((int(t.angle_deg) + (diff > 0 ? turn : -turn) + 360) % 360);
        } else {
            t.angle_deg = u16((t.angle_deg + 2) % 360);
        }

        // Sniper Perch paints a crisp crimson targeting laser sightline onto its locked heavy target
        if (t.type == 11 && has_target && (t.anim_tick & 1) == 0) {
            const auto& vis = turret_pack::kTurretVisual[t.type];
            spawn_beam(st, 3, vis.pal_bank, vis.accent_slot,
                       s16(t.wx - tlx), s16(t.wy - tly - 3), s16(tgt.x - tlx), s16(tgt.y - tly), 2, 1);
        }

        if (t.fire_cd > 0) --t.fire_cd;
        if (t.fire_cd == 0 && (has_target || continuous_spin)) {
            fire_turret_volley(m, st, t, has_target, tgt, &snap);
            if (t.ammo > 0 && --t.ammo == 0) {
                retire_turret(m, st, t);
                continue;
            }
            t.fire_cd = r.every ? r.every : 14;
        }
    }

    for (auto& b : st.beams) {
        if (!b.active) continue;
        if (b.life == 0 || --b.life == 0) b.active = 0;
    }
    for (auto& f : st.fx) {
        if (!f.active) continue;
        if (++f.tick >= f.max_ticks) f.active = 0;
    }
}

void turrets_render(Machine& m) {
    if (!turrets_combat_active(m)) return;
    const auto& st = m.turrets;
    if (st.empty()) return;

    if (turret_palettes_need_install(m))
        turrets_install_palettes(m);

    if (m.skip_presentation_pixels && m.skip_frame_pixels) {
        for (int i = 0; i < TurretState::kMaxTurrets; ++i) {
            const auto& t = st.turrets[i];
            if (!t.active) continue;
            const u16 tag = u16(Machine::turret_tag_base + i);
            if (tag < m.presentation_motion_ext.size())
                m.presentation_motion_ext[tag] = {0.f, 0.f, 0.f, -float(Machine::pack_sprite_depth(159, foot_y(t)))};
        }
        return;
    }

    const u32 tl = rlong(m, kWorldTL);
    const s32 tlx = s16(tl & 0xffffu), tly = s16((tl >> 16) & 0xffffu);

    // 1. Beams (laser sightlines, twin rails, multi-hop chain lightning, 360 solar beams)
    for (const auto& b : st.beams) {
        if (!b.active) continue;
        const u16 bank_base = u16(turret_pal_bank(b.bank) << 6);
        const u16 accent_mid = u16(bank_base | u16(16 + b.accent_slot * 6 + 2));
        const u16 accent_bright = u16(bank_base | u16(16 + b.accent_slot * 6 + 4));
        const u16 accent_hot = u16(bank_base | u16(16 + b.accent_slot * 6 + 5));
        const u16 core = (b.kind == 3) ? accent_hot : u16(bank_base | 15u);
        const u16 outer = (b.kind == 2) ? u16(bank_base | 14u) : (b.kind == 3 ? u16(bank_base | 12u) : accent_bright);
        const u16 glow = (b.kind == 2) ? u16(bank_base | 13u) : accent_mid;
        draw_beam_line(m, VIS_MINX + b.x0, VIS_MINY + b.y0, VIS_MINX + b.x1, VIS_MINY + b.y1,
                       glow, outer, core, b.width, b.kind, b.life, b.max_life,
                       u32(m.frame_number * 73u + u32(b.x0 * 13 + b.y1)));
    }

    // 2. Y-sorted turrets (floor shadow -> Ultra floor aura -> animated base -> 16-angle x 4-frame head -> power gauge)
    int order[TurretState::kMaxTurrets];
    int order_n = 0;
    for (int i = 0; i < TurretState::kMaxTurrets; ++i)
        if (st.turrets[i].active) order[order_n++] = i;
    std::sort(order, order + order_n, [&](int a, int b) {
        const int ay = foot_y(st.turrets[a]), by = foot_y(st.turrets[b]);
        return ay == by ? a < b : ay < by;
    });

    for (int oi = 0; oi < order_n; ++oi) {
        const auto& t = st.turrets[order[oi]];
        const bool low_ammo = t.max_ammo ? (u32(t.ammo) * 100u < u32(t.max_ammo) * 15u) : false;
        if ((t.life < 120 || (t.max_ammo && t.ammo <= 8)) && ((t.anim_tick / 4) & 1)) continue;

        const auto& vis = turret_pack::kTurretVisual[t.type];
        const int sx = VIS_MINX + int(t.wx - tlx);
        const int sy = VIS_MINY + int(t.wy - tly) - int(t.deploy_tick / 2);
        const TurretLayer body{Machine::pack_sprite_depth(159, foot_y(t)), u16(Machine::turret_tag_base + order[oi])};
        if (body.tag < m.presentation_motion_ext.size())
            m.presentation_motion_ext[body.tag] = {0.f, 0.f, 0.f, -float(body.depth)};

        const int base_anim = int((t.anim_tick / (t.tier == 4 ? 3 : 5)) & 3);
        const auto& bfr = turret_pack::kBaseFrames[vis.base_kind * turret_pack::kBaseAnimFrames + base_anim];

        if (t.tier == 4) {
            // Draw floor contact shadow FIRST, then subtle tactical lock brackets OVER the shadowed floor, then solid chassis!
            blit_rle_turret(m, bfr, sx - bfr.w / 2, sy - bfr.h / 2 + 2, vis.pal_bank, vis.accent_slot, 2, body);
            const int af = int((t.anim_tick / 4) & 3);
            const auto& afr = turret_pack::kFxFrames[turret_pack::kFxUltraAuraStart + af];
            blit_rle_turret(m, afr, sx - afr.w / 2, sy - afr.h / 2 + 3, vis.pal_bank, vis.accent_slot, 0, floor_layer);
            blit_rle_turret(m, bfr, sx - bfr.w / 2, sy - bfr.h / 2 + 2, vis.pal_bank, vis.accent_slot, 3, body);
        } else {
            blit_rle_turret(m, bfr, sx - bfr.w / 2, sy - bfr.h / 2 + 2, vis.pal_bank, vis.accent_slot, 1, body);
        }

        // Animated Rotating Head (16 angles x 4 frames!)
        const int angle_idx = int(((t.angle_deg + 11) % 360) * 16 / 360) & 15;
        int head_anim = 0;
        if (t.recoil > 5) head_anim = 1;
        else if (t.recoil > 2) head_anim = 2;
        else if (t.recoil > 0) head_anim = 3;
        else head_anim = int((t.anim_tick / (t.tier >= 3 ? 3 : 6)) & 3);
        const int hidx = (vis.head_kind * turret_pack::kHeadAngles + angle_idx) * turret_pack::kHeadAnimFrames + head_anim;
        const auto& hfr = turret_pack::kHeadFrames[hidx];
        blit_rle_turret(m, hfr, sx - hfr.w / 2, sy - hfr.h / 2 - 2, vis.pal_bank, vis.accent_slot, 0, body);

        // Compact dark-industrial ammo gauge + owner pip under the turret base
        const int bar_w = (t.tier == 4) ? 16 : (t.tier == 3 ? 13 : 11);
        const int bx0 = sx - bar_w / 2;
        const int by = sy + bfr.h / 2 + 2;
        const int filled = t.max_ammo ? int(u32(t.ammo) * u32(bar_w) / u32(t.max_ammo))
                                      : (t.max_life ? int(u32(t.life) * u32(bar_w) / u32(t.max_life)) : 0);
        const u16 bank_base = u16(turret_pal_bank(vis.pal_bank) << 6);
        const u16 ink = u16(bank_base | 2u);
        const bool low = low_ammo || t.life < 240;
        const u16 fill_pen = low ? u16(bank_base | 12u) : u16(bank_base | u16(16 + vis.accent_slot * 6 + 3));
        const u16 tip_pen = low ? u16(bank_base | 14u) : u16(bank_base | u16(16 + vis.accent_slot * 6 + 4));
        const u16 bg_pen = u16(bank_base | 3u);
        const u16 owner_pen = (t.owner == 0) ? u16(bank_base | 15u) : u16(bank_base | 14u);
        for (int x = -2; x <= bar_w; ++x) {
            put_px(m, bx0 + x, by - 1, ink, body);
            put_px(m, bx0 + x, by + 1, ink, body);
            if (x == -2 || x == -1) {
                put_px(m, bx0 + x, by, x == -2 ? ink : owner_pen, body);
            } else if (x >= bar_w) {
                put_px(m, bx0 + x, by, ink, body);
            } else if (x < filled) {
                const bool seg = (t.tier == 4 && x > 0 && (x % 5) == 0);
                put_px(m, bx0 + x, by, seg ? ink : (x == filled - 1 ? tip_pen : fill_pen), body);
            } else {
                put_px(m, bx0 + x, by, bg_pen, body);
            }
        }
    }

    // 3. Foreground FX (deploy flash, muzzle blast star, retire explosion)
    for (const auto& f : st.fx) {
        if (!f.active) continue;
        int base = turret_pack::kFxDeployStart, cnt = 4;
        if (f.kind == 1) { base = turret_pack::kFxMuzzleStart; cnt = 3; }
        else if (f.kind == 2) { base = turret_pack::kFxBoomStart; cnt = 4; }
        const int fi = std::min(cnt - 1, int(f.tick) * cnt / std::max<int>(1, f.max_ticks));
        const auto& fr = turret_pack::kFxFrames[base + fi];
        blit_rle_turret(m, fr, VIS_MINX + f.x - fr.w / 2, VIS_MINY + f.y - fr.h / 2, f.bank, f.accent_slot, 0, effect_layer);
    }
}

bool turrets_has_active(const Machine& m, u16 variant_id) {
    for (const auto& t : m.turrets.turrets)
        if (t.active && t.variant == variant_id) return true;
    return false;
}

TurretVisualInfo turret_visual_info(u8 type) {
    const u8 idx = (type < kTurretTypeCount) ? type : 0;
    const auto& v = turret_pack::kTurretVisual[idx];
    const u32 rgb = turret_pack::kPalettes[v.pal_bank][16 + v.accent_slot * 6 + 4];
    return {v.pal_bank, v.accent_slot, v.base_kind, v.head_kind, rgb};
}

} // namespace stv::gsp
