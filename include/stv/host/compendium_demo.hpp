#pragma once
// Compendium TEST RANGE: the player's own contestant (drawn from their ROM frames, the
// character and suit picked in the menu) stands on a studio floor and uses whichever prize
// the Compendium cursor is on, the moment it lands there. Weapons fire volleys at sliding
// gallery targets and armored heavy dummies, saws orbit and get thrown, shields catch
// incoming cannon balls, boots run laps, helpers orbit and fire, turrets deploy and track,
// extra men pop and clone, smart bombs wipe a full room.
// Everything is driven by the item's catalogue recipe (gsp::VariantRecipe), with the 20
// hand-coded originals given their documented behaviour (docs/WEAPON_VARIANTS.md).
// Visual showpiece: volumetric turbulent fireballs, billowing rising smoke plumes, roaring
// ground fire with dynamic floor lighting, charred scorch craters, directional muzzle flash
// bloom, ejected brass casings, jagged lightning arcs, crystalline freeze effects, and
// concentric multi-ring mega-detonations.
// Host presentation only: never runs, reads or changes machine state.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "stv/gsp/turret_packs.inc"
#include "stv/gsp/turrets.hpp"
#include "stv/gsp/variant_emblems.hpp"
#include "stv/gsp/variants.hpp"
#include "stv/host/characters.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace stv::host {

class WeaponDemo {
public:
    // Hits scored since the item was selected (the range's scoreboard).
    int hits() const { return hits_; }
    int lives() const { return lives_; }

