#pragma once
// Smash TV achievements (docs/ACHIEVEMENTS_DESIGN.md, docs/recomp-achievements.json).
// Host observer only: reads guest RAM, object lifecycle events and pickup
// notifications. It never writes machine state, never alters timing, and the
// reference/automated/online runs never feed it. Ids are persisted and sent to
// RecompLauncher as event names: never renumber or rename them.
//
// Retail L8 bindings (all already used by other verified host owners):
//   GAMSTATE 010865A0, BAKMODS 010DD4E0 (scene.hpp)
//   CIRCUIT 010EB610 (0-based), WAVE 010EB630 (1-based room) (enhance.cpp, stage_audit)
//   P1DATA 01086220 / P2DATA 010863E0, PLIVES +140h (ROBO.EQU; win_main lives reads)
//   PLYROBJS 010DD780 torso object per player, object X +70h, width +F0h, camera X 01000280
//   OBJLST head 01000040 (scene.hpp close_orphan_buyin_window): live object list
//   Object ids (ROBO.EQU): CLSPLYR|TYPPLBL|SUB* 4201..4206 player shots, TYPPRSM 4D00 saw
//   blades, TYPLSR 4F00 orbiting laser, TYPPLYR|SUBRNG1/2 4103/4104 force-field rings,
//   TYPICON 0C00|sub: SUBKEY 08, SUBPZ1..3 0B..0D, SUBCSH/SUBCSHI 0E/0F.
//   SHOTS.ASM SENDCRNR / TPZ: a collected key, prize or cash retags its icon to CLSNEUT|TYPNEUT.
#include "stv/gsp/machine.hpp"
#include "stv/gsp/object_lifecycle.hpp"
#include "stv/gsp/scene.hpp"
#include "stv/gsp/variants.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace stv::host {

struct AchievementDef {
    std::uint16_t id;
    const char* event;      // RecompLauncher code event name
    const char* title;
    const char* description;
    std::uint8_t points;    // 5 / 10 / 25 / 50 / 100
    bool wide;              // Widescreen (enhanced_l8_16_9) only
};
// Generated achievements (ids 57..106): kind 0 = coded in AchievementTracker. The arsenal goals count
// variety (different variants grabbed or used, families, tiers), single-game hauls and body counts,
// never one specific variant: with 300 variants no single one can be a fair target.
enum class AchievementKind : std::uint8_t {
    Coded, Grab, Kills, FamilyAll, FamilyKills, Distinct, UltraSeen, TierAll, VariantKills, RunPickups, RunUltras,
    TierSeen,          // arg tier: different variants of that tier grabbed
    KilledWith,        // different variants that scored at least one kill
    Mastered,          // arg kills: different variants with at least that many kills
    FamiliesSeen,      // families with at least one variant grabbed
    FamiliesComplete,  // families with every variant grabbed
    FamilyKillsEach,   // the lowest kill count over all families
    RunFamilies,       // different families grabbed in this game
    RunTierKills,      // arg tier: kills in this game with variants of that tier or higher
};
struct AchievementRule { std::uint8_t kind; std::uint16_t arg; std::uint32_t need; };

// 106 achievements worth 1000 points: tools/variant_catalog/catalog.py (ids 1..56 are the originals).
#include "stv/host/achievements_table.inc"
// Weapon families credited for a kill.
enum class KillWeapon : std::uint8_t { Rifle, Spread, Pods, Lobber, Rockets, Blades, Laser, ForceField, SmartBomb, Count };

namespace achievement_detail {
inline constexpr double kFrameHz = 8000000.0 / (506.0 * 289.0);    // machine.hpp SCREEN_W/H at 8 MHz
inline constexpr std::uint64_t frames_for_seconds(double s) { return std::uint64_t(s * kFrameHz); }
inline constexpr std::uint64_t kHalfHour = frames_for_seconds(30 * 60);
inline constexpr std::uint64_t kTwoHours = frames_for_seconds(2 * 3600);
inline constexpr std::uint64_t kComboShort = frames_for_seconds(2), kComboLong = frames_for_seconds(3);
inline constexpr std::uint64_t kContactWindow = 30;   // frames from an accepted hit to the death retag

// Same body classification as stv::host enhance.cpp (ROBO.EQU body types),
// without the boss assemblies (Cobra 0Ah, Mutoid 18h, face 19h): their parts
// wound and retag without a kill.
inline bool killable(std::uint16_t oid) {
    if (oid == 0x0800 || oid == 0x0b00 || oid == 0x0e00) return true;
    if ((oid & 0xe000) != 0x8000) return false;
    switch ((oid >> 8) & 31) {
    case 3: case 4: case 6: case 8: case 9: case 11: case 14: case 16: case 17: return true;
    default: return false;
    }
}
inline int weapon_of(std::uint16_t oid) {
    switch (oid) {
    case 0x4201: return int(KillWeapon::Rifle);
    case 0x4202: return int(KillWeapon::Spread);
    case 0x4203: case 0x4206: return int(KillWeapon::Pods);
    case 0x4204: return int(KillWeapon::Lobber);
    case 0x4205: return int(KillWeapon::Rockets);
    case 0x4103: case 0x4104: return int(KillWeapon::ForceField);
    default: break;
    }
    if ((oid & 0xff00) == 0x4d00) return int(KillWeapon::Blades);
    if ((oid & 0xff00) == 0x4f00) return int(KillWeapon::Laser);
    return -1;
}
// Retail pickup family of a variant: the pairs of gsp::variant_pair (src/gsp/variants.cpp),
// kept here so the host observer does not link the gameplay owner.
// Retail pickup that carries a variant (the helper pickup carries rifle mods and
// companions, the spray pickup spread shots and shotguns).
inline int base_of_variant(std::uint16_t id) {
    using F = gsp::VariantFamily;
    using B = gsp::BasePickup;
    switch (gsp::variant_family(gsp::Variant(id))) {
    case F::Saws: return int(B::Blades);
    case F::Rifle: case F::Helper: case F::Turret: return int(B::OrbitingLaser);
    case F::Spread: case F::Shotgun: return int(B::Spread);
    case F::Pod: return int(B::Pods);
    case F::ExtraMan: return int(B::ExtraMan);
    case F::Lobber: return int(B::Lobber);
    case F::Shield: return int(B::ForceField);
    case F::Rocket: return int(B::Rockets);
    case F::Boots: return int(B::SpeedShoes);
    case F::Smart: return int(B::SmartBomb);
    default: return -1;
    }
}
} // namespace achievement_detail

