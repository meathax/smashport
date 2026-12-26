// Replay proof for global leaderboard scores.
//
// A local run is deterministic from power-on: the machine, the boot CMOS and
// the per-frame controls decide everything. The player records those controls
// (run-length coded, the same tuple the online drop-in history uses) and attaches
// them to a submitted score. Anyone who owns the retail ROM can re-simulate the
// run and confirm that the claimed high-score entry appears in the table.
// A Widescreen run may also carry its game setup (version 5): the difficulty and the AI
// companion roster are machine state, so their changes are the only extra input.
// Platform neutral; the verifier tool and the player share this file.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace stv::host {

// Largest proof the leaderboard accepts (the server stores it in one database row).
inline constexpr std::size_t kMaxReplayBytes = 900'000;
// Profile byte of a proof: 0 Classic, otherwise the Widescreen ruleset. Ruleset 1
// is the v1.0.0-v1.0.4 balance; 2 is the 25 November 2026 player rebalance (speed,
// fire cadence, special charges); 3 is the 27 November 2026 crowd rebalance
// (about 2.25x enemies in larger gangs, 70% mines, more pickups); 4 is the
// 27 November 2026 rule where Widescreen always plays weapon variants at the
// balanced rate (stv::gsp::kWidescreenVariantMode); 5 is the 28 November 2026
// pressure rebalance (172/172/192% budgets, 1.9x release, slower pickups); 6 is the
// 28 November 2026 equal drop rule (every pickup and variant at 1/30); 7 is the
// 28 November 2026 final pressure pass (188/188/208% budgets); 8 is the
// 29 November 2026 score rebalance (halved ordinary kill points, scaled
// continue penalty); 9 spaces weapon/power-up pickups 25% further apart; 10 adds DOUBLE MONEY rooms, a later chaser and encore seasons (29 November 2026); 11 restores the retail extra-man drop chance and every extra-man form grants the life (29 November 2026); 12 re-rolls the DOUBLE MONEY room per floor and per game (30 November 2026); 13 adds the 280 crazy.md catalogue variants with tier-weighted drops (1 December 2026); 14 is the final Widescreen balance pass (2 December 2026: 6-segment GETCNT variant ammo fix, unlocked robot >1023 wave counts, higher concurrent enemy caps and C2/C3 MAXFAT=8, smooth ascending C1-C3 ramp with mega-wave soft caps and specialist boosts, progressive per-boss endurance, tightened par timer, stronger skill bonuses, and calibrated 30%/25% kill awards); 15-17 are the enemy-variant phases 1-3 (newenemies.md; 17, 4 December 2026, puts all 96 live). Bump it whenever
// Ruleset 19 (6 December 2026: Insane Widescreen rebalance for the 325-item + 25-turret
// arsenal — folded Robot CIRCL/CIRCL2 wobble freeing 100+ process slots, unlocked
// SNAKE.ASM:392 0x3FF->0x7FFF wave mask + active-snake pool guard, signed-safe concurrent
// caps up to 116-120 / MAXFAT 12 / MAXTNK 2-6, 4.33x enemy budgets across all families,
// trimmed long delays, +18/24/28% DO_DIFF enemy speed, tougher/faster specialists & Orbs,
// multi-door pincer mega-swarms, 3-phase bonus surges, stiffer 2.0-4.0x boss armor,
// 22%/18% kill points, and full-stage post-Room-1 DOUBLE MONEY room randomization across
// every non-first eligible room of each stage).
// Ruleset 20 (7 December 2026: one team-scaling model for solo, 2P co-op and 1-2 AI
// companions, measured with tools/lockstep/balance_trial.cpp - each companion is worth +15%
// enemies and specialist armour (was +30%), every bigger team is fed faster with bigger
// gangs and mega-swarms, a thin floor refills 25% faster for everyone, and no gang takes the
// process pool under 20 free; companions are legal online and in replay proofs (format 3)
// and their runs rank on the COMPANIONS board "compN").
// Ruleset 21 (8 December 2026: NORMAL / HARD / INSANE difficulty chosen at game start, which
// replaces Insane Mode; 0-4 AI companions in every difficulty with a tapering enemy tax and
// score share; one Widescreen board whose rows carry the difficulty and the companion count;
// proof format 5 records the difficulty and the four-slot roster - include/stv/gsp/difficulty.hpp).
// Ruleset 22 (10 December 2026: v1.0.22's tank-shot fix drops the firing tank's velocity
// component that opposes the shot (TANK.ASM:1563), and the companion AI stops freezing
// against walls and looks ahead through crowds; same proof format 5 and difficulty tables).
// Bump whenever Widescreen gameplay rules change so a verifier only replays proofs recorded
// under its own rules.
// Ruleset 23 changes deterministic companion targeting and squad movement.
// Ruleset 24 accounts for crossing fire and wall-limited escape routes.
// Rulesets 25 through 27 use separate boards with the same offline replay rules as 24.
// Ruleset 28 gives companions independent movement and firing positions.
// Ruleset 29 labels the 1.0.29 board with identical offline replay rules to 28.
// Ruleset 30 (17 December 2026) sets NORMAL near Classic difficulty, halves the companion tax and sets boss endurance to Classic kill times (include/stv/gsp/difficulty.hpp).
// Ruleset 31 labels the 1.0.31 board with identical offline replay rules to 30.
// Ruleset 32 (18 December 2026): the TANK.ASM:1563 CBALL hook reads TDIR as the unaligned
// field it is, so the Ruleset 22 tank-shot fix now applies (it was effectively inactive).
// Ruleset 33 (21 December 2026): labels the 1.0.33 board with identical offline replay rules to 32.
// Ruleset 34 (22 December 2026): measured balance of the whole game - enemy counts and floor limits by difficulty,
// circuit and team, the tank and Shrapnel limits at their real addresses, every weapon variant, turret and companion
// gun levelled, boss endurance, pickups over the whole 16:9 floor (docs/WIDESCREEN_BALANCE.md).
// Ruleset 35 gives tank cannonballs their stationary launch velocity for every direction.
inline constexpr std::uint8_t kWidescreenRuleset = 35;