    // Steps the show to `ms` and paints it, at the largest integer scale, into `box`.
    // A new item (or a change in whether it is found) restarts the show at once.
    void draw(HDC dc, RECT box, const gsp::Machine* m, int character, int style, std::uint16_t v, unsigned long long ms) {
        const int bw = box.right - box.left, bh = box.bottom - box.top;
        if (bw < 40 || bh < 60) return;
        const int k = std::max(1, std::min(bw / 104, bh / 168));   // crisp ~104x168+ showpiece canvas
        const int W = bw / k, H = bh / k;
        if (W != W_ || H != H_ || v != v_ || m != m_ || character != chr_ || style != style_) {
            const bool same_item = v == v_;
            W_ = W; H_ = H; m_ = m; chr_ = character; style_ = style;
            if (!same_item || frame_ == 0) reset(v);
            canvas_.assign(std::size_t(W_) * H_, 0); layer_.assign(canvas_.size(), kClear);
            if (m_) pal_ = character::palette(*m_, 0, chr_, style_);
            last_ms_ = ms;
            step();   // instant: the first volley is already in the air on the first frame
        }
        const unsigned long long dt = ms > last_ms_ ? ms - last_ms_ : 0;
        acc_ += double(std::min<unsigned long long>(dt, 100)) * 0.06;   // 60 steps per second
        last_ms_ = ms;
        for (int n = 0; acc_ >= 1.0 && n < 6; ++n) { acc_ -= 1.0; step(); }
        if (acc_ > 1.0) acc_ = 0.0;
        paint();
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = W_; bi.bmiHeader.biHeight = -H_;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        SetStretchBltMode(dc, COLORONCOLOR);
        const int ox = box.left + (bw - W_ * k) / 2, oy = box.top + (bh - H_ * k) / 2;
        {   // the few pixels round the integer-scaled picture (the caller does not clear the screen)
            HBRUSH br = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
            SetDCBrushColor(dc, RGB(6, 10, 16));
            const RECT edge[4] = {{box.left, box.top, box.right, oy}, {box.left, oy + H_ * k, box.right, box.bottom},
                                  {box.left, oy, ox, oy + H_ * k}, {ox + W_ * k, oy, box.right, oy + H_ * k}};
            for (const auto& e : edge) if (e.right > e.left && e.bottom > e.top) FillRect(dc, &e, br);
        }
        StretchDIBits(dc, ox, oy, W_ * k, H_ * k, 0, 0, W_, H_, canvas_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
    }

    // The recipe the show plays: the catalogue row, with the 20 hand-coded originals (whose
    // rows only carry family and tier) filled in from their documented behaviour.
    static gsp::VariantRecipe effective(std::uint16_t v) {
        gsp::VariantRecipe r = gsp::variant_recipe(gsp::Variant(v));
        auto B = [](int bl, int rad, int fr = 0, int dir = 0, int cone = 0, int fs = 0, int fl = 0, int patch = 0, int cash = 0,
                    int stun = 0, int shake = 0) {
            gsp::VariantBurst b{};
            b.blasts = u8(bl); b.radius = u8(rad); b.frags = u8(fr); b.dir = u8(dir); b.cone = u8(cone); b.fspeed = u8(fs);
            b.flife = u8(fl); b.patch = u8(patch); b.cash = u8(cash); b.stun = u8(stun); b.shake = u8(shake);
            return b;
        };
        using V = gsp::Variant;
        switch (V(v)) {
        case V::HotLead: r.pierce = 3; r.burn = 1; break;
        case V::RicochetRounds: r.bounce = 3; break;
        case V::WallOfLead: r.extra = 6; r.fan = 8; break;
        case V::ShrapnelSpread: r.kill = B(0, 0, 3, 1, 60, 20, 10); break;
        case V::ClusterGrenade: r.impact = B(4, 14); break;
        case V::NapalmGrenade: r.impact = B(1, 0, 0, 0, 0, 0, 0, 60); break;
        case V::TunnelRocket: r.pierce = 20; r.impact = B(3, 10, 0, 0, 0, 0, 0, 0, 0, 0, 4); break;
        case V::TwinSeekers: r.extra = 1; r.fan = 14; r.home = 2; break;
        case V::MortarBarrage: r.extra = 2; r.pattern = 2; r.fan = 24; r.impact = B(1, 0); break;
        case V::QuakeShell: r.impact = B(4, 16, 0, 0, 0, 0, 0, 0, 0, 30, 30); break;
        case V::BuzzStorm: r.saws = 5; r.orbit = 3; break;
        case V::ThrownBlades: r.saws = 3; r.thrown = 1; break;
        case V::DoubleTap: r.bombs = 2; r.gap = 120; break;
        case V::GoldRushBomb: r.gold = 4; break;
        case V::Reflector: r.reflect = 1; break;
        case V::ShockwaveShield: r.impact = B(8, 30); break;
        case V::Afterburner: r.move = 125; r.every = 8; r.target = 12; r.emit = B(0, 0, 0, 0, 0, 0, 0, 7); break;
        case V::BulldozerBoots: r.ram = 1; break;
        case V::Clone: r.clone = 1; break;
        case V::LastStand: r.rescue = 1; break;
        default: break;
        }
        return r;
    }

    // What the item does, as short chips read off its recipe (the range's spec sheet).
    static std::vector<std::string> tags(std::uint16_t v) {
        const auto r = effective(v);
        std::vector<std::string> t;
        auto add = [&](const char* fmt, int n = 0) { char b[32]; std::snprintf(b, sizeof b, fmt, n); t.emplace_back(b); };
        if (gsp::variant_family(gsp::Variant(v)) == gsp::VariantFamily::Turret &&
            v >= gsp::kFirstTurretVariant && v < gsp::kFirstTurretVariant + gsp::kTurretTypeCount) {
            const int tt = int(v - gsp::kFirstTurretVariant);
            if (tt == 21) t.emplace_back("ORBITAL BEAM");
            else if (tt == 22) t.emplace_back("GATLING+ROCKETS");
            else if (tt == 23) t.emplace_back("360 SOLAR BEAMS");
            else if (tt == 24) t.emplace_back("MECHA JACKPOT");
            else if (tt == 4 || tt == 15) t.emplace_back("CHAIN ARC");
            else if (tt == 11) t.emplace_back("SNIPER RAIL");
            else if (tt == 18) t.emplace_back("TWIN LASER");
            else if (tt == 13 || tt == 19) t.emplace_back("360 SPIN");
            else if (tt == 14) t.emplace_back("6-BARREL");
            else if (tt == 10 || tt == 16) t.emplace_back("ARTILLERY");
            else t.emplace_back("AUTO-TURRET");
            if (r.home) t.emplace_back("HOMING");
            if (r.bounce) add("BOUNCE %d", r.bounce);
            if (r.pierce) add("PIERCE %d", r.pierce);
            if (r.burn) t.emplace_back("BURN");
            if (r.emit.cash) t.emplace_back("CASH DROP");
            if (r.emit.stun) t.emplace_back("STUN");
            if (r.time) add("%d SEC", (r.time + 30) / 60);
            if (r.boss) add("BOSS x%d", r.boss);
            return t;
        }
        static constexpr const char* kPattern[6] = {"FAN", "REAR SHOTS", "SIDE SHOTS", "RING", "LANES", "SCATTER"};
        if (r.extra) { add("+%d SHOTS", r.extra); add(kPattern[std::min<int>(r.pattern, 5)]); }
        if (r.speed && r.speed != 100) add(r.speed > 100 ? "FAST %d%%" : "SLOW %d%%", r.speed);
        if (r.cool) add("PUMP");
        if (r.curve) add(r.wave ? "WAVE" : "CURVE");
        if (r.home) add("HOMING");
        if (r.pierce) add(r.pierce >= 9 ? "DRILL" : "PIERCE %d", r.pierce);
        if (r.bounce) add("BOUNCE %d", r.bounce);
        if (r.boomerang) add("BOOMERANG");
        if (r.knock) add("KNOCKBACK");
        if (r.burn) add("BURN");
        auto burst = [&](const gsp::VariantBurst& b, const char* when) {
            if (!b.blasts && !b.frags && !b.patch && !b.cash && !b.stun && !b.shake) return;
            std::string s = when;
            if (b.blasts) s += b.blasts > 1 ? " " + std::to_string(b.blasts) + " BLASTS" : " BLAST";
            if (b.frags) s += " " + std::to_string(b.frags) + " SHARDS";
            if (b.patch) s += " FIRE";
            if (b.cash) s += " CASH";
            if (b.stun) s += " FREEZE";
            if (b.shake) s += " QUAKE";
            t.push_back(s);
        };
        burst(r.kill, "KILL:");
        burst(r.impact, "HIT:");
        burst(r.muzzle, "MUZZLE:");
        if (r.saws) add("%d SAWS", r.saws);
        if (r.orbit > 0) add("FAST ORBIT");
        if (r.thrown) add("THROWN");
        if (r.every) {
            static constexpr const char* kTarget[15] = {"", "AIMED", "RANDOM", "CONE", "REAR", "FLOOR", "ROW SWEEP", "RING",
                                                        "SPIRAL", "FROM WALLS", "ALL NEAR", "COLUMN SWEEP", "FEET", "BIG ONE", "BIG ONE"};
            std::string s = "EVERY " + std::to_string(r.every) + "F";
            if (r.target && r.target < 15) s += std::string(" ") + kTarget[r.target];
            t.push_back(s);
            burst(r.emit, "EMIT:");
        }
        if (r.move) add("SPEED %d%%", r.move);
        if (r.ram) add("RAM");
        if (r.reflect) add("REFLECT");
        if (r.rescue) add("CHEAT DEATH");
        if (r.clone) add("MIRROR TWIN");
        if (r.bombs > 1) add("x%d BOMBS", r.bombs);
        if (r.gold) add("GOLD RUSH");
        if (r.pct && r.pct != 100) add(gsp::variant_family(gsp::Variant(v)) == gsp::VariantFamily::Shield || gsp::variant_family(gsp::Variant(v)) == gsp::VariantFamily::Boots ? "TIME %d%%" : "AMMO %d%%", r.pct);
        if (r.time && !r.every) add("%d SEC", (r.time + 30) / 60);
        if (r.boss) add("BOSS x%d", r.boss);
        return t;
    }

private:
    using F = gsp::VariantFamily;
    static constexpr float kPi = 3.14159265f;
    static constexpr std::uint32_t kClear = 0xffffffffu;
    static std::uint8_t u8(int x) { return std::uint8_t(std::clamp(x, 0, 255)); }

    enum Kind : std::uint8_t { Bullet, Rocket, Pod, Shell, Pellet, Ball, Thrown };
    struct Shot {
        float x = 0, y = 0, vx = 0, vy = 0, sx = 0, sy = 0, tx = 0, ty = 0;
        float curve = 0, home = 0;
        int age = 0, life = 60, pierce = 0, bounce = 0, wave = 0;
        Kind kind = Bullet;
        bool boomer = false, back = false, hostile = false, burn = false, reflected = false;
        std::uint32_t col = 0, hit = 0;
    };
    struct Target {
        float x = 0, y = 0, vx = 0, vy = 0;
        int dead = 0, stun = 0, flash = 0, cd = 0, doom = -1, pop = 0;
        bool walker = false, heavy = false;
    };
    struct Blast {
        float x, y, r;
        int age, life;
        bool hurt, wave;
        std::uint32_t col;
        std::uint32_t seed;
    };
    struct Smoke {
        float x, y, vx, vy, r, grow;
        int age, life;
        std::uint8_t shade;   // 0..255 brightness (dark soot -> light gunsmoke)
    };
    struct Scorch { float x, y, r; int life, max_life; };
    struct Patch { float x, y; int life, max_life; std::uint32_t seed; };
    struct Cash { float x, y, vy; int life; };
    struct Spark { float x, y, vx, vy; int life, max_life; std::uint32_t c; bool casing; };
    struct Ghost { float x, feet; int dir; bool mirror; int legs; int life; };
    struct Arc { float x0, y0, x1, y1; int life; std::uint32_t col; std::uint32_t seed; };
    struct MuzzleFlash { float x, y, ang, r; int age, life; std::uint32_t col; };
    struct Light { float x, y, r; std::uint32_t col; int intensity; };

    // ---------------------------------------------------------------- setup
    void reset(std::uint16_t v) {
        v_ = v;
        r_ = effective(v);
        fam_ = gsp::variant_family(gsp::Variant(v));
        tier_ = gsp::variant_tier(gsp::Variant(v));
        tint_ = gsp::variant_info(gsp::Variant(v)).tint & 0xffffffu;
        if (!tint_) tint_ = 0xffd040u;
        rng_ = 0x9e3779b9u ^ (std::uint32_t(v) * 2654435761u);
        frame_ = 0; hits_ = 0; lives_ = 0; shake_ = 0; flash_ = 0; saw_spin_ = 0; spiral_ = 0; lap_ = 0;
        hurt_ = 0; saved_ = 0; ring_hit_ = 0;
        shots_.clear(); targets_.clear(); blasts_.clear(); smokes_.clear(); scorches_.clear();
        patches_.clear(); cash_.clear(); sparks_.clear(); ghosts_.clear(); arcs_.clear(); muzzles_.clear();
        px_ = W_ * 0.5f; feet_ = H_ - 18.0f; aim_ = -kPi / 2;
        thrown_age_ = -1; thrown_slot_ = 0; drone_a_ = 0; dx_ = px_; dy_ = feet_ - 40; run_vx_ = 1; run_vy_ = 0;
        turret_x_ = W_ * 0.5f; turret_y_ = H_ * 0.62f; turret_ang_ = -kPi / 2; turret_deploy_ = 12; turret_phase_ = 0;
        if (fam_ == F::Turret) {
            blasts_.push_back({turret_x_, turret_y_, tier_ >= 4 ? 26.0f : 16.0f, 0, 14, false, true, tint_, rnd()});
            if (tier_ >= 4) shake_ = 8;
        }
        if (fam_ == F::ExtraMan && r_.clone) px_ = W_ * 0.5f + 24;   // room for the mirrored twin
        const bool walkers = fam_ == F::Saws || fam_ == F::Boots || fam_ == F::Shield || fam_ == F::Turret;
        const int gallery = fam_ == F::Smart ? 0 : (fam_ == F::Saws || fam_ == F::Boots) ? 0 : fam_ == F::Shield ? 2 : 4;
        for (int i = 0; i < gallery; ++i) {
            Target t;
            t.x = 16.0f + float((i * 31 + 12) % std::max(1, W_ - 32));
            t.y = 26.0f + float(i) * std::max(14.0f, (H_ * 0.46f - 26.0f) / std::max(1, gallery - 1));
            t.vx = (i & 1 ? -1.0f : 1.0f) * (0.35f + 0.10f * float(i));
            t.cd = 20 + i * 17;
            t.heavy = (i == 0 && (r_.target == 13 || r_.target == 14 || r_.pierce >= 3));
            targets_.push_back(t);
        }
        if (walkers) for (int i = 0; i < (fam_ == F::Shield ? 3 : 4); ++i) targets_.push_back(walker(i));
        if (fam_ == F::Smart) smart_room();
    }
    Target walker(int i) {
        Target t; t.walker = true;
        const int side = i % 3;
        if (side == 0) { t.x = frand(12, float(W_ - 12)); t.y = -6 - float(i) * 18; }
        else { t.x = side == 1 ? -6.0f - float(i) * 9 : float(W_) + 6 + float(i) * 9; t.y = frand(18, H_ * 0.58f); }
        t.pop = 0;
        return t;
    }
    void smart_room() {
        targets_.clear();
        for (int i = 0; i < 12; ++i) {
            Target t; t.walker = true;
            t.x = 12 + float((i % 4) * (W_ - 24)) / 3.0f + frand(-4, 4);
            t.y = 24 + float(i / 4) * (H_ * 0.16f) + frand(-4, 4);
            t.pop = 12;
            targets_.push_back(t);
        }
    }

    // ---------------------------------------------------------------- the show, one 60 Hz step
    void step() {
        ++frame_;
        if (shake_) --shake_;
        if (flash_) --flash_;
        if (hurt_) --hurt_;
        if (saved_) --saved_;
        if (ring_hit_) --ring_hit_;
        const bool weapon = fam_ == F::Rifle || fam_ == F::Spread || fam_ == F::Rocket || fam_ == F::Pod || fam_ == F::Lobber || fam_ == F::Shotgun;
        if ((weapon || fam_ == F::ExtraMan) && (frame_ % 10 == 1 || frame_ == 1)) {   // auto-aim: lock on the nearest target, 8-way like the stick
            const int t = nearest(px_, chest(), 999);
            if (t >= 0) {
                const auto& g = targets_[std::size_t(t)];
                const float a = std::atan2(g.y - chest(), g.x - px_);
                aim_ = std::round(a / (kPi / 4)) * (kPi / 4);
                aim_dist_ = std::hypot(g.x - px_, g.y - chest());
            } else { aim_ = -kPi / 2; aim_dist_ = 0; }
        }

        if (weapon && (frame_ - 1) % cadence() == 0) volley(px_, aim_, false);
        if (fam_ == F::ExtraMan) extra_man();
        if (fam_ == F::Boots) boots();
        if (fam_ == F::Saws) saws();
        if (fam_ == F::Shield) shield();
        if (fam_ == F::Helper) helper();
        if (fam_ == F::Turret) turret();
        if (fam_ == F::Smart) smart();
        else if (fam_ != F::Turret && r_.every && frame_ % std::max<int>(2, r_.every) == 0) emit();
        targets();
        shots();
        effects();
    }
    int cadence() const {
        if (r_.cool) return std::max<int>(18, r_.cool * 3 / 4);   // punchy showreel pump pace
        switch (fam_) {
        case F::Rifle: return 6;
        case F::Spread: return 9;
        case F::Rocket: return 16;
        case F::Pod: return 18;
        case F::Lobber: return 28;
        case F::Shotgun: return 26;
        default: return 10;
        }
    }
    float chest() const { return feet_ - float(body_h_) * 0.62f; }   // gun height, from the measured sprite
    void muzzle(float x, float a, float& mx, float& my) const { mx = x + std::cos(a) * 9; my = chest() + std::sin(a) * 9 - 2; }

    // One trigger pull of the selected weapon: base shots plus the recipe's extra shots in its pattern.
    void volley(float x, float a, bool ghost) {
        float mx, my; muzzle(x, a, mx, my);
        const int base = (fam_ == F::Spread || fam_ == F::Shotgun) ? 3 : 1;
        const int n = base + r_.extra;
        const float fan = (r_.fan ? float(r_.fan) : fam_ == F::Spread ? 14.0f : fam_ == F::Lobber ? 22.0f : 9.0f);
        const float spd = (r_.speed ? r_.speed : 100) / 100.0f;
        const std::uint32_t col = ghost ? 0x9fd8ffu : tint_;
        for (int i = 0; i < n; ++i) {
            float ang = a, off = 0, sp = spd;
            const float mid = float(i) - float(n - 1) / 2.0f;
            if (fam_ == F::Shotgun && r_.pattern == 5) {   // buckshot cloud: ragged pellet speeds and wide spread
                ang = a + frand(-1.0f, 1.0f) * fan * kPi / 180.0f;
                sp *= frand(0.78f, 1.25f);
            } else if (i < base || r_.pattern == 0) {
                ang = a + mid * fan * kPi / 180.0f;
                if (fam_ == F::Spread && i < base && r_.pattern != 0) ang = a + (float(i) - 1) * 15 * kPi / 180.0f;
            } else {
                const int j = i - base, ne = n - base;
                switch (r_.pattern) {
                case 1: ang = a + kPi + (float(j) - float(ne - 1) / 2) * fan * kPi / 180; break;                 // rear
                case 2: ang = a + (j & 1 ? kPi / 2 : -kPi / 2) + float(j / 2) * fan * 0.5f * kPi / 180; break;   // sides
                case 3: ang = a + float(j + 1) * 2 * kPi / float(ne + 1); break;                                // ring
                case 4: off = (float(j / 2) + 1) * fan * 0.5f * (j & 1 ? 1.0f : -1.0f); break;                  // lanes
                default: ang = a + frand(-1, 1) * fan * float(ne) * 0.5f * kPi / 180; sp *= frand(0.85f, 1.15f); break;   // jitter
                }
            }
            if (fam_ == F::Lobber) { lob(mx, my, a, i < base ? 0.0f : mid * fan, r_.pattern == 3 && i >= base ? ang : a, col); continue; }
            Shot s;
            s.x = mx + std::cos(a + kPi / 2) * off; s.y = my + std::sin(a + kPi / 2) * off;
            float v = 5.0f;
            s.kind = Bullet;
            switch (fam_) {
            case F::Spread: v = 4.5f; s.life = 50; break;
            case F::Rocket: v = 2.4f; s.kind = Rocket; s.life = 95; s.pierce = 2; break;
            case F::Pod: v = 2.8f; s.kind = Pod; s.life = 34; break;
            case F::Shotgun: v = 4.8f; s.kind = (r_.pattern == 0 ? Bullet : Pellet); s.life = 20; break;
            default: s.life = 64; break;
            }
            v *= sp;
            s.vx = std::cos(ang) * v; s.vy = std::sin(ang) * v;
            if (r_.life) s.life = r_.life;
            s.curve = float(r_.curve) * kPi / 180; s.wave = r_.wave; s.home = float(r_.home) * kPi / 180;
            s.pierce += r_.pierce; s.bounce = r_.bounce; s.boomer = r_.boomerang != 0; s.burn = r_.burn != 0; s.col = col;
            if (s.boomer) s.life = std::max(s.life, 70);
            shots_.push_back(s);
        }
        // Directional muzzle flash, gunsmoke puff, and ejected brass shell casing!
        const float mf_r = fam_ == F::Shotgun ? (tier_ >= 4 ? 12.0f : 8.5f) : fam_ == F::Rocket ? 7.0f : 5.0f;
        muzzles_.push_back({mx, my, a, mf_r, 0, fam_ == F::Shotgun ? 7 : 4, col});
        const int smoke_n = fam_ == F::Shotgun ? (tier_ >= 4 ? 5 : 3) : (fam_ == F::Rocket || fam_ == F::Lobber) ? 2 : 1;
        for (int i = 0; i < smoke_n; ++i)
            add_smoke(mx + std::cos(a) * frand(2, 6), my + std::sin(a) * frand(2, 6),
                      std::cos(a) * frand(0.2f, 0.7f) + frand(-0.3f, 0.3f), std::sin(a) * frand(0.2f, 0.7f) - frand(0.15f, 0.4f),
                      frand(2.0f, 3.8f), 0.14f, 16 + int(rnd() % 12), 145);
        for (int i = 0; i < (fam_ == F::Shotgun ? 5 : 2); ++i)
            spark(mx, my, std::cos(a) * frand(0.7f, 2.5f) + frand(-0.8f, 0.8f), std::sin(a) * frand(0.7f, 2.5f) + frand(-0.8f, 0.8f),
                  8 + int(rnd() % 5), i & 1 ? 0xffffffu : 0xffe060u);
        if (fam_ == F::Rifle || fam_ == F::Spread || fam_ == F::Shotgun) {
            const float ej = a + kPi * 0.55f + frand(-0.25f, 0.25f);
            sparks_.push_back({x + std::cos(ej) * 3, chest(), std::cos(ej) * frand(0.9f, 1.5f), std::sin(ej) * 0.5f - 1.2f,
                               22, 22, fam_ == F::Shotgun ? 0xe84030u : 0xffd24au, true});
        }
        if (!burst_empty(r_.muzzle)) {
            const float bx = mx + std::cos(a) * 10.0f, by = my + std::sin(a) * 10.0f;
            burst(r_.muzzle, bx, by, a, true);
        }
    }
    void lob(float mx, float my, float a, float lateral, float dir, std::uint32_t col) {
        Shot s; s.kind = Shell; s.col = col; s.sx = mx; s.sy = my; s.life = 34;
        const float dist = aim_dist_ > 12 ? std::min(aim_dist_, H_ * 0.78f) : std::min(120.0f, std::max(60.0f, H_ * 0.45f));
        float tx = mx + std::cos(dir) * dist + std::cos(a + kPi / 2) * lateral;
        float ty = my + std::sin(dir) * dist + std::sin(a + kPi / 2) * lateral;
        s.tx = std::clamp(tx, 8.0f, float(W_ - 8)); s.ty = std::clamp(ty, 10.0f, float(H_ - 10));
        s.x = mx; s.y = my;
        shots_.push_back(s);
    }

    // ---------------------------------------------------------------- family shows
    void extra_man() {
        if (frame_ % 200 == 1) {
            ++lives_;
            sparkle_ring(px_, feet_ - float(body_h_) - 8, 18, 0xffd24au);
            blasts_.push_back({px_, chest(), 28, 0, 18, false, true, 0xffd24au, rnd()});
        }
        if (r_.clone || r_.rescue || !r_.every) {
            if ((frame_ - 1) % 9 == 0) {
                volley_plain(px_, aim_, tint_);
                if (r_.clone) volley_plain(float(W_) - px_, mirror_angle(aim_), 0x9fd8ffu);
            }
        }
        if (r_.rescue && frame_ % 210 == 100) {
            Shot s; s.kind = Ball; s.hostile = true; s.x = px_ + 40; s.y = 20; s.col = 0xff4030u;
            const float dx = px_ - s.x, dy = chest() - s.y, d = std::max(1.0f, std::hypot(dx, dy));
            s.vx = dx / d * 3.2f; s.vy = dy / d * 3.2f; s.life = 200;
            shots_.push_back(s);
        }
    }
    void volley_plain(float x, float a, std::uint32_t col) {
        float mx, my; muzzle(x, a, mx, my);
        Shot s; s.x = mx; s.y = my; s.vx = std::cos(a) * 5; s.vy = std::sin(a) * 5; s.life = 60; s.col = col;
        shots_.push_back(s);
        muzzles_.push_back({mx, my, a, 4.0f, 0, 3, col});
    }
    float mirror_angle(float a) const { return kPi - a; }
    void boots() {
        const float sp = 1.25f * (r_.move ? r_.move : 100) / 100.0f;
        const float x0 = 22, x1 = float(W_) - 22, y0 = std::max(96.0f, H_ * 0.42f), y1 = float(H_) - 16;
        const float per = 2 * ((x1 - x0) + (y1 - y0));
        lap_ = std::fmod(lap_ + sp, per);
        float q = lap_, nx, ny;
        if (q < x1 - x0) { nx = x0 + q; ny = y1; }
        else if ((q -= x1 - x0) < y1 - y0) { nx = x1; ny = y1 - q; }
        else if ((q -= y1 - y0) < x1 - x0) { nx = x1 - q; ny = y0; }
        else { q -= x1 - x0; nx = x0; ny = y0 + q; }
        run_vx_ = nx - px_; run_vy_ = ny - feet_;
        px_ = nx; feet_ = ny;
        if (frame_ % 4 == 0) {
            int dir; bool mir; dir_of(std::atan2(run_vy_, run_vx_), dir, mir);
            ghosts_.push_back({px_, feet_, dir, mir, frame_ / 5, 18});
            add_smoke(px_, feet_, -run_vx_ * 0.15f, -0.25f, 2.2f, 0.08f, 14, 120);
        }
        for (auto& t : targets_) {
            if (t.dead || t.doom >= 0) continue;
            if (std::hypot(t.x - px_, t.y - (feet_ - 10)) < 11) {
                if (r_.ram) { kill(t, px_, feet_, true); add_blast(t.x, t.y, 11, true, tint_); }
                else { t.vx = (t.x - px_) * 0.3f; t.vy = -2.0f; t.flash = 8; }
            }
        }
    }
    void saws() {
        const int n = r_.saws ? r_.saws : 3;
        saw_pos_.clear();
        saw_spin_ += (3.0f + float(r_.orbit)) * 1.4f * kPi / 180;
        const float R = float(body_h_) * 0.6f + 7;
        for (int i = 0; i < n; ++i) {
            if (r_.thrown && i == thrown_slot_ && thrown_age_ >= 0) continue;
            const float a = saw_spin_ + float(i) * 2 * kPi / float(n);
            saw_hit(px_ + std::cos(a) * R, chest() + std::sin(a) * R * 0.8f);
        }
        if (r_.thrown) {
            if (thrown_age_ < 0 && frame_ % 45 == 10) {
                thrown_age_ = 0; thrown_slot_ = (thrown_slot_ + 1) % n;
                const int t = nearest(px_, chest(), 999);
                thrown_dir_ = t >= 0 ? std::atan2(targets_[std::size_t(t)].y - chest(), targets_[std::size_t(t)].x - px_) : -kPi / 2;
            }
            if (thrown_age_ >= 0) {
                const float q = float(thrown_age_) / 40.0f, d = 120 * std::sin(q * kPi);
                const float sx = px_ + std::cos(thrown_dir_) * d, sy = chest() + std::sin(thrown_dir_) * d;
                saw_hit(sx, sy);
                if (thrown_age_ % 2 == 0) spark(sx, sy, frand(-0.6f, 0.6f), frand(-0.6f, 0.6f), 8, tint_);
                if (++thrown_age_ > 40) thrown_age_ = -1;
            }
        }
    }
    void saw_hit(float x, float y) {
        saw_pos_.push_back({x, y});
        for (auto& t : targets_)
            if (!t.dead && t.doom < 0 && t.pop == 0 && std::hypot(t.x - x, t.y - y) < 8.5f) {
                kill(t, x, y, true);
                for (int i = 0; i < 5; ++i) spark(x, y, frand(-2.2f, 2.2f), frand(-2.2f, 2.2f), 10, i & 1 ? 0xfff0c0u : tint_);
            }
    }
    void shield() {
        if (frame_ % 220 == 1 && !burst_empty(r_.impact)) burst(r_.impact, px_, chest(), -kPi / 2, false);
        const float R = float(body_h_) * 0.55f + 4;
        for (auto& t : targets_) {
            if (t.walker || t.dead) continue;
            if (--t.cd <= 0) {
                t.cd = 48 + int(rnd() % 28);
                Shot s; s.kind = Ball; s.hostile = true; s.x = t.x; s.y = t.y + 6; s.col = 0xff5030u;
                const float dx = px_ - s.x, dy = chest() - s.y, d = std::max(1.0f, std::hypot(dx, dy));
                s.vx = dx / d * 2.1f; s.vy = dy / d * 2.1f; s.life = 260;
                shots_.push_back(s);
            }
        }
        for (auto& t : targets_)
            if (t.walker && !t.dead && t.doom < 0 && t.pop == 0 && std::hypot(t.x - px_, t.y - chest()) < R + 4) {
                kill(t, t.x, t.y, true); ring_hit_ = 12;
                if (v_ == std::uint16_t(gsp::Variant::ShockwaveShield)) burst(r_.impact, px_, chest(), 0, false);
            }
    }
    void helper() {
        drone_a_ += 0.055f;
        dx_ = px_ + std::cos(drone_a_) * 22; dy_ = chest() - 6 + std::sin(drone_a_) * 13;
        if (!r_.every && frame_ % 18 == 0) {
            const int t = nearest(dx_, dy_, 999);
            const float a = t >= 0 ? std::atan2(targets_[std::size_t(t)].y - dy_, targets_[std::size_t(t)].x - dx_) : -kPi / 2;
            Shot s; s.x = dx_; s.y = dy_; s.vx = std::cos(a) * 5; s.vy = std::sin(a) * 5; s.life = 60; s.col = tint_;
            shots_.push_back(s);
            muzzles_.push_back({dx_, dy_, a, 4.5f, 0, 4, tint_});
        }
    }
    void turret() {
        if (turret_deploy_ > 0) --turret_deploy_;
        const int tt = (v_ >= gsp::kFirstTurretVariant && v_ < gsp::kFirstTurretVariant + gsp::kTurretTypeCount)
                           ? int(v_ - gsp::kFirstTurretVariant) : 0;
        const bool spin360 = (r_.target == 8 || tt == 13 || tt == 19 || tt == 23);
        const int tgt = (r_.target == 13) ? first_live() : nearest(turret_x_, turret_y_, 999);
        if (spin360) {
            turret_ang_ += (tt == 23 ? 0.08f : tt == 19 ? 0.12f : 0.10f);
        } else if (tgt >= 0) {
            const auto& tg = targets_[std::size_t(tgt)];
            const float want = std::atan2((tg.y + tg.vy * 4.0f) - turret_y_, (tg.x + tg.vx * 4.0f) - turret_x_);
            float d = want - turret_ang_;
            while (d > kPi) d -= 2 * kPi;
            while (d < -kPi) d += 2 * kPi;
            turret_ang_ += std::clamp(d, tier_ >= 3 ? -0.22f : -0.16f, tier_ >= 3 ? 0.22f : 0.16f);
        } else {
            turret_ang_ += 0.04f;
        }
        const int fire_every = r_.every ? std::max<int>(6, int(r_.every)) : (tier_ >= 4 ? 8 : tier_ == 3 ? 12 : 16);
        if (frame_ % fire_every != 1) return;
        ++turret_phase_;
        const float mdist = (tier_ >= 4) ? 14.0f : 10.0f;
        const float mx = turret_x_ + std::cos(turret_ang_) * mdist, my = turret_y_ - 2.0f + std::sin(turret_ang_) * mdist * 0.86f;
        muzzles_.push_back({mx, my, turret_ang_, tier_ >= 4 ? 10.0f : 6.5f, 0, 5, tint_});
        add_smoke(mx, my, std::cos(turret_ang_) * 0.35f, std::sin(turret_ang_) * 0.35f - 0.25f, 2.5f, 0.12f, 15, 130);

        auto fire_one = [&](float ox, float oy, float a, float spd, Kind k = Pellet, int pierce_add = 0) {
            Shot s;
            s.x = ox; s.y = oy; s.vx = std::cos(a) * spd; s.vy = std::sin(a) * spd;
            s.life = r_.emit.flife ? int(r_.emit.flife) + 18 : 52;
            s.col = tint_; s.kind = k;
            s.pierce = int(r_.pierce) + pierce_add;
            s.bounce = int(r_.bounce);
            s.home = r_.home ? float(r_.home) * 0.022f : 0.0f;
            s.burn = r_.burn != 0;
            shots_.push_back(s);
        };
        auto eject_casing = [&] {
            const float ca = turret_ang_ + kPi * 0.5f + frand(-0.25f, 0.25f);
            sparks_.push_back({turret_x_, turret_y_ - 2.0f, std::cos(ca) * 1.6f, std::sin(ca) * 1.6f - 0.9f, 18, 18, 0xffd860u, true});
        };
        auto chain_arc = [&](int hops, bool blast_each) {
            std::vector<int> used;
            float cx = turret_x_, cy = turret_y_ - 3.0f;
            for (int h = 0; h < hops; ++h) {
                int best = -1; float bd = 9999.0f;
                for (int i = 0; i < int(targets_.size()); ++i) {
                    if (targets_[std::size_t(i)].dead || targets_[std::size_t(i)].pop) continue;
                    if (std::find(used.begin(), used.end(), i) != used.end()) continue;
                    const float d = std::hypot(targets_[std::size_t(i)].x - cx, targets_[std::size_t(i)].y - cy);
                    if (d < bd) { bd = d; best = i; }
                }
                if (best < 0) break;
                used.push_back(best);
                auto& tg = targets_[std::size_t(best)];
                arcs_.push_back({cx, cy, tg.x, tg.y, 9, tint_, rnd()});
                if (blast_each || h == 0) blasts_.push_back({tg.x, tg.y, 9.0f, 0, 12, false, false, tint_, rnd()});
                kill(tg, tg.x, tg.y, true);
                cx = tg.x; cy = tg.y;
            }
        };
        auto ring_blast = [&](float bx, float by, int n, float rad) {
            for (int i = 0; i < n; ++i) {
                const float a = float(i) * 2.0f * kPi / float(std::max(1, n)) + float(turret_phase_) * 0.4f;
                const float rx = bx + std::cos(a) * rad, ry = by + std::sin(a) * rad;
                blasts_.push_back({rx, ry, 10.0f, 0, 14, true, false, tint_, rnd()});
                scorches_.push_back({rx, ry, 6.0f, 90, 90});
            }
            if (n >= 3) shake_ = std::max(shake_, tier_ >= 4 ? 7 : 4);
        };

        switch (tt) {
        case 0: // Auto Sentry
            fire_one(mx, my, turret_ang_ + ((turret_phase_ & 1) ? 0.05f : -0.05f), 5.2f, Bullet);
            eject_casing();
            break;
        case 1: // Twin Pea-Shooter
            for (int i = -1; i <= 1; ++i) fire_one(mx, my, turret_ang_ + float(i) * 0.24f, 4.6f);
            break;
        case 2: // Ricochet Post
            fire_one(mx, my, turret_ang_ - 0.12f, 5.0f, Bullet);
            fire_one(mx, my, turret_ang_ + 0.12f, 5.0f, Bullet);
            break;
        case 3: // Flak Tripod
            for (int i = -2; i <= 2; ++i) fire_one(mx, my, turret_ang_ + float(i) * 0.16f + frand(-0.04f, 0.04f), 4.4f - std::abs(i) * 0.3f);
            blasts_.push_back({mx, my, 8.0f, 0, 10, false, false, tint_, rnd()});
            break;
        case 4: // Spark Pillar
            fire_one(mx, my, turret_ang_ - 0.10f, 5.2f);
            fire_one(mx, my, turret_ang_ + 0.10f, 5.2f);
            chain_arc(2, false);
            break;
        case 5: // Cash Dispenser
            fire_one(mx, my, turret_ang_ - 0.08f, 4.8f);
            fire_one(mx, my, turret_ang_ + 0.08f, 4.8f);
            if (turret_phase_ % 3 == 0 && tgt >= 0) cash_.push_back({targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, -1.6f, 95});
            break;
        case 6: // Flame Grill
            for (int i = 0; i < 4; ++i) fire_one(mx, my, turret_ang_ - 0.30f + float(i) * 0.20f, 3.8f);
            if (tgt >= 0 && (turret_phase_ & 1) == 0) patches_.push_back({targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, 70, 70, rnd()});
            break;
        case 7: // Cryo Beacon
            for (int i = 0; i < 4; ++i) fire_one(mx, my, turret_ang_ - 0.32f + float(i) * 0.21f, 4.2f);
            if (tgt >= 0) targets_[std::size_t(tgt)].stun = 36;
            break;
        case 8: // Acid Sprayer
            for (int i = 0; i < 4; ++i) fire_one(mx, my, turret_ang_ - 0.26f + float(i) * 0.17f, 4.2f);
            if (tgt >= 0) patches_.push_back({targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, 85, 85, rnd()});
            break;
        case 9: // Saw Mill
            fire_one(mx, my, turret_ang_ - 0.09f, 5.4f, Thrown);
            fire_one(mx, my, turret_ang_ + 0.09f, 5.4f, Thrown);
            break;
        case 10: // Bunker Mortar
            if (tgt >= 0) ring_blast(targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, 3, 10.0f);
            break;
        case 11: // Sniper Perch
            fire_one(mx, my, turret_ang_, 6.8f, Bullet);
            if (tgt >= 0) kill(targets_[std::size_t(tgt)], targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, true);
            break;
        case 12: // Seeker Pod
            fire_one(mx, my, turret_ang_ - 0.36f, 3.6f, Rocket);
            fire_one(mx, my, turret_ang_ + 0.36f, 3.6f, Rocket);
            break;
        case 13: // Pinwheel Gun
            for (int arm = 0; arm < 4; ++arm) {
                const float a = turret_ang_ + float(arm) * kPi * 0.5f;
                fire_one(turret_x_ + std::cos(a) * 9.0f, turret_y_ + std::sin(a) * 8.0f, a, 4.8f);
            }
            break;
        case 14: // Vulcan Tripod
            for (int i = -1; i <= 1; ++i) fire_one(mx, my, turret_ang_ + float(i) * 0.12f + frand(-0.06f, 0.06f), 5.6f, Bullet);
            eject_casing();
            break;
        case 15: // Tesla Spire
            for (int i = -1; i <= 1; ++i) fire_one(mx, my, turret_ang_ + float(i) * 0.25f, 5.4f);
            chain_arc(4, true);
            break;
        case 16: // Cluster Howitzer
            if (tgt >= 0) {
                ring_blast(targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, 5, 14.0f);
                for (int i = 0; i < 6; ++i) fire_one(targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, float(i) * kPi / 3.0f, 3.8f);
            }
            break;
        case 17: // Inferno Kiln
            ring_blast(turret_x_, turret_y_, 4, 18.0f);
            for (int i = 0; i < 8; ++i) fire_one(turret_x_, turret_y_, float(i) * kPi * 0.25f + float(turret_phase_) * 0.3f, 4.2f);
            if (tgt >= 0) patches_.push_back({targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, 85, 85, rnd()});
            break;
        case 18: // Rail Twin
            fire_one(mx, my, turret_ang_, 6.8f, Bullet);
            if (tgt >= 0) {
                blasts_.push_back({targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, 9.0f, 0, 12, false, false, tint_, rnd()});
                kill(targets_[std::size_t(tgt)], targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, true);
            }
            break;
        case 19: // Shredder Mill
            for (int arm = 0; arm < 4; ++arm) fire_one(turret_x_, turret_y_, turret_ang_ + float(arm) * kPi * 0.5f, 5.2f, Thrown);
            break;
        case 20: // SAM Battery
            for (int i = -1; i <= 1; ++i) fire_one(mx, my, turret_ang_ + float(i) * 0.38f, 3.8f, Rocket);
            if (tgt >= 0 && (turret_phase_ & 1) == 0) ring_blast(targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, 2, 10.0f);
            break;
        case 21: // ULTRA: Doomsday Obelisk
            fire_one(mx, my, turret_ang_ - 0.12f, 6.8f, Bullet);
            fire_one(mx, my, turret_ang_ + 0.12f, 6.8f, Bullet);
            chain_arc(5, true);
            if (tgt >= 0 && (turret_phase_ & 1) == 0) ring_blast(targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, 4, 15.0f);
            break;
        case 22: // ULTRA: Apocalypse Vulcan
            for (int i = -2; i <= 2; ++i) fire_one(mx, my, turret_ang_ + float(i) * 0.12f + frand(-0.05f, 0.05f), 5.8f, Bullet);
            eject_casing();
            if (turret_phase_ % 3 == 0) {
                fire_one(turret_x_, turret_y_, turret_ang_ - 0.65f, 3.8f, Rocket);
                fire_one(turret_x_, turret_y_, turret_ang_ + 0.65f, 3.8f, Rocket);
                if (tgt >= 0) {
                    ring_blast(targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, 3, 13.0f);
                    patches_.push_back({targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, 75, 75, rnd()});
                }
            }
            break;
        case 23: // ULTRA: Solar Flare Prism
            for (int arm = 0; arm < 4; ++arm) {
                const float a = turret_ang_ + float(arm) * kPi * 0.5f;
                fire_one(turret_x_ + std::cos(a) * 12.0f, turret_y_ + std::sin(a) * 10.0f, a, 5.6f, Bullet);
            }
            if (turret_phase_ % 3 == 0) {
                ring_blast(turret_x_, turret_y_, 5, 20.0f);
                if (tgt >= 0) patches_.push_back({targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, 80, 80, rnd()});
            }
            break;
        case 24: // ULTRA: Jackpot Fortress
            for (int i = -2; i <= 2; ++i) fire_one(mx, my, turret_ang_ + float(i) * 0.18f, 5.4f, i == -2 || i == 2 ? Rocket : Bullet);
            if (tgt >= 0 && (turret_phase_ & 1) == 0) ring_blast(targets_[std::size_t(tgt)].x, targets_[std::size_t(tgt)].y, 3, 14.0f);
            if (turret_phase_ % 2 == 0) cash_.push_back({tgt >= 0 ? targets_[std::size_t(tgt)].x : turret_x_ + frand(-18, 18),
                                                         tgt >= 0 ? targets_[std::size_t(tgt)].y : turret_y_ + frand(-14, 14), -1.8f, 95});
            break;
        default:
            fire_one(mx, my, turret_ang_, 4.8f);
            break;
        }
    }
    void smart() {
        const int bombs = std::max<int>(1, r_.bombs ? r_.bombs : 1), gap = r_.gap ? r_.gap : 55;
        const int show = std::max<int>(r_.time, (bombs - 1) * gap);
        const int cycle = 44 + show + 85, t = frame_ % cycle;
        if (t == 0) smart_room();
        for (int b = 0; b < bombs; ++b) if (t == 36 + b * gap) bomb();
        if (r_.every && t >= 36 && t < 36 + std::max<int>(r_.time, 1) && (t - 36) % std::max<int>(2, r_.every) == 0) emit();
    }
    void bomb() {
        flash_ = 14; shake_ = std::max(shake_, 14);
        blasts_.push_back({px_, chest(), float(std::max(W_, H_)), 0, 32, false, true, 0xffffffu, rnd()});
        blasts_.push_back({px_, chest(), float(std::max(W_, H_)) * 0.72f, -3, 28, false, true, tint_, rnd()});
        if (!burst_empty(r_.impact)) burst(r_.impact, px_, chest(), -kPi / 2, false);
        int gold = r_.gold;
        for (auto& t : targets_) {
            if (t.dead || t.pop) continue;
            t.doom = int(std::hypot(t.x - px_, t.y - chest()) / 7.0f);
            if (gold > 0) { --gold; t.cd = -1; }
        }
    }

    // A periodic emitter (the recipe's every/origin/target/count/emit).
    void emit() {
        float ox = px_, oy = chest();
        if (fam_ == F::Helper && r_.origin != 2 && r_.origin != 3) { ox = dx_; oy = dy_; }
        else if (r_.origin == 2) { ox = float(W_) - px_; }
        else if (r_.origin == 3) { ox = W_ * 0.5f; oy = H_ * 0.45f; }
        const int c = std::max<int>(1, r_.count);
        const auto& e = r_.emit;
        auto live = [&](int i) { return i >= 0; };
        switch (r_.target) {
        case 0: burst(e, ox, oy, aim_, false); break;
        case 1: case 13: {
            const int t = r_.target == 1 ? nearest(ox, oy, 999) : first_live();
            const float a = live(t) ? std::atan2(targets_[std::size_t(t)].y - oy, targets_[std::size_t(t)].x - ox) : aim_;
            if (live(t) && (e.stun || e.dir == 4))
                arcs_.push_back({ox, oy, targets_[std::size_t(t)].x, targets_[std::size_t(t)].y, 7, tint_, rnd()});
            for (int j = 0; j < c; ++j) burst(e, ox, oy, a + float(j) * 0.15f, true);
            break;
        }
        case 2: case 14:
            for (int j = 0; j < c; ++j) {
                const int t = r_.target == 2 ? random_live() : first_live();
                if (live(t)) burst(e, targets_[std::size_t(t)].x, targets_[std::size_t(t)].y, -kPi / 2, false);
            }
            break;
        case 3: burst(e, ox, oy, aim_, true); break;
        case 4: burst(e, ox, oy, aim_ + kPi, true); break;
        case 5: for (int j = 0; j < c; ++j) burst(e, frand(10, float(W_ - 10)), frand(16, H_ * 0.7f), -kPi / 2, false); break;
        case 6: case 11: {
            const bool row = r_.target == 6;
            const float lane = row ? frand(20, H_ * 0.6f) : frand(14, float(W_ - 14));
            for (int j = 0; j < 5; ++j) {
                const float q = (2 * float(j) + 1) / 10.0f;
                burst(e, row ? q * W_ : lane, row ? lane : 10 + q * H_ * 0.75f, row ? 0.0f : kPi / 2, false);
            }
            break;
        }
        case 7:
            blasts_.push_back({ox, oy, 38, 0, 22, false, true, tint_, rnd()});
            burst(e, ox, oy, aim_, false);
            break;
        case 8: spiral_ += 0.55f; burst(e, ox, oy, spiral_, false, true); break;
        case 9:
            for (int j = 0; j < c; ++j) {
                const bool left = ((frame_ / std::max<int>(2, r_.every)) + j) & 1;
                burst(e, left ? 3.0f : float(W_ - 3), frand(20, H_ * 0.7f), left ? 0.0f : kPi, true);
            }
            break;
        case 10:
            for (auto& t : targets_) if (!t.dead && std::hypot(t.x - ox, t.y - oy) < 92) {
                arcs_.push_back({ox, oy, t.x, t.y, 8, tint_, rnd()});
                burst(e, t.x, t.y, -kPi / 2, false);
            }
            break;
        case 12: burst(e, px_, feet_ - 2, aim_, false); break;
        default: burst(e, ox, oy, aim_, false); break;
        }
    }

    // ---------------------------------------------------------------- bursts and kills
    static bool burst_empty(const gsp::VariantBurst& b) {
        return !b.blasts && !b.frags && !b.patch && !b.cash && !b.stun && !b.shake;
    }
    void add_smoke(float x, float y, float vx, float vy, float r, float grow, int life, std::uint8_t shade) {
        if (smokes_.size() >= 180) return;
        smokes_.push_back({x, y, vx, vy, r, grow, 0, life, shade});
    }
    void add_scorch(float x, float y, float r) {
        if (scorches_.size() >= 48) scorches_.erase(scorches_.begin());
        scorches_.push_back({x, y, r, 240, 240});
    }
    // forward: radial frags go along `a` instead (emitters aimed at something); spin: radial set rotated by `a`.
    void burst(const gsp::VariantBurst& b, float x, float y, float a, bool forward, bool spin = false) {
        if (b.blasts) {
            const float rad = std::min(float(b.radius), float(W_) * 0.42f);
            if (!b.radius || b.blasts == 1) {
                add_blast(x, y, 8.5f + 1.5f * float(std::min<int>(b.blasts, 6)), true, tint_);
            } else if (b.blasts >= 6 && b.radius >= 24) {
                // Concentric 3-layer mega-detonation (mirrors src/gsp/variants.cpp)!
                add_blast(x, y, 12.0f, true, tint_);
                blasts_.push_back({x, y, rad + 10.0f, 0, 22, false, true, tint_, rnd()});
                const int inner = (b.blasts - 1) / 3;
                const int outer = int(b.blasts) - 1 - inner;
                for (int i = 0; i < inner; ++i) {
                    const float q = a + float(i) * 2 * kPi / float(std::max(1, inner)) + 0.5f;
                    blasts_.push_back({x + std::cos(q) * rad * 0.5f, y + std::sin(q) * rad * 0.5f, 9.5f, -i - 1, 20, true, false, tint_, rnd()});
                }
                for (int i = 0; i < outer; ++i) {
                    const float q = a + float(i) * 2 * kPi / float(std::max(1, outer));
                    blasts_.push_back({x + std::cos(q) * rad, y + std::sin(q) * rad, 8.5f, -i * 2 - 2, 22, true, false, tint_, rnd()});
                }
            } else {
                for (int i = 0; i < b.blasts; ++i) {
                    const float q = a + float(i) * 2 * kPi / float(b.blasts);
                    blasts_.push_back({x + std::cos(q) * rad, y + std::sin(q) * rad, 8.5f, -i * 2, 20, true, false, tint_, rnd()});
                }
            }
        }
        if (b.frags) {
            const float cone = (b.cone ? b.cone : 50) * kPi / 180;
            const float sp = (b.fspeed ? b.fspeed : 20) / 4.0f;
            const int life = b.flife ? b.flife : 16;
            int aim_at = -1;
            if (b.dir == 4) {
                aim_at = nearest(x, y, 999);
                if (aim_at >= 0) arcs_.push_back({x, y, targets_[std::size_t(aim_at)].x, targets_[std::size_t(aim_at)].y, 7, tint_, rnd()});
            }
            for (int i = 0; i < b.frags; ++i) {
                const float t = b.frags > 1 ? float(i) / float(b.frags - 1) - 0.5f : 0.0f;
                float q;
                int d = b.dir;
                if (d == 0 && forward) d = 1;
                switch (d) {
                case 1: q = a + t * cone; break;
                case 2: q = a + kPi + t * cone; break;
                case 3: q = a + (i & 1 ? kPi / 2 : -kPi / 2) + t * cone * 0.5f; break;
                case 4: q = (aim_at >= 0 ? std::atan2(targets_[std::size_t(aim_at)].y - y, targets_[std::size_t(aim_at)].x - x) : a) + t * cone * 0.5f; break;
                case 5: q = std::atan2(H_ * 0.45f - y, W_ * 0.5f - x) + t * cone * 0.5f; break;
                default: q = (spin ? a : 0.0f) + float(i) * 2 * kPi / float(b.frags); break;
                }
                Shot s; s.kind = Pellet; s.x = x; s.y = y; s.vx = std::cos(q) * sp; s.vy = std::sin(q) * sp; s.life = life; s.col = tint_;
                shots_.push_back(s);
            }
        }
        if (b.patch) {
            if (patches_.size() >= 18) patches_.erase(patches_.begin());
            const int pl = std::min(140, int(b.patch) * 2);
            patches_.push_back({x, y, pl, pl, rnd()});
        }
        if (b.cash && (b.cash == 1 || rnd() % b.cash == 0)) cash_.push_back({x, y, -0.65f, 75});
        if (b.stun) {
            blasts_.push_back({x, y, 26.0f, 0, 18, false, true, 0x9fe8ffu, rnd()});
            for (auto& t : targets_) t.stun = std::max<int>(t.stun, b.stun);
        }
        if (b.shake) shake_ = std::max<int>(shake_, std::min<int>(16, b.shake));
    }
    void add_blast(float x, float y, float r, bool hurt, std::uint32_t col = 0) {
        blasts_.push_back({x, y, r, 0, 22, hurt, false, col, rnd()});
        add_scorch(x, y, r * 0.85f);
        // Billowing smoke plume + hot embers launched on detonation
        const int sp = r >= 10.0f ? 5 : 3;
        for (int i = 0; i < sp; ++i)
            add_smoke(x + frand(-r * 0.35f, r * 0.35f), y + frand(-r * 0.35f, r * 0.35f),
                      frand(-0.35f, 0.35f), -frand(0.25f, 0.75f), r * frand(0.32f, 0.55f), 0.13f, 26 + int(rnd() % 18), 64 + (rnd() % 36));
        const int em = r >= 10.0f ? 9 : 5;
        for (int i = 0; i < em; ++i) {
            const float a = frand(0, 2 * kPi), spd = frand(0.8f, 2.6f);
            spark(x, y, std::cos(a) * spd, std::sin(a) * spd - 0.5f, 14 + int(rnd() % 12), i % 3 == 0 ? 0xffffffu : i % 3 == 1 ? 0xffe060u : 0xff6a10u);
        }
        shake_ = std::max(shake_, r >= 11.0f ? 5 : 2);
    }
    void kill(Target& t, float x, float y, bool with_burst) {
        if (t.dead) return;
        t.dead = 24 + int(rnd() % 18); t.doom = -1;
        ++hits_;
        add_blast(t.x, t.y, t.heavy ? 10.5f : 7.0f, false, tint_);
        if (t.cd == -1) { cash_.push_back({t.x, t.y, -0.65f, 80}); t.cd = 0; }
        if (with_burst && !burst_empty(r_.kill)) burst(r_.kill, t.x, t.y, std::atan2(t.y - y, t.x - x), true);
        if (r_.burn) {
            if (patches_.size() >= 18) patches_.erase(patches_.begin());
            patches_.push_back({t.x, t.y + 3, 60, 60, rnd()});
        }
    }

    // ---------------------------------------------------------------- simulation
    void targets() {
        for (auto& t : targets_) {
            if (t.flash) --t.flash;
            if (t.pop) { --t.pop; continue; }
            if (t.dead) {
                if (--t.dead == 0) {
                    if (fam_ == F::Smart) { t.dead = 1; continue; }
                    const bool was_heavy = t.heavy;
                    const Target n = t.walker ? walker(int(rnd() % 5)) : Target{frand(14, float(W_ - 14)), t.y, t.vx, 0, 0, 0, 0, t.cd, -1, 14, false, was_heavy};
                    t = n; t.pop = 14;
                    sparkle_ring(t.x, t.y, 8, 0xffffffu);
                }
                continue;
            }
            if (t.doom >= 0) { if (t.doom-- == 0) kill(t, px_, chest(), false); continue; }
            if (t.stun) {
                --t.stun;
                if (frame_ % 6 == 0) spark(t.x + frand(-4, 4), t.y + frand(-4, 4), frand(-0.2f, 0.2f), -0.35f, 10, 0xb8f4ffu);
                continue;
            }
            if (t.walker) {
                if (fam_ == F::Smart) { t.x += std::sin(float(frame_ + int(t.y)) * 0.07f) * 0.3f; continue; }
                const float gx = fam_ == F::Turret ? turret_x_ : px_, gy = fam_ == F::Turret ? turret_y_ : (feet_ - 12);
                const float dx = gx - t.x, dy = gy - t.y, d = std::max(1.0f, std::hypot(dx, dy));
                const float sp = fam_ == F::Boots ? 0.55f : 0.42f;
                t.vx = t.vx * 0.9f + dx / d * sp * 0.1f; t.vy = t.vy * 0.9f + dy / d * sp * 0.1f;
                t.x += t.vx; t.y += t.vy;
                if (d < 7 && fam_ != F::Boots) { kill(t, t.x, t.y, false); hurt_ = 6; }
            } else {
                t.x += t.vx;
                if (t.x < 12 || t.x > W_ - 12) { t.vx = -t.vx; t.x = std::clamp(t.x, 12.0f, float(W_ - 12)); }
                t.y += t.vy; t.vy *= 0.85f;
            }
        }
    }
    void shots() {
        std::vector<Shot> cur, keep;
        cur.swap(shots_);
        keep.reserve(cur.size());
        for (auto& sr : cur) {
            if (sr.life <= 0) continue;
            Shot s = sr;
            ++s.age;
            if (s.kind == Shell) {
                const float q = float(s.age) / float(s.life);
                s.x = s.sx + (s.tx - s.sx) * q; s.y = s.sy + (s.ty - s.sy) * q;
                if (s.age % 2 == 0) {
                    const float z = 4 * 32 * q * (1 - q);
                    add_smoke(s.x, s.y - z, frand(-0.15f, 0.15f), -0.25f, 1.8f, 0.08f, 14, 125);
                    spark(s.x, s.y - z, frand(-0.3f, 0.3f), frand(-0.3f, 0.3f), 7, 0xffb040u);
                }
                if (s.age >= s.life) {
                    add_blast(s.tx, s.ty, 11.5f, true, s.col);
                    if (!burst_empty(r_.impact)) burst(r_.impact, s.tx, s.ty, -kPi / 2, false);
                    continue;
                }
                keep.push_back(s);
                continue;
            }
            if (s.curve != 0) {
                const float c = s.wave && (s.age / s.wave) % 2 ? -s.curve : s.curve;
                rotate(s, c);
            }
            if (s.home > 0 && !s.hostile) {
                const int t = nearest(s.x, s.y, 200);
                if (t >= 0) {
                    const float want = std::atan2(targets_[std::size_t(t)].y - s.y, targets_[std::size_t(t)].x - s.x);
                    float d = want - std::atan2(s.vy, s.vx);
                    while (d > kPi) d -= 2 * kPi;
                    while (d < -kPi) d += 2 * kPi;
                    rotate(s, std::clamp(d, -s.home, s.home));
                }
            }
            if (s.boomer && !s.back && s.age >= s.life / 2) s.back = true;
            if (s.back) {
                const float dx = px_ - s.x, dy = chest() - s.y, d = std::max(1.0f, std::hypot(dx, dy)), v = std::max(3.0f, std::hypot(s.vx, s.vy));
                s.vx = s.vx * 0.85f + dx / d * v * 0.15f; s.vy = s.vy * 0.85f + dy / d * v * 0.15f;
                if (d < 8) continue;
            }
            if (s.kind == Rocket) {
                const float v = std::hypot(s.vx, s.vy);
                if (v < 5.5f) { s.vx *= 1.05f; s.vy *= 1.05f; }
                if (s.age % 2 == 0) {
                    add_smoke(s.x - s.vx * 0.7f, s.y - s.vy * 0.7f, frand(-0.2f, 0.2f), -0.2f, 1.9f, 0.10f, 16, 130);
                    spark(s.x - s.vx, s.y - s.vy, frand(-0.4f, 0.4f), frand(-0.4f, 0.4f), 9, s.age & 2 ? 0xff9020u : 0xffe060u);
                }
            }
            if (s.burn && s.age % 3 == 0) spark(s.x, s.y, frand(-0.3f, 0.3f), -frand(0.2f, 0.6f), 8, 0xff7a10u);
            if (s.kind == Pod) { s.vx *= 0.965f; s.vy *= 0.965f; }
            s.x += s.vx; s.y += s.vy;
            const bool out = s.x < 3 || s.x > W_ - 3 || s.y < 3 || s.y > H_ - 3;
            if (out) {
                if (s.bounce > 0 && !s.hostile) {
                    --s.bounce;
                    if (s.x < 3 || s.x > W_ - 3) s.vx = -s.vx;
                    if (s.y < 3 || s.y > H_ - 3) s.vy = -s.vy;
                    s.x = std::clamp(s.x, 3.0f, float(W_ - 3)); s.y = std::clamp(s.y, 3.0f, float(H_ - 3));
                    for (int i = 0; i < 4; ++i) spark(s.x, s.y, frand(-1.4f, 1.4f), frand(-1.4f, 1.4f), 8, i & 1 ? 0xffffffu : s.col);
                } else {
                    if (!s.hostile && s.kind != Pellet) end_of(s);
                    continue;
                }
            }
            if (s.age >= s.life && !s.back) { if (!s.hostile && s.kind != Pellet) end_of(s); continue; }
            if (s.hostile) {
                if (fam_ == F::Shield && std::hypot(s.x - px_, s.y - chest()) < float(body_h_) * 0.55f + 5) {
                    ring_hit_ = 12;
                    if (r_.reflect) {
                        const int t = nearest(s.x, s.y, 999);
                        const float a = t >= 0 ? std::atan2(targets_[std::size_t(t)].y - s.y, targets_[std::size_t(t)].x - s.x) : -kPi / 2;
                        s.hostile = false; s.reflected = true; s.kind = Bullet; s.col = tint_; s.vx = std::cos(a) * 5; s.vy = std::sin(a) * 5; s.age = 0; s.life = 70;
                        sparkle_ring(s.x, s.y, 8, tint_);
                    } else {
                        for (int i = 0; i < 7; ++i) spark(s.x, s.y, frand(-1.8f, 1.8f), frand(-1.8f, 1.8f), 10, tint_);
                        if (!burst_empty(r_.kill)) burst(r_.kill, s.x, s.y, std::atan2(s.y - chest(), s.x - px_), true);
                        continue;
                    }
                } else if (std::hypot(s.x - px_, s.y - chest()) < 8) {
                    if (fam_ == F::ExtraMan && r_.rescue) {
                        saved_ = 40; flash_ = 8;
                        blasts_.push_back({px_, chest(), 36, 0, 20, false, true, 0xffd24au, rnd()});
                        if (!burst_empty(r_.impact)) burst(r_.impact, px_, chest(), -kPi / 2, false);
                        else sparkle_ring(px_, chest(), 20, 0xffd24au);
                    } else { hurt_ = 6; for (int i = 0; i < 5; ++i) spark(s.x, s.y, frand(-1, 1), frand(-1.5f, 0.2f), 8, 0xffb060u); }
                    continue;
                }
                keep.push_back(s);
                continue;
            }
            bool gone = false;
            for (auto* list : {&cur, &keep})
                for (auto& o : *list)
                    if (!gone && o.hostile && o.life > 0 && std::abs(o.x - s.x) < 3.5f && std::abs(o.y - s.y) < 3.5f) {
                        o.life = 0; o.hostile = false; gone = s.pierce <= 0;
                        for (int i = 0; i < 6; ++i) spark(o.x, o.y, frand(-1.5f, 1.5f), frand(-1.5f, 1.5f), 10, i & 1 ? 0xffffffu : 0xff8040u);
                    }
            for (std::size_t i = 0; i < targets_.size() && !gone; ++i) {
                auto& t = targets_[i];
                if (t.dead || t.pop || t.doom >= 0 || (s.hit >> (i & 31) & 1)) continue;
                const float hx = t.heavy ? 8.0f : 6.5f, hy = t.heavy ? 9.5f : 8.0f;
                if (std::abs(t.x - s.x) > hx || std::abs(t.y - s.y) > hy) continue;
                if (r_.knock) { const float v = std::max(0.1f, std::hypot(s.vx, s.vy)); t.vx += s.vx / v * r_.knock * 0.1f; t.vy += s.vy / v * r_.knock * 0.1f; }
                kill(t, s.x - s.vx, s.y - s.vy, true);
                if (s.kind == Pod) { add_blast(s.x, s.y, 10.0f, true, s.col); if (!burst_empty(r_.impact)) burst(r_.impact, s.x, s.y, std::atan2(s.vy, s.vx), false); gone = true; }
                else if (s.pierce > 0) { --s.pierce; s.hit |= 1u << (i & 31); }
                else gone = true;
            }
            if (!gone) keep.push_back(s);
        }
        keep.erase(std::remove_if(keep.begin(), keep.end(), [](const Shot& o) { return o.life <= 0; }), keep.end());
        keep.insert(keep.end(), shots_.begin(), shots_.end());
        shots_.swap(keep);
    }
    void end_of(const Shot& s) {
        if (s.kind == Pod || s.kind == Rocket) add_blast(s.x, s.y, s.kind == Pod ? 10.0f : 8.5f, true, s.col);
        if (!burst_empty(r_.impact)) burst(r_.impact, std::clamp(s.x, 4.0f, float(W_ - 4)), std::clamp(s.y, 4.0f, float(H_ - 4)), std::atan2(s.vy, s.vx), false);
    }
    void effects() {
        for (std::size_t i = 0, n = blasts_.size(); i < n; ++i) {
            const Blast b = blasts_[i];
            ++blasts_[i].age;
            if (b.age == 0 && !b.wave) {
                add_scorch(b.x, b.y, b.r * 0.8f);
                add_smoke(b.x, b.y, frand(-0.25f, 0.25f), -frand(0.3f, 0.65f), b.r * 0.45f, 0.12f, 24 + int(rnd() % 14), 72);
            }
            if (b.hurt && b.age + 1 >= 0 && b.age + 1 < 8)
                for (auto& t : targets_)
                    if (!t.dead && !t.pop && t.doom < 0 && std::hypot(t.x - b.x, t.y - b.y) < b.r + 3.5f) kill(t, b.x, b.y, false);
        }
        blasts_.erase(std::remove_if(blasts_.begin(), blasts_.end(), [](const Blast& b) { return b.age >= b.life; }), blasts_.end());
        for (auto& sm : smokes_) { sm.x += sm.vx; sm.y += sm.vy; sm.vx *= 0.96f; sm.vy -= 0.01f; sm.r += sm.grow; ++sm.age; }
        smokes_.erase(std::remove_if(smokes_.begin(), smokes_.end(), [](const Smoke& s) { return s.age >= s.life; }), smokes_.end());
        for (auto& sc : scorches_) --sc.life;
        scorches_.erase(std::remove_if(scorches_.begin(), scorches_.end(), [](const Scorch& s) { return s.life <= 0; }), scorches_.end());
        for (std::size_t i = 0, n = patches_.size(); i < n; ++i) {
            const Patch p = patches_[i];
            --patches_[i].life;
            if ((frame_ + int(p.seed)) % 3 == 0)
                spark(p.x + frand(-5, 5), p.y + frand(-2, 2), frand(-0.2f, 0.2f), -frand(0.4f, 1.1f), 11, rnd() & 1 ? 0xff9020u : 0xffe860u);
            if ((frame_ + int(p.seed)) % 7 == 0)
                add_smoke(p.x + frand(-3, 3), p.y - 3, frand(-0.18f, 0.18f), -frand(0.35f, 0.65f), 2.4f, 0.09f, 22, 68);
            for (auto& t : targets_)
                if (t.walker && !t.dead && !t.pop && std::hypot(t.x - p.x, t.y - p.y) < 7) kill(t, p.x, p.y, false);
        }
        patches_.erase(std::remove_if(patches_.begin(), patches_.end(), [](const Patch& p) { return p.life <= 0; }), patches_.end());
        for (auto& c : cash_) { c.y += c.vy; c.vy *= 0.97f; --c.life; }
        cash_.erase(std::remove_if(cash_.begin(), cash_.end(), [](const Cash& c) { return c.life <= 0; }), cash_.end());
        for (auto& s : sparks_) { s.x += s.vx; s.y += s.vy; s.vy += s.casing ? 0.14f : 0.05f; --s.life; }
        sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(), [](const Spark& s) { return s.life <= 0; }), sparks_.end());
        for (auto& g : ghosts_) --g.life;
        ghosts_.erase(std::remove_if(ghosts_.begin(), ghosts_.end(), [](const Ghost& g) { return g.life <= 0; }), ghosts_.end());
        for (auto& a : arcs_) --a.life;
        arcs_.erase(std::remove_if(arcs_.begin(), arcs_.end(), [](const Arc& a) { return a.life <= 0; }), arcs_.end());
        for (auto& mf : muzzles_) ++mf.age;
        muzzles_.erase(std::remove_if(muzzles_.begin(), muzzles_.end(), [](const MuzzleFlash& mf) { return mf.age >= mf.life; }), muzzles_.end());
        if (shots_.size() > 600) shots_.erase(shots_.begin(), shots_.begin() + std::ptrdiff_t(shots_.size() - 600));
        if (sparks_.size() > 900) sparks_.erase(sparks_.begin(), sparks_.begin() + std::ptrdiff_t(sparks_.size() - 900));
        if (blasts_.size() > 140) blasts_.erase(blasts_.begin(), blasts_.begin() + std::ptrdiff_t(blasts_.size() - 140));
    }
    static void rotate(Shot& s, float a) {
        const float c = std::cos(a), n = std::sin(a), x = s.vx * c - s.vy * n;
        s.vy = s.vx * n + s.vy * c; s.vx = x;
    }
    int nearest(float x, float y, float range) const {
        int best = -1; float bd = range;
        for (std::size_t i = 0; i < targets_.size(); ++i) {
            const auto& t = targets_[i];
            if (t.dead || t.pop || t.doom >= 0) continue;
            const float d = std::hypot(t.x - x, t.y - y);
            if (d < bd) { bd = d; best = int(i); }
        }
        return best;
    }
    int first_live() const { for (std::size_t i = 0; i < targets_.size(); ++i) if (!targets_[i].dead && !targets_[i].pop) return int(i); return -1; }
    int random_live() {
        int n = 0;
        for (const auto& t : targets_) n += !t.dead && !t.pop;
        if (!n) return -1;
        int k = int(rnd() % unsigned(n));
        for (std::size_t i = 0; i < targets_.size(); ++i) if (!targets_[i].dead && !targets_[i].pop && k-- == 0) return int(i);
        return -1;
    }
    void spark(float x, float y, float vx, float vy, int life, std::uint32_t c) { sparks_.push_back({x, y, vx, vy, life, life, c, false}); }
    void sparkle_ring(float x, float y, int n, std::uint32_t c) {
        for (int i = 0; i < n; ++i) { const float a = float(i) * 2 * kPi / float(n); spark(x, y, std::cos(a) * 1.7f, std::sin(a) * 1.7f, 16, i & 1 ? 0xffffffu : c); }
    }
    std::uint32_t rnd() { rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5; return rng_; }
    float frand(float a, float b) { return a + (b - a) * float(rnd() % 10000u) / 10000.0f; }

    // Fast deterministic 2D noise (0..1) for organic turbulent fireballs & smoke.
    static float hash2(int x, int y, std::uint32_t s) {
        std::uint32_t h = std::uint32_t(x) * 374761393u ^ std::uint32_t(y) * 668265263u ^ s * 2246822519u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return float((h ^ (h >> 16)) & 1023u) / 1023.0f;
    }
    static float vnoise(float x, float y, std::uint32_t s) {
        const int ix = int(std::floor(x)), iy = int(std::floor(y));
        const float fx = x - float(ix), fy = y - float(iy);
        const float ux = fx * fx * (3.0f - 2.0f * fx), uy = fy * fy * (3.0f - 2.0f * fy);
        const float a = hash2(ix, iy, s), b = hash2(ix + 1, iy, s);
        const float c = hash2(ix, iy + 1, s), d = hash2(ix + 1, iy + 1, s);
        return (a + (b - a) * ux) + ((c - a) + (a - b - c + d) * ux) * uy;
    }

    // ---------------------------------------------------------------- painting
    void put(int x, int y, std::uint32_t c) { if (x >= 0 && y >= 0 && x < W_ && y < H_) canvas_[std::size_t(y) * W_ + x] = c; }
    void blend(int x, int y, std::uint32_t c, int a) {
        if (x < 0 || y < 0 || x >= W_ || y >= H_ || a <= 0) return;
        if (a >= 256) { canvas_[std::size_t(y) * W_ + x] = c; return; }
        auto& d = canvas_[std::size_t(y) * W_ + x];
        auto ch = [&](int s) { return ((((c >> s) & 255u) * unsigned(a) + ((d >> s) & 255u) * unsigned(256 - a)) >> 8) << s; };
        d = ch(16) | ch(8) | ch(0);
    }
    void add_px(int x, int y, std::uint32_t c, int a) {
        if (x < 0 || y < 0 || x >= W_ || y >= H_ || a <= 0) return;
        auto& d = canvas_[std::size_t(y) * W_ + x];
        auto ch = [&](int s) {
            const unsigned v = ((d >> s) & 255u) + ((((c >> s) & 255u) * unsigned(a)) >> 8);
            return std::min(255u, v) << s;
        };
        d = ch(16) | ch(8) | ch(0);
    }
    void rect(int x0, int y0, int x1, int y1, std::uint32_t c) { for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) put(x, y, c); }
    void disc(float cx, float cy, float r, std::uint32_t c, int a = 256) {
        const int x0 = int(std::floor(cx - r)), x1 = int(std::ceil(cx + r)), y0 = int(std::floor(cy - r)), y1 = int(std::ceil(cy + r));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r) a >= 256 ? put(x, y, c) : blend(x, y, c, a);
    }
    void circle(float cx, float cy, float r, std::uint32_t c, int a = 256, float sy = 1.0f) {
        const int n = std::max(12, int(r * 6.3f));
        for (int i = 0; i < n; ++i) {
            const float q = float(i) * 2 * kPi / float(n);
            const int x = int(std::lround(cx + std::cos(q) * r)), y = int(std::lround(cy + std::sin(q) * r * sy));
            a >= 256 ? put(x, y, c) : blend(x, y, c, a);
        }
    }
    void line_add(float x0, float y0, float x1, float y1, std::uint32_t c, int a) {
        const int steps = std::max(1, int(std::ceil(std::hypot(x1 - x0, y1 - y0))));
        for (int i = 0; i <= steps; ++i) {
            const float q = float(i) / float(steps);
            add_px(int(std::lround(x0 + (x1 - x0) * q)), int(std::lround(y0 + (y1 - y0) * q)), c, a);
        }
    }
    static std::uint32_t mul(std::uint32_t c, int t256) {
        auto ch = [&](int s) { return std::min(255u, ((c >> s) & 255u) * unsigned(t256) >> 8) << s; };
        return ch(16) | ch(8) | ch(0);
    }
    static std::uint32_t lerp_px(std::uint32_t a, std::uint32_t b, float t) {
        const int k = std::clamp(int(t * 256.0f), 0, 256);
        auto ch = [&](int s) { return ((((a >> s) & 255u) * unsigned(256 - k) + ((b >> s) & 255u) * unsigned(k)) >> 8) << s; };
        return ch(16) | ch(8) | ch(0);
    }
    void dir_of(float a, int& dir, bool& mirror) const {
        static constexpr int kDir[8] = {9, 8, 6, 8, 9, 10, 12, 10};
        static constexpr bool kMir[8] = {true, true, false, false, false, false, false, true};
        int i = int(std::lround(a / (kPi / 4)));
        i = ((i % 8) + 8) % 8;
        dir = kDir[i]; mirror = kMir[i];
    }
    int torso_block() const {
        switch (fam_) {
        case F::Rifle: return 0;
        case F::Spread: case F::Shotgun: return 2;
        case F::Pod: case F::Lobber: return 3;
        case F::Rocket: return 4;
        case F::Saws: return 5;
        default: return 1;
        }
    }
    bool contestant(float x, float feet, int dir, bool mirror, int run_step) {
        std::fill(layer_.begin(), layer_.end(), kClear);
        if (!m_) return false;
        const int legs = run_step >= 0 ? character::find_frame(0, dir, 0, run_step % std::max(1, character::run_steps(dir))) : character::find_frame(1, dir, 0);
        const int torso = character::find_frame(2, dir, torso_block());
        const int X = int(std::lround(x)), Y = int(std::lround(feet)) - character::foot_row(*m_, dir);
        if (legs >= 0) character::draw_frame(*m_, chr_, pal_, legs, layer_, W_, H_, X, Y, 1, mirror, false);
        if (torso >= 0) character::draw_frame(*m_, chr_, pal_, torso, layer_, W_, H_, X, Y, 1, mirror);
        return true;
    }
    void composite(int mode, std::uint32_t c = 0, int a = 256) {
        for (int y = 0; y < H_; ++y)
            for (int x = 0; x < W_; ++x) {
                const std::size_t i = std::size_t(y) * W_ + x;
                const std::uint32_t p = layer_[i];
                if (p == kClear) {
                    if (mode == 0 && x > 0 && y > 0 && x < W_ - 1 && y < H_ - 1 &&
                        (layer_[i - 1] != kClear || layer_[i + 1] != kClear || layer_[i - W_] != kClear || layer_[i + W_] != kClear))
                        blend(x, y, 0xfff4c8u, 115);
                    continue;
                }
                if (mode == 0) canvas_[i] = p;
                else if (mode == 1) blend(x, y, c, a);
                else canvas_[i] = 0xffffffu;
            }
    }

    // Volumetric turbulent explosion (mirrors resident_effects.hlsl fire/plasma/smoke ramp).
    void paint_explosion(const Blast& b) {
        const float q = float(b.age) / float(b.life);
        const float grow = 1.0f - std::exp(-q * 7.5f);
        const float R = b.r * (0.42f + 0.72f * grow);
        const int x0 = std::max(0, int(std::floor(b.x - R - 2)));
        const int x1 = std::min(W_ - 1, int(std::ceil(b.x + R + 2)));
        const int y0 = std::max(0, int(std::floor(b.y - R - 2)));
        const int y1 = std::min(H_ - 1, int(std::ceil(b.y + R + 2)));
        const float heat = std::max(0.0f, 1.0f - q * 1.12f);
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const float dx = float(x) - b.x, dy = float(y) - b.y;
                const float dist = std::hypot(dx, dy);
                if (dist > R + 1.5f) continue;
                const float n = vnoise(dx * 0.28f + 5.0f, dy * 0.28f - q * 3.5f, b.seed);
                const float edge = R * (0.72f + 0.48f * n);
                if (dist > edge) continue;
                const float radial = 1.0f - dist / std::max(1.0f, edge);
                const float temp = std::clamp(radial * 1.25f * heat + n * 0.28f * heat, 0.0f, 1.0f);
                std::uint32_t col;
                int alpha = 256;
                if (temp > 0.78f) col = lerp_px(0xfff4a8u, 0xffffffu, (temp - 0.78f) / 0.22f);
                else if (temp > 0.50f) col = lerp_px(0xff7a12u, 0xfff078u, (temp - 0.50f) / 0.28f);
                else if (temp > 0.26f) col = lerp_px(0x9a1c0cu, 0xff6810u, (temp - 0.26f) / 0.24f);
                else {
                    col = lerp_px(0x282426u, 0x7c1c0cu, temp / 0.26f);
                    alpha = int(std::clamp(radial * 2.2f * (1.0f - q * 0.65f), 0.0f, 1.0f) * 230.0f);
                }
                if (b.col && temp > 0.35f && temp < 0.78f) col = lerp_px(col, b.col, 0.24f);
                if (q > 0.65f) alpha = int(float(alpha) * (1.0f - (q - 0.65f) / 0.35f));
                blend(x, y, col, alpha);
            }
        }
        // Hot expanding rim flash early in the blast
        if (q < 0.45f) circle(b.x, b.y, R * 0.95f, 0xffd060u, int((0.45f - q) * 380.0f));
    }

    // Roaring multi-layered ground fire patch (dancing tongues + glowing base).
    void paint_fire_patch(const Patch& p) {
        const float fade = std::min(1.0f, float(p.life) / 22.0f);
        const float rx = 6.5f, h = 10.5f;
        const int x0 = std::max(0, int(std::floor(p.x - rx))), x1 = std::min(W_ - 1, int(std::ceil(p.x + rx)));
        const int y0 = std::max(0, int(std::floor(p.y - h))), y1 = std::min(H_ - 1, int(std::ceil(p.y + 3)));
        const float t = float(frame_) * 0.22f;
        // Charred glowing ember bed
        disc(p.x, p.y + 0.5f, 5.2f * fade, 0x3a1208u, int(150 * fade));
        for (int y = y0; y <= y1; ++y) {
            const float up = std::clamp((p.y + 2.0f - float(y)) / h, 0.0f, 1.0f);
            for (int x = x0; x <= x1; ++x) {
                const float nx = std::abs(float(x) - p.x) / std::max(1.0f, rx * (1.0f - up * 0.62f));
                if (nx > 1.0f) continue;
                const float n = vnoise(float(x) * 0.42f, float(y) * 0.35f + t, p.seed);
                const float flame = (1.0f - nx * nx) * (1.0f - up * 0.72f) * (0.55f + 0.75f * n) * fade;
                if (flame < 0.20f) continue;
                std::uint32_t c = flame > 0.72f ? 0xfff8c0u : flame > 0.48f ? 0xffb828u : flame > 0.30f ? 0xff540cu : 0xa01808u;
                blend(x, y, c, int(std::min(1.0f, flame * 1.45f) * 240.0f));
            }
        }
    }

    // Soft billowing smoke puff with turbulent edges.
    void paint_smoke(const Smoke& sm) {
        const float q = float(sm.age) / float(sm.life);
        const float alpha_env = (q < 0.18f ? q / 0.18f : (1.0f - (q - 0.18f) / 0.82f));
        const int base_a = int(alpha_env * 145.0f);
        if (base_a <= 4) return;
        const std::uint32_t c = (std::uint32_t(sm.shade) << 16) | (std::uint32_t(sm.shade) << 8) | std::uint32_t(std::min(255, int(sm.shade) + 8));
        const int x0 = std::max(0, int(std::floor(sm.x - sm.r))), x1 = std::min(W_ - 1, int(std::ceil(sm.x + sm.r)));
        const int y0 = std::max(0, int(std::floor(sm.y - sm.r))), y1 = std::min(H_ - 1, int(std::ceil(sm.y + sm.r)));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float d = std::hypot(float(x) - sm.x, float(y) - sm.y) / std::max(0.5f, sm.r);
                if (d >= 1.0f) continue;
                const float fall = (1.0f - d * d);
                blend(x, y, c, int(float(base_a) * fall));
            }
    }

    void paint() {
        // Directional camera shake proportional to shake_
        const int amp = shake_ >= 10 ? 3 : shake_ >= 5 ? 2 : shake_ > 0 ? 1 : 0;
        const int sx = amp ? int(rnd() % unsigned(amp * 2 + 1)) - amp : 0;
        const int sy = amp ? int(rnd() % unsigned(amp * 2 + 1)) - amp : 0;

        // Collect dynamic lights (explosions, ground fire, muzzle flashes) for studio floor illumination.
        std::vector<Light> lights;
        lights.reserve(24);
        for (const auto& b : blasts_) {
            if (b.age < 0 || b.wave || lights.size() >= 14) continue;
            const float q = float(b.age) / float(b.life);
            if (q < 0.7f) lights.push_back({b.x, b.y, b.r * 2.6f, b.col ? lerp_px(0xff9030u, b.col, 0.3f) : 0xff9030u, int((1.0f - q) * 140.0f)});
        }
        for (const auto& p : patches_) {
            if (lights.size() >= 20) break;
            const int flk = 72 + int((p.seed + frame_ * 13u) % 28u);
            lights.push_back({p.x, p.y, 20.0f, 0xff7018u, flk});
        }
        for (const auto& mf : muzzles_) {
            if (lights.size() >= 23) break;
            lights.push_back({mf.x, mf.y, mf.r * 3.0f, 0xffd060u, 110});
        }

        // Studio floor: recessed dark steel tiles, hazard range strips, contestant spotlight + dynamic lights.
        for (int y = 0; y < H_; ++y) {
            const bool hazard = (y >= 11 && y <= 13) || (y >= H_ - 5 && y <= H_ - 3);
            for (int x = 0; x < W_; ++x) {
                const int gx = x + sx, gy = y + sy;
                std::uint32_t c = ((gx / 16 + gy / 16) & 1) ? 0x0d1520u : 0x0a111au;
                if (gx % 16 == 0 || gy % 16 == 0) c = 0x152230u;
                else if (gx % 16 == 1 || gy % 16 == 1) c = 0x070c12u;
                if (hazard) c = ((gx + gy) / 4 & 1) ? 0x483812u : 0x14181eu;
                const float d = std::hypot(float(x) - px_, (float(y) - (feet_ - 10)) * 1.35f);
                if (d < 56) c = mul(c, 256 + int((56 - d) * 2.3f));
                // Overhead arena range light
                const float d2 = std::hypot(float(x) - W_ * 0.5f, (float(y) - H_ * 0.32f) * 1.2f);
                if (d2 < 46) c = mul(c, 256 + int((46 - d2) * 1.2f));
                canvas_[std::size_t(y) * W_ + x] = c;
            }
        }
        // Apply dynamic floor lights (fast bounding-box additive pass).
        for (const auto& L : lights) {
            const int x0 = std::max(0, int(L.x - L.r)), x1 = std::min(W_ - 1, int(L.x + L.r));
            const int y0 = std::max(0, int(L.y - L.r)), y1 = std::min(H_ - 1, int(L.y + L.r));
            const float inv = 1.0f / std::max(1.0f, L.r);
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const float d = std::hypot(float(x) - L.x, float(y) - L.y) * inv;
                    if (d >= 1.0f) continue;
                    const float fall = (1.0f - d) * (1.0f - d);
                    add_px(x, y, L.col, int(float(L.intensity) * fall));
                }
        }
        // Charred floor scorch craters from explosions.
        for (const auto& sc : scorches_) {
            const int a = int(float(sc.life) / float(sc.max_life) * 125.0f);
            disc(sc.x, sc.y, sc.r, 0x050608u, a);
            disc(sc.x, sc.y, sc.r * 0.55f, 0x020203u, a);
        }
        // Lobber landing reticles on the floor so you see the exact strike zone.
        for (const auto& s : shots_) if (s.kind == Shell) {
            const float q = float(s.age) / float(s.life);
            circle(s.tx, s.ty, 4.0f + (1.0f - q) * 4.0f, s.col, 130, 0.7f);
            put(int(s.tx), int(s.ty), 0xffffffu);
        }
        // Roaring ground fire patches.
        for (const auto& p : patches_) paint_fire_patch(p);

        // Targets: gallery bullseyes, armored heavies, and studio crash-test bots.
        for (const auto& t : targets_) {
            if (t.dead) continue;
            const int x = int(std::lround(t.x)), y = int(std::lround(t.y));
            if (t.pop) { if (t.pop & 2) disc(float(x), float(y), 4.5f, 0xffffffu, 170); continue; }
            const bool fl = (t.flash & 2) != 0;
            const bool ice = t.stun > 0;
            disc(float(x), float(y) + (t.walker ? 7.5f : 11.0f), t.heavy ? 5.5f : 3.8f, 0x02050au, 125);
            if (!t.walker) {
                rect(x, y + 5, x + 1, y + 10, 0x6a5a40u); rect(x - 2, y + 10, x + 3, y + 11, 0x4a3e2cu);
                const float rad = t.heavy ? 6.5f : 5.0f;
                if (t.heavy) circle(float(x), float(y), rad + 1.2f, 0xffd24au, 210);
                disc(float(x), float(y), rad, fl ? 0xffffffu : ice ? 0x9fe8ffu : 0xe8e8e0u);
                disc(float(x), float(y), rad * 0.72f, fl ? 0xffffffu : ice ? 0x4aa8d8u : 0xd02828u);
                disc(float(x), float(y), rad * 0.44f, fl ? 0xffffffu : ice ? 0x9fe8ffu : 0xe8e8e0u);
                disc(float(x), float(y), 1.1f, fl ? 0xffffffu : ice ? 0x4aa8d8u : 0xd02828u);
            } else {
                const int st = (frame_ / 8 + x) & 1;
                const std::uint32_t body = fl ? 0xffffffu : ice ? 0x9fe8ffu : 0xe0a020u, dark = ice ? 0x4aa8d8u : 0x6a4a10u;
                rect(x - 2, y + 3, x, y + 7 - st, dark); rect(x + 1, y + 3, x + 3, y + 6 + st, dark);
                rect(x - 3, y - 3, x + 4, y + 4, body); rect(x, y - 3, x + 4, y, dark);
                rect(x - 4, y - 2, x - 3, y + 2, body); rect(x + 4, y - 2, x + 5, y + 2, body);
                disc(float(x) + 0.5f, float(y) - 6, 2.5f, body);
                put(x - 1, y - 6, 0x101010u); put(x + 2, y - 6, 0x101010u);
            }
            if (ice) {   // shimmering crystalline frost shell
                circle(float(x), float(y), t.heavy ? 7.5f : 6.0f, 0xb8f4ffu, 180);
                put(x - 3, y - 4, 0xffffffu); put(x + 3, y - 2, 0xffffffu);
            }
        }
        // Shell shadows.
        for (const auto& s : shots_) if (s.kind == Shell) disc(s.x, s.y + 1, 2.2f, 0x050a10u, 150);
        // Deployed animated Smash TV Turret (real RLE pixel-art sprite sheet + Ultra aura + rotating head + live beams!).
        if (fam_ == F::Turret && v_ >= gsp::kFirstTurretVariant && v_ < gsp::kFirstTurretVariant + gsp::kTurretTypeCount) {
            const int ttype = int(v_ - gsp::kFirstTurretVariant);
            const auto& vis = gsp::turret_pack::kTurretVisual[ttype];
            const int tx = int(std::lround(turret_x_)), ty = int(std::lround(turret_y_)) - turret_deploy_ / 2;
            auto blit_demo = [&](const gsp::turret_pack::RleFrame& fr, int ox, int oy, int sh_mode = 0) {
                const std::uint8_t* ptr = gsp::turret_pack::kRleBlob + fr.offset;
                const std::uint8_t* end = ptr + fr.length;
                int idx = 0, tot = int(fr.w) * int(fr.h);
                while (ptr + 1 < end && idx < tot) {
                    int run = ptr[0]; std::uint8_t rp = ptr[1]; ptr += 2;
                    if (!rp) { idx += run; continue; }
                    if ((sh_mode == 2 && rp != 1) || (sh_mode == 3 && rp == 1)) { idx += run; continue; }
                    const std::uint8_t mp = (rp >= 16 && rp < 22) ? std::uint8_t(16 + vis.accent_slot * 6 + (rp - 16)) : rp;
                    const std::uint32_t col = gsp::turret_pack::kPalettes[vis.pal_bank][mp] & 0xffffffu;
                    while (run-- > 0 && idx < tot) {
                        const int lx = idx % fr.w, ly = idx / fr.w; ++idx;
                        if (rp == 1) blend(ox + lx, oy + ly, 0x0a0a12u, 130);
                        else put(ox + lx, oy + ly, col);
                    }
                }
            };
            // Sniper Perch crimson targeting laser sightline + target lock diamond!
            if (ttype == 11) {
                const int tg = first_live();
                if (tg >= 0) {
                    const float x1 = targets_[std::size_t(tg)].x, y1 = targets_[std::size_t(tg)].y;
                    const int steps = std::max(1, int(std::hypot(x1 - float(tx), y1 - float(ty - 3))));
                    for (int s = 6; s < steps; s += 2) {
                        const float f = float(s) / float(steps);
                        add_px(int(float(tx) + (x1 - float(tx)) * f), int(float(ty - 3) + (y1 - float(ty - 3)) * f), 0xff2820u, 170);
                    }
                    const int ix = int(x1), iy = int(y1);
                    put(ix - 2, iy, 0xff2820u); put(ix + 2, iy, 0xff2820u);
                    put(ix, iy - 2, 0xff2820u); put(ix, iy + 2, 0xff2820u);
                    put(ix, iy, 0xffffffu);
                }
            }
            // Live laser / rail / solar beams & dual-strand jagged chain lightning during active fire!
            const bool is_beam = (ttype == 4 || ttype == 11 || ttype == 15 || ttype == 18 || ttype == 21 || ttype == 23);
            if (is_beam && !muzzles_.empty()) {
                const int arms = (ttype == 23) ? 4 : ((ttype == 18 || ttype == 21) ? 2 : 1);
                const bool jagged = (ttype == 4 || ttype == 15 || ttype == 21);
                for (int arm = 0; arm < arms; ++arm) {
                    const float a = (ttype == 23) ? (turret_ang_ + arm * kPi * 0.5f) : turret_ang_;
                    const float off = (arms == 2) ? (arm == 0 ? -3.0f : 3.0f) : 0.0f;
                    const float sx = turret_x_ - std::sin(a) * off, sy = turret_y_ - 3.0f + std::cos(a) * off;
                    for (int s = 8; s < 95; ++s) {
                        const float jx = jagged ? float(((s * 17 + frame_ * 13) % 5) - 2) : 0.0f;
                        const float jy = jagged ? float(((s * 29 + frame_ * 7) % 5) - 2) : 0.0f;
                        const int bx = int(sx + std::cos(a) * float(s) + jx);
                        const int by = int(sy + std::sin(a) * float(s) + jy);
                        put(bx, by, 0xffffffu);
                        add_px(bx + 1, by, tint_, 190); add_px(bx - 1, by, tint_, 190);
                        add_px(bx, by + 1, tint_, 190); add_px(bx, by - 1, tint_, 190);
                        if (jagged && (s & 1) == 0) {
                            const int jx2 = ((s * 31 + frame_ * 19) % 7) - 3;
                            const int jy2 = ((s * 23 + frame_ * 11) % 7) - 3;
                            add_px(int(sx + std::cos(a) * float(s)) + jx2, int(sy + std::sin(a) * float(s)) + jy2, tint_, 150);
                        }
                    }
                }
            }
            const int ba = (frame_ / (tier_ >= 4 ? 3 : 5)) & 3;
            const auto& bfr = gsp::turret_pack::kBaseFrames[vis.base_kind * gsp::turret_pack::kBaseAnimFrames + ba];
            if (tier_ >= 4) {
                blit_demo(bfr, tx - bfr.w / 2, ty - bfr.h / 2 + 2, 2);
                const auto& afr = gsp::turret_pack::kFxFrames[gsp::turret_pack::kFxUltraAuraStart + ((frame_ / 4) & 3)];
                blit_demo(afr, tx - afr.w / 2, ty - afr.h / 2 + 4, 0);
                blit_demo(bfr, tx - bfr.w / 2, ty - bfr.h / 2 + 2, 3);
            } else {
                blit_demo(bfr, tx - bfr.w / 2, ty - bfr.h / 2 + 2, 1);
            }
            float deg = turret_ang_ * 180.0f / kPi;
            while (deg < 0) deg += 360.0f;
            const int ai = (int((deg + 11.25f) * 16.0f / 360.0f)) & 15;
            const int ha = !muzzles_.empty() ? 1 : ((frame_ / 4) & 3);
            const auto& hfr = gsp::turret_pack::kHeadFrames[(vis.head_kind * gsp::turret_pack::kHeadAngles + ai) * gsp::turret_pack::kHeadAnimFrames + ha];
            blit_demo(hfr, tx - hfr.w / 2, ty - hfr.h / 2 - 3, 0);
        }
        // After-images (boots), the clone, the contestant.
        for (const auto& g : ghosts_)
            if (contestant(g.x, g.feet, g.dir, g.mirror, g.legs)) composite(1, tint_, g.life * 7);
        int dir; bool mir;
        const bool running = fam_ == F::Boots;
        dir_of(running ? std::atan2(run_vy_, run_vx_) : fam_ == F::Saws || fam_ == F::Shield || fam_ == F::Smart || fam_ == F::Boots || fam_ == F::Turret ? kPi / 2 : aim_, dir, mir);
        if (fam_ == F::ExtraMan && r_.clone) {
            int cd; bool cm; dir_of(mirror_angle(aim_), cd, cm);
            if (contestant(float(W_) - px_, feet_, cd, cm, -1)) composite(1, 0x9fd8ffu, 150 + int(40 * std::sin(frame_ * 0.1f)));
        }
        disc(px_, feet_ + 1, 6, 0x050a10u, 130);
        if (contestant(px_, feet_, dir, mir, running ? frame_ / 4 : -1)) {
            for (int y = 0; y < H_; ++y) {
                bool any = false;
                for (int x = 0; x < W_ && !any; ++x) any = layer_[std::size_t(y) * W_ + x] != kClear;
                if (any) { body_h_ = std::clamp(int(feet_) - y, 12, 80); break; }
            }
            composite((hurt_ & 2) || (saved_ & 4) ? 2 : 0);
        } else rect(int(px_) - 4, int(feet_) - 30, int(px_) + 4, int(feet_), 0xc0c0c0u);

        // Shield ring with energy shimmer.
        if (fam_ == F::Shield) {
            const float R = float(body_h_) * 0.55f + 4 + std::sin(frame_ * 0.2f) * 0.8f;
            circle(px_, chest(), R, ring_hit_ ? 0xffffffu : tint_, 256, 1.05f);
            circle(px_, chest(), R + 1.2f, tint_, 130, 1.05f);
            circle(px_, chest(), R - 1.2f, 0xffffffu, 75, 1.05f);
            for (int i = 0; i < 4; ++i) { const float q = frame_ * 0.14f + i * kPi * 0.5f; disc(px_ + std::cos(q) * R, chest() + std::sin(q) * R * 1.05f, 1.1f, 0xffffffu); }
        }
        // Saws (orbit + thrown).
        for (const auto& p : saw_pos_) saw(p.first, p.second);
        // Helper satellite.
        if (fam_ == F::Helper) {
            for (int i = 1; i < 7; ++i) {
                const float a = drone_a_ - i * 0.12f;
                blend(int(px_ + std::cos(a) * 22), int(chest() - 6 + std::sin(a) * 13), tint_, 210 - i * 28);
            }
            disc(dx_, dy_, 3.3f, tint_); disc(dx_ - 0.8f, dy_ - 0.8f, 1.3f, 0xffffffu);
            if (frame_ % 10 < 5) put(int(dx_), int(dy_) + 3, 0xffffffu);
        }
        // Directional muzzle flashes (bright cone + hot core).
        for (const auto& mf : muzzles_) {
            const float q = 1.0f - float(mf.age) / float(mf.life);
            const float r = mf.r * (0.6f + 0.5f * q);
            disc(mf.x + std::cos(mf.ang) * 2, mf.y + std::sin(mf.ang) * 2, r * 0.55f, 0xffffffu, int(230 * q));
            for (int ray = -2; ray <= 2; ++ray) {
                const float ra = mf.ang + float(ray) * 0.22f;
                const float len = r * (ray == 0 ? 1.25f : 0.85f);
                line_add(mf.x, mf.y, mf.x + std::cos(ra) * len, mf.y + std::sin(ra) * len, ray == 0 ? 0xfff8b0u : 0xff9020u, int(220 * q));
            }
        }
        // Shots with glowing cores and trails.
        for (const auto& s : shots_) {
            const int x = int(std::lround(s.x)), y = int(std::lround(s.y));
            switch (s.kind) {
            case Bullet:
                for (int i = 1; i <= 3; ++i) disc(s.x - s.vx * 0.45f * float(i), s.y - s.vy * 0.45f * float(i), 1.4f - 0.3f * float(i), s.col, 210 - i * 50);
                disc(s.x, s.y, 2.0f, s.col); disc(s.x, s.y, 1.0f, 0xffffffu);
                break;
            case Rocket: {
                const float v = std::max(0.1f, std::hypot(s.vx, s.vy)), ux = s.vx / v, uy = s.vy / v;
                for (int i = 0; i < 6; ++i) disc(s.x - ux * i, s.y - uy * i, i == 0 ? 1.5f : 1.1f, i == 0 ? 0xffffffu : s.col);
                disc(s.x - ux * 6, s.y - uy * 6, 1.7f, frame_ & 2 ? 0xffe860u : 0xff6010u);
                break;
            }
            case Pod: disc(s.x, s.y, 2.4f, s.col); put(x, y - 1, (s.age / 3) & 1 ? 0xff3020u : 0xffffffu); break;
            case Shell: {
                const float q = float(s.age) / float(s.life), z = 4 * 32 * q * (1 - q);
                disc(s.x, s.y - z, 2.5f, s.col); put(int(s.x) - 1, int(s.y - z) - 1, 0xffffffu);
                break;
            }
            case Pellet: disc(s.x, s.y, 1.3f, s.col); put(x, y, 0xffffffu); blend(int(s.x - s.vx * 0.8f), int(s.y - s.vy * 0.8f), s.col, 140); break;
            case Ball: disc(s.x, s.y, 2.5f, 0x401010u); disc(s.x, s.y, 2.0f, s.age & 4 ? 0xff8040u : s.col); put(x - 1, y - 1, 0xffffffu); break;
            default: break;
            }
        }
        // Billowing smoke layer (behind bright fireball cores, over sprites & shots).
        for (const auto& sm : smokes_) paint_smoke(sm);

        // Jagged crackling lightning / seeker arcs.
        for (const auto& a : arcs_) {
            const int segs = 5;
            float lx = a.x0, ly = a.y0;
            for (int i = 1; i <= segs; ++i) {
                const float q = float(i) / float(segs);
                float nx = a.x0 + (a.x1 - a.x0) * q, ny = a.y0 + (a.y1 - a.y0) * q;
                if (i < segs) {
                    const float j = (hash2(i, frame_, a.seed) - 0.5f) * 9.0f;
                    nx += j; ny -= j * 0.7f;
                }
                line_add(lx, ly, nx, ny, a.col, 180);
                line_add(lx, ly, nx, ny, 0xffffffu, 220);
                lx = nx; ly = ny;
            }
        }
        // Volumetric explosions and shockwave rings.
        for (const auto& b : blasts_) {
            if (b.age < 0) continue;
            if (b.wave) {
                const float q = float(b.age) / float(b.life);
                const float r = b.r * q;
                circle(b.x, b.y, r, b.col ? b.col : 0xffffffu, int(256 * (1 - q)) + 30);
                circle(b.x, b.y, r - 1.2f, 0xffe880u, int(190 * (1 - q)));
                continue;
            }
            paint_explosion(b);
        }
        // Cash: a green bill rising with a twinkle.
        for (const auto& c : cash_) {
            const int x = int(c.x), y = int(c.y);
            rect(x - 3, y - 2, x + 4, y + 2, 0x3ddc84u); rect(x - 2, y - 1, x + 3, y + 1, 0x1f8a4cu); put(x, y - 1, 0xe8ffe8u); put(x, y, 0xe8ffe8u);
            if ((c.life / 4) & 1) put(x + 4, y - 3, 0xffffffu);
        }
        // Sparks, embers, and tumbling brass casings.
        for (const auto& s : sparks_) {
            const int x = int(std::lround(s.x)), y = int(std::lround(s.y));
            if (s.casing) {
                put(x, y, s.c);
                put(x + ((frame_ + s.life) & 1), y, 0xfff0a0u);
            } else {
                add_px(x, y, s.c, std::min(256, 70 + s.life * 16));
            }
        }
        if (flash_) for (auto& c : canvas_) c = blend_px(c, 0xffffffu, flash_ * 17);
    }
    static std::uint32_t blend_px(std::uint32_t d, std::uint32_t c, int a) {
        a = std::clamp(a, 0, 256);
        auto ch = [&](int s) { return ((((c >> s) & 255u) * unsigned(a) + ((d >> s) & 255u) * unsigned(256 - a)) >> 8) << s; };
        return ch(16) | ch(8) | ch(0);
    }
    void saw(float cx, float cy) {
        const float spin = frame_ * 0.55f;
        disc(cx, cy, 3.4f, 0xb8c0c8u);
        for (int i = 0; i < 8; ++i) {
            const float a = spin + float(i) * kPi / 4;
            put(int(std::lround(cx + std::cos(a) * 4.5f)), int(std::lround(cy + std::sin(a) * 4.5f)), i & 1 ? 0xffffffu : tint_);
        }
        disc(cx, cy, 1.3f, 0x404850u);
        blend(int(cx) - 1, int(cy) - 2, 0xffffffu, 220);
    }

    // ---------------------------------------------------------------- state
    std::uint16_t v_ = 0xffff;
    gsp::VariantRecipe r_{};
    F fam_ = F::Rifle;
    int tier_ = 1;
    std::uint32_t tint_ = 0xffffffu, rng_ = 1;
    const gsp::Machine* m_ = nullptr;
    int chr_ = 0, style_ = 0, W_ = 0, H_ = 0;
    std::array<std::uint32_t, 64> pal_{};
    std::vector<std::uint32_t> canvas_, layer_;
    unsigned long long last_ms_ = 0;
    double acc_ = 0;
    int body_h_ = 26, frame_ = 0, hits_ = 0, lives_ = 0, shake_ = 0, flash_ = 0, hurt_ = 0, saved_ = 0, ring_hit_ = 0;
    float aim_dist_ = 0, px_ = 0, feet_ = 0, aim_ = 0, run_vx_ = 1, run_vy_ = 0, lap_ = 0;
    float saw_spin_ = 0, spiral_ = 0, drone_a_ = 0, dx_ = 0, dy_ = 0, thrown_dir_ = 0;
    float turret_x_ = 0, turret_y_ = 0, turret_ang_ = 0;
    int turret_deploy_ = 0, turret_phase_ = 0;
    int thrown_age_ = -1, thrown_slot_ = 0;
    std::vector<Shot> shots_;
    std::vector<Target> targets_;
    std::vector<Blast> blasts_;
    std::vector<Smoke> smokes_;
    std::vector<Scorch> scorches_;
    std::vector<Patch> patches_;
    std::vector<Cash> cash_;
    std::vector<Spark> sparks_;
    std::vector<Ghost> ghosts_;
    std::vector<Arc> arcs_;
    std::vector<MuzzleFlash> muzzles_;
    std::vector<std::pair<float, float>> saw_pos_;
};

}  // namespace stv::host