// Lifetime progress. Persisted as plain text beside the player's settings.
struct AchievementProfile {
    std::array<bool, kAchievementCount + 1> unlocked{}, sent{};
    std::array<std::uint64_t, std::size_t(KillWeapon::Count)> kills{};   // Widescreen kills per weapon
    std::uint64_t total_kills{}, wing_kills{}, ricochet_kills{}, seeker_kills{}, napalm_kills{};
    std::uint64_t clone_rooms{}, wide_frames{};
    std::array<bool, gsp::kVariantCount> seen{};                 // grabbed at least once, by Variant id
    std::array<std::uint32_t, gsp::kVariantCount> variant_kills{};   // kills credited to each variant
    std::array<bool, gsp::kVariantCount> viewed{};               // looked at in the Compendium (no NEW badge)
    std::set<std::uint32_t> days;      // local YYYYMMDD with a started game

    std::string serialize() const {
        std::ostringstream o;
        o << "smash-achievements 4\nunlocked";
        for (int i = 1; i <= kAchievementCount; ++i) if (unlocked[i]) o << ' ' << i;
        o << "\nsent";
        for (int i = 1; i <= kAchievementCount; ++i) if (sent[i]) o << ' ' << i;
        o << "\nkills";
        for (auto k : kills) o << ' ' << k;
        o << "\ntotal_kills " << total_kills << "\nwing_kills " << wing_kills << "\nricochet_kills " << ricochet_kills
          << "\nseeker_kills " << seeker_kills << "\nnapalm_kills " << napalm_kills << "\nclone_rooms " << clone_rooms
          << "\nwide_frames " << wide_frames << "\nseen";
        for (std::size_t v = 1; v < seen.size(); ++v) if (seen[v]) o << ' ' << v;
        o << "\nvariant_kills";
        for (std::size_t v = 1; v < variant_kills.size(); ++v) if (variant_kills[v]) o << ' ' << v << ':' << variant_kills[v];
        o << "\nviewed";
        for (std::size_t v = 1; v < viewed.size(); ++v) if (viewed[v]) o << ' ' << v;
        o << "\ndays";
        for (auto d : days) o << ' ' << d;
        o << '\n';
        return o.str();
    }
    // Returns false (and leaves the profile empty) for anything it does not recognise.
    bool parse(const std::string& text) {
        AchievementProfile p;
        std::istringstream in(text);
        std::string line, key;
        if (!std::getline(in, line) ||
            (line != "smash-achievements 1" && line != "smash-achievements 2" && line != "smash-achievements 3" &&
             line != "smash-achievements 4")) return false;
        const bool v1 = line == "smash-achievements 1", v3 = line == "smash-achievements 3";
        while (std::getline(in, line)) {
            std::istringstream l(line);
            if (!(l >> key)) continue;
            auto ids = [&](std::array<bool, kAchievementCount + 1>& out) {
                int id;
                while (l >> id) if (id >= 1 && id <= kAchievementCount) out[std::size_t(id)] = true;
            };
            if (key == "unlocked") ids(p.unlocked);
            else if (key == "sent") ids(p.sent);
            else if (key == "kills") { for (auto& k : p.kills) if (!(l >> k)) return false; }
            else if (key == "total_kills") l >> p.total_kills;
            else if (key == "wing_kills") l >> p.wing_kills;
            else if (key == "ricochet_kills") l >> p.ricochet_kills;
            else if (key == "seeker_kills") l >> p.seeker_kills;
            else if (key == "napalm_kills") l >> p.napalm_kills;
            else if (key == "clone_rooms") l >> p.clone_rooms;
            else if (key == "wide_frames") l >> p.wide_frames;
            else if (key == "variants_seen") {   // format 1/2: bit = original variant id (1..20)
                std::uint32_t bits = 0;
                l >> bits;
                for (unsigned v = 1; v < 32 && v < gsp::kVariantCount; ++v) if ((bits >> v) & 1u) p.seen[v] = true;
            }
            else if (key == "seen") { std::size_t v; while (l >> v) if (v >= 1 && v < p.seen.size()) p.seen[v] = true; }
            else if (key == "viewed") { std::size_t v; while (l >> v) if (v >= 1 && v < p.viewed.size()) p.viewed[v] = true; }
            else if (key == "variant_kills") {
                std::string pair;
                while (l >> pair) {
                    const auto colon = pair.find(':');
                    if (colon == std::string::npos) continue;
                    const unsigned long v = std::strtoul(pair.c_str(), nullptr, 10), n = std::strtoul(pair.c_str() + colon + 1, nullptr, 10);
                    if (v >= 1 && v < p.variant_kills.size()) p.variant_kills[v] = std::uint32_t(n);
                }
            }
            else if (key == "days") { std::uint32_t d; while (l >> d) p.days.insert(d); }
        }
        // Format 1 ids whose rule changed in the 28 November 2026 redesign are not carried over.
        if (v1) for (int id : {25, 39, 46, 47, 48, 49, 50, 52}) p.unlocked[std::size_t(id)] = p.sent[std::size_t(id)] = false;
        // Format 3 ids 57+ were per-variant goals, redefined in the 1 December 2026 arsenal redesign:
        // they are dropped and the new goals re-award themselves from the kept collection and kill tallies.
        if (v3) for (int id = 57; id <= kAchievementCount; ++id) p.unlocked[std::size_t(id)] = p.sent[std::size_t(id)] = false;
        *this = p;
        return true;
    }
};