class ReplayProof {
public:
    // One run of identical controls. `before` marks local play, where the
    // controls (and the raw switch word) are sampled before the frame runs;
    // scripted and online frames apply them at the vblank instead.
    struct Segment {
        std::uint32_t p1 = 0, p2 = 0;
        std::uint16_t frames = 0, switches = 0;
        bool before = false;
        bool operator==(const Segment& o) const {
            return p1 == o.p1 && p2 == o.p2 && frames == o.frames && before == o.before &&
                   (!before || switches == o.switches);
        }
    };
    // Presentation metadata of a version 2 proof (never read by the game, so it cannot
    // change a verification): the frame the scored game began on, for playback, and each
    // player's character and outfit style (characters.hpp / outfits.hpp).
    struct Meta {
        std::uint64_t game_start = 0;              // frames from power-on; 0 = unknown
        std::array<std::uint8_t, 2> character{}, outfit{};
        bool operator==(const Meta& o) const {
            return game_start == o.game_start && character == o.character && outfit == o.outfit;
        }
    };
    // Game setup of a Widescreen run (version 5 proofs): the difficulty (0 NORMAL, 1 HARD,
    // 2 INSANE) and the AI companion roster (four slots: enabled, character, outfit). Unlike
    // Meta this IS gameplay: the setup in force before frame `frame` runs. A run that never
    // leaves NORMAL without companions has no events and is written as version 2.
    using Roster = std::array<std::uint8_t, 12>;
    static constexpr std::uint8_t kDifficulties = 3;
    struct SetupEvent {
        std::uint64_t frame = 0;
        std::uint8_t difficulty = 0;
        Roster roster{};
        bool same_setup(const SetupEvent& o) const { return difficulty == o.difficulty && roster == o.roster; }
        bool operator==(const SetupEvent& o) const { return frame == o.frame && same_setup(o); }
        int companions() const { return int(roster[0] + roster[3] + roster[6] + roster[9]); }
    };
    static constexpr std::size_t kMaxSetupEvents = 4096;
    struct Decoded {
        bool wide = false;
        std::uint8_t version = 1;
        std::uint8_t ruleset = 0;                 // profile byte: 0 Classic, else Widescreen ruleset
        Meta meta;
        std::vector<std::uint16_t> boot_cmos;
        std::vector<Segment> segments;
        std::vector<SetupEvent> setup;            // ascending frames (version 5)
        std::uint64_t frames = 0;
        bool has_setup() const { return !setup.empty(); }
    };