class AchievementTracker {
public:
    // Empty path keeps progress in memory only (tests, players without a data folder).
    void load(const std::filesystem::path& path) {
        path_ = path;
        if (path_.empty()) return;
        std::ifstream in(path_, std::ios::binary);
        if (!in) return;
        std::stringstream text;
        text << in.rdbuf();
        if (!profile_.parse(text.str())) std::fprintf(stderr, "achievements: ignoring unreadable profile\n");
    }
    // Temp file then replace, so a crash never leaves a truncated profile.
    void save() {
        if (path_.empty() || !dirty_) return;
        auto temp = path_;
        temp += ".tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            out << profile_.serialize();
            out.flush();
            const bool ok = bool(out);
            out.close();
            if (!ok || out.fail()) return;
        }
        std::error_code ec;
        std::filesystem::rename(temp, path_, ec);
        if (!ec) dirty_ = false;
    }
    const AchievementProfile& profile() const { return profile_; }
    void mark_dirty() { dirty_ = true; }
    AchievementProfile& profile() { return profile_; }
    // Unlocks since the last call. Ids 1 and 2 also repeat per start/completion (first = false).
    struct Unlock { int id; bool first; };
    std::vector<Unlock> take_unlocks() { std::vector<Unlock> r; r.swap(unlocks_); return r; }
    bool run_started() const { return started_now_; }
    bool run_completed() const { return completed_now_; }
    int unlocked_count() const {
        int n = 0;
        for (int i = 1; i <= kAchievementCount; ++i) n += profile_.unlocked[std::size_t(i)];
        return n;
    }
    // Points won (of 1000): what the outfit rewards unlock by.
    int points() const {
        int n = 0;
        for (int i = 1; i <= kAchievementCount; ++i) if (profile_.unlocked[std::size_t(i)]) n += kAchievements[i - 1].points;
        return n;
    }
    std::uint64_t run_frames() const { return run_.frames; }
    bool in_run() const { return run_.active; }
    // Online play or an automated run: forget the current run without unlocking anything.
    void abandon() { run_ = {}; }

    // Once per emulated frame (vblank). day = local YYYYMMDD.
    void frame(const gsp::Machine& m, std::uint32_t day) {
        using namespace achievement_detail;
        started_now_ = completed_now_ = false;
        if (m.score_report.season_frame && m.score_report.season_frame != season_seen_) {   // Widescreen encore
            season_seen_ = m.score_report.season_frame;
            if (run_.active) encore(m);
        }
        const auto scene = gsp::game_scene_state(m);
        if (m.frame_number < last_frame_) run_ = {};      // machine reset or snapshot rewind
        last_frame_ = m.frame_number;
        if (scene == 0x30 || scene == 0x40) run_.active = false;
        if (!run_.active && !run_.completed && scene == 0x18) begin_run(m, day);
        if (scene == 0x30 || scene == 0x40) run_.completed = false;
        if (!run_.active) return;
        ++run_.frames;
        const bool wide = m.enhanced;
        if (scene == 0x10 && !gsp::fixed_page_background(gsp::scene_background(m))) {
            ++session_frames_;
            if (wide) { ++profile_.wide_frames; dirty_ = true; }
        }
        // Retail GRATS shows GRAT after the final circuit (recomp_achievements.hpp owner).
        if (scene == 0x10 && gsp::scene_background(m) == 0xffea54f0u) { complete(m); return; }
        observe_players(m);
        observe_room(m);
        observe_variants(m);
        check_counters(m);
        if (session_frames_ >= kHalfHour) unlock(30, m);
    }

    void object(const gsp::Machine& m, gsp::ObjectEvent event, std::uint32_t node, std::uint32_t partner) {
        using namespace achievement_detail;
        if (!run_.active || !m.enhanced || gsp::game_scene_state(m) != 0x10) return;
        const auto slot = slot_of(node);
        switch (event) {
        case gsp::ObjectEvent::Insert:
            if (slot >= 0) slots_[std::size_t(slot)] = {};
            return;
        case gsp::ObjectEvent::Contact: {
            const auto a = word(m, node + 0x150), b = word(m, partner + 0x150);
            std::uint32_t victim = 0; int weapon = -1;
            if ((a & 0xe000) == 0x8000 && weapon_of(b) >= 0) { victim = node; weapon = weapon_of(b); }
            else if ((b & 0xe000) == 0x8000 && weapon_of(a) >= 0) { victim = partner; weapon = weapon_of(a); }
            const auto v = slot_of(victim);
            if (v < 0) return;
            auto& s = slots_[std::size_t(v)];
            if (weapon == int(KillWeapon::ForceField) && (!s.ring_frame || m.frame_number >= s.ring_frame + kContactWindow)) {
                s.ring_frame = m.frame_number;
                if (++run_.ring_hits >= 10) unlock(12, m);
            }
            s.weapon = std::int8_t(weapon);
            s.variant = killer_variant(m, victim == node ? partner : node);
            s.hit_frame = m.frame_number;
            return;
        }
        case gsp::ObjectEvent::SmartBombStart:
            run_.bomb_victims = 0;
            return;
        case gsp::ObjectEvent::SmartBombVictim: {
            if (slot < 0 || !killable(word(m, node + 0x150)) || slots_[std::size_t(slot)].credited) return;
            slots_[std::size_t(slot)].credited = true;
            credit_kill(m, int(KillWeapon::SmartBomb), smart_variant(m));
            if (++run_.bomb_victims >= 15) unlock(13, m);
            return;
        }
        case gsp::ObjectEvent::Retag: {
            const auto old = word(m, node + 0x150);
            const auto now = std::uint16_t(partner);
            // SENDCRNR / TPZ retag a collected icon to CLSNEUT|TYPNEUT.
            if (now == 0 && (old & 0xff00) == 0x0c00) {
                const unsigned sub = old & 0xff;
                if (sub == 0x08) { unlock(4, m); if (++run_.keys >= 10) unlock(19, m); }
                if (sub >= 0x0b && sub <= 0x0f) unlock(5, m);
                if (sub >= 0x0b && sub <= 0x0d && ++run_.prizes >= 10) unlock(20, m);
                return;
            }
            if (slot >= 0 && killable(old) && !killable(now)) death(m, slot);
            return;
        }
        case gsp::ObjectEvent::Retire:
            if (slot >= 0 && killable(word(m, node + 0x150))) death(m, slot);
            if (slot >= 0) slots_[std::size_t(slot)] = {};
            return;
        default:
            return;
        }
    }

    // Machine::on_variant_pickup: player 0/1, Variant id or kBasePickupToast + BasePickup.
    void pickup(const gsp::Machine& m, int, std::uint16_t id) {
        using namespace achievement_detail;
        if (!run_.active || !m.enhanced) return;
        int base = -1;
        if (id >= gsp::kBasePickupToast) base = id - gsp::kBasePickupToast;
        else if (id > 0 && id < gsp::kVariantCount) {
            base = base_of_variant(id);
            unlock(15, m);
            if (!profile_.seen[id]) { profile_.seen[id] = true; dirty_ = true; }
            ++run_.variant_pickups;
            run_.families |= 1u << unsigned(gsp::variant_family(gsp::Variant(id)));
            if (gsp::variant_tier(gsp::Variant(id)) == 4) { unlock(48, m); ++run_.ultra_pickups; }
            rules_dirty_ = true;
        }
        if (base < 0) return;
        using B = gsp::BasePickup;
        static constexpr B arsenal[] = {B::Spread, B::Rockets, B::Lobber, B::Pods, B::Blades, B::OrbitingLaser};
        for (unsigned i = 0; i < 6; ++i)
            if (base == int(arsenal[i])) run_.arsenal |= 1u << i;
        if (run_.arsenal == 0x3f) unlock(24, m);
        if (base == int(B::ExtraMan)) unlock(25, m);
    }

private:
    struct Slot { std::int8_t weapon = -1; bool credited = false; std::uint16_t variant = 0; std::uint64_t hit_frame = 0, ring_frame = 0; };
    struct Run {
        bool active = false, completed = false, playing = false, two_player = false, p2_ever = false;
        bool room_valid = false, reached_final = false;
        std::uint64_t frames = 0, kills = 0, streak = 0;
        std::array<std::uint64_t, 25> combo{};   // frame + 1 of the last 25 weapon kills (ring; 0 = empty)
        unsigned combo_at = 0;
        unsigned deaths = 0, continues = 0, room_deaths = 0, keys = 0, prizes = 0, ring_hits = 0, bomb_victims = 0;
        std::array<unsigned, 3> circuit_deaths{};
        std::array<std::uint16_t, 2> lives{};
        std::array<std::uint8_t, 2> last_stand{};
        unsigned arsenal = 0, variant_pickups = 0, ultra_pickups = 0, families = 0;
        std::array<unsigned, 5> tier_kills{};   // kills this game by variant tier
        bool laser = false;
    };

    static std::uint16_t word(const gsp::Machine& m, std::uint32_t a) {
        const auto i = (a - 0x01000000u) >> 4;
        return a >= 0x01000000u && i < m.ram.size() ? m.ram[i] : 0;
    }
    static std::uint32_t longword(const gsp::Machine& m, std::uint32_t a) { return word(m, a) | (std::uint32_t(word(m, a + 16)) << 16); }
    static std::uint8_t byte(const gsp::Machine& m, std::uint32_t a) { return std::uint8_t(word(m, a & ~15u) >> (a & 8)); }
    static int slot_of(std::uint32_t node) {
        const auto off = node - gsp::object_pool_base;
        if (node < gsp::object_pool_base || off % gsp::object_stride || off / gsp::object_stride >= gsp::object_slots) return -1;
        return int(off / gsp::object_stride);
    }
    static bool is_boss_room(std::pair<int, int> r) {   // enhanced_stage_balance.json boss roles
        return r == std::pair<int, int>{0, 10} || r == std::pair<int, int>{1, 7} || r == std::pair<int, int>{2, 7} ||
               r == std::pair<int, int>{2, 21};
    }
    static std::uint16_t lives(const gsp::Machine& m, int p) { return word(m, p ? 0x01086520u : 0x01086360u); }

    void unlock(int id, const gsp::Machine& m) {
        const auto& def = kAchievements[id - 1];
        if (def.wide && !m.enhanced) return;
        const bool repeat = id == 1 || id == 2;
        const bool first = !profile_.unlocked[std::size_t(id)];
        if (!first && !repeat) return;
        if (first) { profile_.unlocked[std::size_t(id)] = true; dirty_ = true; }
        unlocks_.push_back({id, first});
    }

    void begin_run(const gsp::Machine& m, std::uint32_t day) {
        run_ = {};
        run_.active = true;
        slots_ = {};
        room_ = {-1, -1};
        started_now_ = true;
        unlock(1, m);
        if (day && profile_.days.insert(day).second) dirty_ = true;
        if (profile_.days.size() >= 3) unlock(31, m);
    }

    // Widescreen encore: the final circuit is beaten and the show goes on as a new
    // season. Completion achievements fire; the run keeps being tracked.
    void encore(const gsp::Machine& m) {
        complete(m);
        run_.active = true; run_.completed = false; run_.reached_final = false;
    }

    void complete(const gsp::Machine& m) {
        using namespace achievement_detail;
        run_.active = false;
        run_.completed = true;
        completed_now_ = true;
        unlock(2, m);
        if (++session_completions_ >= 2) unlock(56, m);
        save();
        // Skill completions need an observed run through the final circuit.
        if (!run_.reached_final) return;
        // Circuit 3 is not followed by a circuit change: close it here.
        circuit_cleared(m, 2);
        if (run_.continues == 0) unlock(45, m);
        if (!run_.p2_ever) unlock(55, m);
        save();
    }

    void observe_players(const gsp::Machine& m) {
        const auto scene = gsp::game_scene_state(m);
        for (int p = 0; p < 2; ++p) {
            const auto now = lives(m, p), before = run_.lives[std::size_t(p)];
            // Lives change only in KILL_PLYR (decrement), EXTRA (+1 while playing) and
            // P1LLINIT/P2LLINIT (a continue may be bought during the 50h continue screen).
            if (run_.playing) {
                if (now < before) {          // ROBO KILL_PLYR DEC_LV
                    ++run_.deaths; ++run_.room_deaths; run_.streak = 0;
                    if (room_.first >= 0 && room_.first < 3) ++run_.circuit_deaths[std::size_t(room_.first)];
                }
                if (before == 0 && now > 0) ++run_.continues;   // P1LLINIT/P2LLINIT: continue or late join
            }
            run_.lives[std::size_t(p)] = now;
            if (now > 0 && p == 1 && run_.playing) run_.p2_ever = true;
        }
        if (!run_.playing && scene == 0x10) {   // first live room: the starting players are known
            run_.playing = true;
            run_.two_player = run_.lives[1] > 0;
            run_.p2_ever = run_.two_player;
        }
    }

    bool player_in_wings(const gsp::Machine& m) const {
        if (!m.vis_extra) return false;
        const int side = int(m.vis_extra / 2), native = int(gsp::L8_NATIVE_VIEW_WIDTH);
        const int camera = std::int16_t(word(m, 0x01000280u));
        for (int p = 0; p < 2; ++p) {
            if (!lives(m, p)) continue;
            const auto obj = longword(m, 0x010dd780u + std::uint32_t(p) * 32);
            if (slot_of(obj) < 0) continue;
            const int x = std::int16_t(word(m, obj + 0x70)) - camera + int(word(m, obj + 0xf0)) / 2;
            if (x < side || x >= side + native) return true;
        }
        return false;
    }

    void death(const gsp::Machine& m, int slot) {
        using namespace achievement_detail;
        auto& s = slots_[std::size_t(slot)];
        if (s.credited || s.weapon < 0 || m.frame_number > s.hit_frame + kContactWindow) return;
        s.credited = true;
        credit_kill(m, s.weapon, s.variant);
    }

    void credit_kill(const gsp::Machine& m, int weapon, std::uint16_t variant = 0) {
        using namespace achievement_detail;
        ++run_.kills;
        if (++run_.streak >= 300) unlock(46, m);
        if (run_.streak >= 1000) unlock(47, m);
        if (weapon != int(KillWeapon::SmartBomb)) {   // combos: weapon kills inside a short window
            auto& ring = run_.combo;
            const unsigned n = unsigned(ring.size());
            ring[run_.combo_at % n] = m.frame_number + 1;
            ++run_.combo_at;
            auto within = [&](unsigned count, std::uint64_t window) {
                if (run_.combo_at < count) return false;
                const auto oldest = ring[(run_.combo_at - count) % n];
                return m.frame_number + 1 - oldest <= window;
            };
            if (within(10, kComboShort)) unlock(39, m);
            if (within(25, kComboLong)) unlock(49, m);
        }
        ++profile_.total_kills;
        ++profile_.kills[std::size_t(weapon)];
        if (run_.laser && weapon != int(KillWeapon::Laser)) ++profile_.kills[std::size_t(KillWeapon::Laser)];
        dirty_ = true;
        if (player_in_wings(m)) ++profile_.wing_kills;
        for (const auto& pl : m.variants.player) {
            if (weapon == int(KillWeapon::Rifle) && pl.gun == std::uint16_t(gsp::Variant::RicochetRounds)) { ++profile_.ricochet_kills; break; }
            if (weapon == int(KillWeapon::Rockets) && pl.weapon == std::uint16_t(gsp::Variant::TwinSeekers)) { ++profile_.seeker_kills; break; }
            if (weapon == int(KillWeapon::Pods) && pl.weapon == std::uint16_t(gsp::Variant::NapalmGrenade)) { ++profile_.napalm_kills; break; }
        }
        if (variant >= 1 && variant < gsp::kVariantCount) {
            ++profile_.variant_kills[variant]; rules_dirty_ = true;
            ++run_.tier_kills[std::size_t(gsp::variant_tier(gsp::Variant(variant)))];
        }
    }

    void check_counters(const gsp::Machine& m) {
        using W = KillWeapon;
        const auto& k = profile_.kills;
        const std::pair<W, int> fifty[] = {{W::Spread, 6}, {W::Rockets, 7}, {W::Lobber, 8}, {W::Pods, 9}, {W::Blades, 10}, {W::Laser, 11}};
        for (auto [w, id] : fifty) if (k[std::size_t(w)] >= 50) unlock(id, m);
        if (profile_.wing_kills >= 250) unlock(21, m);
        if (run_.kills >= 1500) unlock(22, m);
        if (profile_.ricochet_kills >= 25) unlock(26, m);
        if (profile_.seeker_kills >= 25) unlock(27, m);
        if (profile_.napalm_kills >= 25) unlock(28, m);
        if (profile_.wide_frames >= achievement_detail::kTwoHours) unlock(44, m);
        if (profile_.total_kills >= 10000) unlock(51, m);
        if (!rules_dirty_) return;
        rules_dirty_ = false;
        const auto t = tallies(profile_);
        if (t.seen >= 8) unlock(29, m);
        if (t.seen - t.by_tier_seen[4] >= 16) unlock(43, m);
        if (t.by_tier_seen[4] >= 4) unlock(53, m);
        for (int id = 1; id <= kAchievementCount; ++id) {
            const auto& r = kAchievementRules[id - 1];
            if (r.kind == std::uint8_t(AchievementKind::Coded) || profile_.unlocked[std::size_t(id)]) continue;
            if (rule_met(r, profile_, t, run_tally())) unlock(id, m);
        }
    }