    static constexpr std::size_t kMaxSegments = 2'000'000;   // about 32 MB of history
    static constexpr std::size_t kMaxFrames = 20'000'000;
    static constexpr std::size_t kMaxCmosWords = 0x10000;

    // Start (or restart) recording at power-on with this CMOS image.
    void begin(bool wide, const std::vector<std::uint16_t>& boot_cmos) {
        wide_ = wide;
        boot_cmos_ = boot_cmos;
        segments_.clear();
        segments_.shrink_to_fit();
        frames_ = 0;
        meta_ = {};
        setup_.clear();
        now_ = {};
        valid_ = true;
    }
    // The difficulty and companion roster in force for the frame about to be recorded (call
    // before add()). Only changes are stored; power-on is NORMAL with an empty roster.
    void setup(std::uint8_t difficulty, const Roster& roster) {
        if (!valid_ || (difficulty == now_.difficulty && roster == now_.roster)) return;
        if (!wide_ || difficulty >= kDifficulties || setup_.size() >= kMaxSetupEvents) { taint(); return; }
        if (!setup_.empty() && setup_.back().frame == frames_) setup_.pop_back();   // same frame: last one wins
        const SetupEvent next{frames_, difficulty, roster};
        if (!next.same_setup(setup_.empty() ? SetupEvent{} : setup_.back())) setup_.push_back(next);
        now_ = next;
    }
    bool has_setup() const { return !setup_.empty(); }
    // A game began on the frame about to be recorded (playback starts shortly before it).
    void mark_game_start() { if (valid_) meta_.game_start = frames_ ? frames_ - 1 : 0; }
    void set_players(std::array<std::uint8_t, 2> character, std::array<std::uint8_t, 2> outfit) {
        meta_.character = character;
        meta_.outfit = outfit;
    }
    const Meta& meta() const { return meta_; }
    // Anything outside the controls changed the run (network play, snapshots,
    // a machine swap): the history can no longer reproduce it.
    void taint() {
        valid_ = false;
        segments_.clear();
        segments_.shrink_to_fit();
        setup_.clear();
    }
    void add(std::uint32_t p1, std::uint32_t p2, std::optional<std::uint16_t> switches) {
        if (!valid_) return;
        if (frames_ >= kMaxFrames) { taint(); return; }
        const bool before = switches.has_value();
        const std::uint16_t sw = before ? *switches : std::uint16_t(0);
        ++frames_;
        if (!segments_.empty()) {
            auto& last = segments_.back();
            if (last.p1 == p1 && last.p2 == p2 && last.before == before && (!before || last.switches == sw) &&
                last.frames < 65535) {
                ++last.frames;
                return;
            }
        }
        if (segments_.size() >= kMaxSegments) { taint(); return; }
        segments_.push_back({p1, p2, 1, sw, before});
    }
    bool valid() const { return valid_; }
    std::uint64_t frames() const { return frames_; }
    std::size_t segments() const { return segments_.size(); }