public:
    // Collection and kill totals behind the generated rules and the browser tallies.
    // This game's figures behind the per-game rules.
    struct RunTally { unsigned pickups = 0, ultras = 0, families = 0; std::array<unsigned, 5> tier_kills{}; };
    RunTally run_tally() const {
        RunTally r{run_.variant_pickups, run_.ultra_pickups, 0, run_.tier_kills};
        for (unsigned f = run_.families; f; f &= f - 1) ++r.families;
        return r;
    }
    struct Tallies {
        unsigned seen = 0, killed_with = 0, fam_any = 0, fam_complete = 0;
        std::uint64_t fam_kills_min = 0;
        std::array<unsigned, 5> by_tier_seen{}, by_tier_total{};
        std::array<unsigned, std::size_t(gsp::VariantFamily::Count)> fam_seen{}, fam_total{};
        std::array<std::uint64_t, std::size_t(gsp::VariantFamily::Count)> fam_kills{};
        std::uint64_t variant_kills = 0;
    };
    static Tallies tallies(const AchievementProfile& p) {
        Tallies t;
        for (std::size_t v = 1; v < gsp::kVariantCount; ++v) {
            const auto f = std::size_t(gsp::variant_family(gsp::Variant(v)));
            const auto tier = std::size_t(gsp::variant_tier(gsp::Variant(v)));
            ++t.fam_total[f]; ++t.by_tier_total[tier];
            if (p.seen[v]) { ++t.seen; ++t.fam_seen[f]; ++t.by_tier_seen[tier]; }
            t.fam_kills[f] += p.variant_kills[v];
            t.variant_kills += p.variant_kills[v];
            t.killed_with += p.variant_kills[v] > 0;
        }
        t.fam_kills_min = ~std::uint64_t(0);
        for (std::size_t f = 0; f < t.fam_total.size(); ++f) {
            if (!t.fam_total[f]) continue;
            t.fam_any += t.fam_seen[f] > 0;
            t.fam_complete += t.fam_seen[f] == t.fam_total[f];
            t.fam_kills_min = std::min(t.fam_kills_min, t.fam_kills[f]);
        }
        if (t.fam_kills_min == ~std::uint64_t(0)) t.fam_kills_min = 0;
        return t;
    }
    // Progress of a generated rule: have / need.
    static void rule_progress(const AchievementRule& r, const AchievementProfile& p, const Tallies& t, const RunTally& run,
                              std::uint64_t& have, std::uint64_t& need) {
        have = 0; need = r.need;
        switch (AchievementKind(r.kind)) {
        case AchievementKind::Grab: have = p.seen[r.arg]; need = 1; break;
        case AchievementKind::Kills: have = p.variant_kills[r.arg]; break;
        case AchievementKind::FamilyAll: have = t.fam_seen[r.arg]; need = t.fam_total[r.arg]; break;
        case AchievementKind::FamilyKills: have = t.fam_kills[r.arg]; break;
        case AchievementKind::Distinct: have = t.seen; break;
        case AchievementKind::UltraSeen: have = t.by_tier_seen[4]; break;
        case AchievementKind::TierAll: have = t.by_tier_seen[r.arg]; need = t.by_tier_total[r.arg]; break;
        case AchievementKind::VariantKills: have = t.variant_kills; break;
        case AchievementKind::RunPickups: have = run.pickups; break;
        case AchievementKind::RunUltras: have = run.ultras; break;
        case AchievementKind::TierSeen: have = r.arg < t.by_tier_seen.size() ? t.by_tier_seen[r.arg] : 0; break;
        case AchievementKind::KilledWith: have = t.killed_with; break;
        case AchievementKind::Mastered:
            for (std::size_t v = 1; v < p.variant_kills.size(); ++v) have += p.variant_kills[v] >= r.arg;
            break;
        case AchievementKind::FamiliesSeen: have = t.fam_any; break;
        case AchievementKind::FamiliesComplete: have = t.fam_complete; break;
        case AchievementKind::FamilyKillsEach: have = t.fam_kills_min; break;
        case AchievementKind::RunFamilies: have = run.families; break;
        case AchievementKind::RunTierKills:
            for (std::size_t tier = r.arg; tier < run.tier_kills.size(); ++tier) have += run.tier_kills[tier];
            break;
        default: need = 0; break;
        }
    }
    static bool rule_met(const AchievementRule& r, const AchievementProfile& p, const Tallies& t, const RunTally& run) {
        std::uint64_t have, need;
        rule_progress(r, p, t, run, have, need);
        return need && have >= need;
    }

private:
    // Variant of the process that owns a player weapon object (OPLINK -> variant state).
    static std::uint16_t killer_variant(const gsp::Machine& m, std::uint32_t weapon_obj) {
        const auto proc = longword(m, weapon_obj + 0x160);
        const auto off = proc - 0x01086790u;
        if (proc < 0x01086790u || off % 0x5a0u || off / 0x5a0u >= m.variants.proc_var.size()) return 0;
        return m.variants.proc_var[off / 0x5a0u];
    }
    static std::uint16_t smart_variant(const gsp::Machine& m) {
        for (const auto& pl : m.variants.player) if (pl.smart_var) return pl.smart_var;
        return 0;
    }

    void observe_variants(const gsp::Machine& m) {
        using namespace achievement_detail;
        for (int p = 0; p < 2; ++p) {
            const auto& pl = m.variants.player[std::size_t(p)];
            // variants.cpp KILL_PLYR hook: a banked Last Stand is spent and grace starts.
            if (pl.last_stand < run_.last_stand[std::size_t(p)] && pl.grace) unlock(42, m);
            run_.last_stand[std::size_t(p)] = pl.last_stand;
            if (pl.gold_drops >= 4 && pl.smart_var == std::uint16_t(gsp::Variant::GoldRushBomb)) unlock(40, m);
        }
        // POW2 helper: an orbiting laser satellite (CLSPLYR|TYPLSR) is on the live object list.
        run_.laser = false;
        std::uint32_t node = longword(m, 0x01000040u);
        for (unsigned guard = 0; node && guard < gsp::object_slots; ++guard) {
            if (slot_of(node) < 0) break;
            if ((word(m, node + 0x150) & 0xff00) == 0x4f00) { run_.laser = true; break; }
            node = longword(m, node);
        }
    }

    void observe_room(const gsp::Machine& m) {
        if (gsp::game_scene_state(m) != 0x10) return;
        const std::pair<int, int> room{int(word(m, 0x010eb610u)), int(word(m, 0x010eb630u))};
        if (room.first < 0 || room.first > 2 || room.second < 1 || room.second > 23) return;
        if (!run_.room_valid) { room_ = room; run_.room_valid = true; return; }
        if (room == room_) return;
        room_cleared(m, room_);
        if (room.first != room_.first) circuit_cleared(m, room_.first);
        room_ = room;
        run_.room_deaths = 0;
        if (room.first == 2) run_.reached_final = true;
        if (room == std::pair<int, int>{2, 22}) {   // OUTER PLEASURE DOME AREA!
            unlock(36, m);
        }
    }

    void room_cleared(const gsp::Machine& m, std::pair<int, int> r) {
        using namespace achievement_detail;
        unlock(3, m);
        if (lives(m, 0) && lives(m, 1)) unlock(14, m);
        const bool clean = run_.room_deaths == 0;
        auto is = [&](int c, int w) { return r == std::pair<int, int>{c, w}; };
        if (is(0, 4)) unlock(16, m);
        if (is(0, 10)) unlock(17, m);
        if (is(1, 7)) unlock(32, m);
        if (is(2, 7)) unlock(33, m);
        if (is(2, 15)) unlock(34, m);
        if (is(2, 21)) unlock(35, m);
        if (is(0, 9) && clean) unlock(23, m);
        if (clean && is_boss_room(r)) unlock(38, m);
        for (const auto& pl : m.variants.player)
            if (pl.clone) { ++profile_.clone_rooms; dirty_ = true; unlock(41, m); break; }
        save();
    }

    void circuit_cleared(const gsp::Machine& m, int c) {
        if (c < 0 || c > 2) return;
        if (c == 0) {
            unlock(18, m);
            if (run_.circuit_deaths[0] == 0) unlock(37, m);
            if (run_.two_player && lives(m, 0) && lives(m, 1)) unlock(50, m);
        }
        if (c == 1) { unlock(54, m); if (run_.circuit_deaths[1] == 0) unlock(52, m); }
    }

    AchievementProfile profile_;
    std::filesystem::path path_;
    bool dirty_ = false, started_now_ = false, completed_now_ = false, rules_dirty_ = true;
    std::uint64_t season_seen_ = 0;
    std::vector<Unlock> unlocks_;
    std::array<Slot, gsp::object_slots> slots_{};
    Run run_;
    std::pair<int, int> room_{-1, -1};
    std::uint64_t last_frame_ = 0, session_frames_ = 0;
    unsigned session_completions_ = 0;
};