    // Serialized proof, or empty when the run is not provable or exceeds max_bytes.
    std::vector<std::uint8_t> encode(std::size_t max_bytes) const {
        std::vector<std::uint8_t> out;
        if (!valid_ || segments_.empty()) return out;
        const char magic[4] = {'S', 'T', 'V', 'R'};
        out.insert(out.end(), magic, magic + 4);
        out.push_back(!setup_.empty() ? 5 : 2);   // version (5 = difficulty / companion setup events)
        out.push_back(wide_ ? kWidescreenRuleset : 0);   // profile / Widescreen ruleset (the server reads byte 5)
        varint(out, meta_.game_start);
        for (int p = 0; p < 2; ++p) { out.push_back(meta_.character[std::size_t(p)]); out.push_back(meta_.outfit[std::size_t(p)]); }
        varint(out, frames_);
        varint(out, boot_cmos_.size());
        for (std::size_t i = 0; i < boot_cmos_.size();) {
            std::size_t zeros = 0;
            while (i + zeros < boot_cmos_.size() && boot_cmos_[i + zeros] == 0) ++zeros;
            std::size_t lit = 0;
            while (i + zeros + lit < boot_cmos_.size() && boot_cmos_[i + zeros + lit] != 0) ++lit;
            varint(out, zeros);
            varint(out, lit);
            for (std::size_t k = 0; k < lit; ++k) varint(out, boot_cmos_[i + zeros + k]);
            i += zeros + lit;
        }
        varint(out, segments_.size());
        std::uint32_t prev[4] = {0, 0, 0, 0};   // p1 move, p1 low, p2 move, p2 low
        std::uint16_t prev_switches = 0;
        for (const auto& s : segments_) {
            const std::uint32_t now[4] = {s.p1 >> 16, s.p1 & 0xffff, s.p2 >> 16, s.p2 & 0xffff};
            std::uint8_t flags = s.before ? 1 : 0;
            for (int i = 0; i < 4; ++i) if (now[i] != prev[i]) flags |= std::uint8_t(2 << i);
            const bool sw_changed = s.before && s.switches != prev_switches;
            if (sw_changed) flags |= 0x20;
            out.push_back(flags);
            varint(out, s.frames);
            for (int i = 0; i < 4; ++i)
                if (now[i] != prev[i]) varint(out, zigzag(std::int32_t(now[i]) - std::int32_t(prev[i])));
            if (sw_changed) varint(out, s.switches);
            for (int i = 0; i < 4; ++i) prev[i] = now[i];
            if (s.before) prev_switches = s.switches;
            if (out.size() + 8 > max_bytes) return {};
        }
        if (!setup_.empty()) {
            varint(out, setup_.size());
            std::uint64_t at = 0;
            for (const auto& e : setup_) {
                varint(out, e.frame - at);
                at = e.frame;
                out.push_back(e.difficulty);
                out.insert(out.end(), e.roster.begin(), e.roster.end());
            }
        }
        const std::uint64_t sum = fnv(out.data(), out.size());
        for (int i = 0; i < 8; ++i) out.push_back(std::uint8_t(sum >> (8 * i)));
        if (out.size() > max_bytes) return {};
        return out;
    }