// Running tally for achievements with a lifetime target (achievements browser).
// Returns false for one-off or per-game goals that have no persistent count.
struct AchievementProgress { std::uint64_t have = 0, need = 0; const char* unit = ""; };
inline bool achievement_progress(const AchievementProfile& p, const AchievementTracker::Tallies& t, int id,
                                 AchievementProgress& out) {
    using W = KillWeapon;
    auto set = [&](std::uint64_t have, std::uint64_t need, const char* unit = "") {
        out = {std::min(have, need), need, unit}; return true;
    };
    auto kills = [&](W w) { return p.kills[std::size_t(w)]; };
    switch (id) {
    case 6: return set(kills(W::Spread), 50);
    case 7: return set(kills(W::Rockets), 50);
    case 8: return set(kills(W::Lobber), 50);
    case 9: return set(kills(W::Pods), 50);
    case 10: return set(kills(W::Blades), 50);
    case 11: return set(kills(W::Laser), 50);
    case 21: return set(p.wing_kills, 250);
    case 26: return set(p.ricochet_kills, 25);
    case 27: return set(p.seeker_kills, 25);
    case 28: return set(p.napalm_kills, 25);
    case 29: return set(t.seen, 8);
    case 31: return set(p.days.size(), 3, "DAYS");
    case 43: return set(t.seen - t.by_tier_seen[4], 16);
    case 44: return set(std::uint64_t(double(p.wide_frames) / (achievement_detail::kFrameHz * 60.0)), 120, "MIN");
    case 51: return set(p.total_kills, 10000);
    case 53: return set(t.by_tier_seen[4], 4);
    default: break;
    }
    if (id < 1 || id > kAchievementCount) return false;
    const auto& r = kAchievementRules[id - 1];
    using K = AchievementKind;
    if (r.kind == std::uint8_t(K::Coded) || r.kind == std::uint8_t(K::Grab) || r.kind == std::uint8_t(K::RunPickups) ||
        r.kind == std::uint8_t(K::RunUltras) || r.kind == std::uint8_t(K::RunFamilies) || r.kind == std::uint8_t(K::RunTierKills))
        return false;   // one-off or per-game goals
    std::uint64_t have, need;
    AchievementTracker::rule_progress(r, p, t, AchievementTracker::RunTally{}, have, need);
    return set(have, need);
}
inline bool achievement_progress(const AchievementProfile& p, int id, AchievementProgress& out) {
    return achievement_progress(p, AchievementTracker::tallies(p), id, out);
}
} // namespace stv::host