    static bool decode(const std::uint8_t* data, std::size_t size, Decoded& out) {
        if (size < 4 + 2 + 8 || data[0] != 'S' || data[1] != 'T' || data[2] != 'V' || data[3] != 'R' ||
            (data[4] != 1 && data[4] != 2 && data[4] != 5))   // 3 and 4 were the Ruleset 20 companion / Insane Mode forms
            return false;
        std::uint64_t sum = 0;
        for (int i = 0; i < 8; ++i) sum |= std::uint64_t(data[size - 8 + i]) << (8 * i);
        if (sum != fnv(data, size - 8)) return false;
        const std::uint8_t* p = data + 6;
        const std::uint8_t* end = data + size - 8;
        Decoded d;
        d.wide = data[5] != 0;
        d.ruleset = data[5];
        d.version = data[4];
        std::uint64_t value = 0;
        if (d.version >= 2) {
            if (!read(p, end, value) || value > kMaxFrames || end - p < 4) return false;
            d.meta.game_start = value;
            for (int k = 0; k < 2; ++k) { d.meta.character[std::size_t(k)] = *p++; d.meta.outfit[std::size_t(k)] = *p++; }
        }
        if (!read(p, end, value) || value > kMaxFrames) return false;
        d.frames = value;
        if (!read(p, end, value) || value > kMaxCmosWords) return false;
        const std::size_t words = std::size_t(value);
        d.boot_cmos.assign(words, 0);
        for (std::size_t i = 0; i < words;) {
            std::uint64_t zeros = 0, lit = 0;
            if (!read(p, end, zeros) || !read(p, end, lit) || zeros > words - i || lit > words - i - zeros) return false;
            i += std::size_t(zeros);
            for (std::uint64_t k = 0; k < lit; ++k) {
                std::uint64_t w = 0;
                if (!read(p, end, w) || w > 0xffff) return false;
                d.boot_cmos[i++] = std::uint16_t(w);
            }
        }
        if (!read(p, end, value) || value > kMaxSegments || value > std::size_t(end - p) / 2) return false;
        std::uint32_t prev[4] = {0, 0, 0, 0};
        std::uint16_t prev_switches = 0;
        std::uint64_t frames = 0;
        d.segments.reserve(std::size_t(value));
        for (std::uint64_t n = 0; n < value; ++n) {
            if (p >= end) return false;
            const std::uint8_t flags = *p++;
            if (flags & 0xc0) return false;
            std::uint64_t run = 0;
            if (!read(p, end, run) || !run || run > 65535) return false;
            for (int i = 0; i < 4; ++i) {
                if (!(flags & (2 << i))) continue;
                std::uint64_t z = 0;
                if (!read(p, end, z) || z > 0xffffffffull) return false;
                const std::int64_t next = std::int64_t(prev[i]) + unzigzag(std::uint32_t(z));
                if (next < 0 || next > 0xffff) return false;
                prev[i] = std::uint32_t(next);
            }
            Segment s;
            s.p1 = (prev[0] << 16) | prev[1];
            s.p2 = (prev[2] << 16) | prev[3];
            s.frames = std::uint16_t(run);
            s.before = (flags & 1) != 0;
            if (flags & 0x20) {
                std::uint64_t w = 0;
                if (!s.before || !read(p, end, w) || w > 0xffff) return false;
                prev_switches = std::uint16_t(w);
            }
            if (s.before) s.switches = prev_switches;
            frames += run;
            d.segments.push_back(s);
        }
        if (d.version == 5) {
            if (!d.wide || !read(p, end, value) || !value || value > kMaxSetupEvents) return false;
            std::uint64_t at = 0;
            SetupEvent last{};
            for (std::uint64_t n = 0; n < value; ++n) {
                std::uint64_t step = 0;
                if (!read(p, end, step) || (n && !step) || step > d.frames - at || std::size_t(end - p) < 1 + last.roster.size()) return false;
                at += step;
                SetupEvent e;
                e.frame = at;
                e.difficulty = *p++;
                for (auto& b : e.roster) b = *p++;
                if (e.difficulty >= kDifficulties || e.roster[0] > 1 || e.roster[3] > 1 || e.roster[6] > 1 || e.roster[9] > 1 ||
                    e.same_setup(last))
                    return false;
                last = e;
                d.setup.push_back(e);
            }
        }
        if (p != end || frames != d.frames || d.meta.game_start > d.frames) return false;
        out = std::move(d);
        return true;
    }

private:
    static std::uint32_t zigzag(std::int32_t v) { return (std::uint32_t(v) << 1) ^ std::uint32_t(v >> 31); }
    static std::int64_t unzigzag(std::uint32_t z) { return std::int64_t(z >> 1) ^ -std::int64_t(z & 1); }
    static void varint(std::vector<std::uint8_t>& out, std::uint64_t v) {
        while (v >= 0x80) { out.push_back(std::uint8_t(v | 0x80)); v >>= 7; }
        out.push_back(std::uint8_t(v));
    }
    static bool read(const std::uint8_t*& p, const std::uint8_t* end, std::uint64_t& v) {
        v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (p >= end) return false;
            const std::uint8_t b = *p++;
            if (shift == 63 && b > 1) return false;
            v |= std::uint64_t(b & 0x7f) << shift;
            if (!(b & 0x80)) return true;
        }
        return false;
    }
    static std::uint64_t fnv(const std::uint8_t* d, std::size_t n) {
        std::uint64_t h = 1469598103934665603ull;
        for (std::size_t i = 0; i < n; ++i) h = (h ^ d[i]) * 1099511628211ull;
        return h;
    }

    bool wide_ = false, valid_ = false;
    std::vector<std::uint16_t> boot_cmos_;
    std::vector<Segment> segments_;
    std::uint64_t frames_ = 0;
    Meta meta_;
    std::vector<SetupEvent> setup_;
    SetupEvent now_{};   // the setup in force (frame unused)
};

}  // namespace stv::host
