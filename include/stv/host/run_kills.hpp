// Enemies killed per player in the current game, for the global leaderboard row.
//
// Observer only (never writes the machine, so scores, replays and proofs are untouched).
// Uses the achievement tracker's kill rule (achievements.hpp): a killable body that dies
// within kContactWindow frames of a player-weapon contact, or a smart-bomb victim. The
// retail program does not say which contestant fired, so a kill goes to the only player
// in the game, else to the player whose score rose on that frame (the kill award), else
// to the player whose score rose next. Works on both profiles (arcade and Widescreen).
#pragma once
#include "stv/gsp/machine.hpp"
#include "stv/gsp/object_lifecycle.hpp"
#include "stv/gsp/scene.hpp"
#include "stv/host/achievements.hpp"

#include <array>
#include <cstdint>
#include <optional>

namespace stv::host {

class RunKills {
public:
    static constexpr std::uint32_t kScore[2] = {0x01086260u, 0x01086420u};   // P1DATA/P2DATA score (BCD long)
    static constexpr std::uint32_t kLives[2] = {0x01086360u, 0x01086520u};

    void reset() { *this = RunKills{}; }

    void object(const gsp::Machine& m, gsp::ObjectEvent event, std::uint32_t node, std::uint32_t partner) {
        using namespace achievement_detail;
        if (gsp::game_scene_state(m) != 0x10) return;
        const int slot = slot_of(node);
        switch (event) {
        case gsp::ObjectEvent::Insert:
            if (slot >= 0) slots_[std::size_t(slot)] = {};
            return;
        case gsp::ObjectEvent::Contact: {
            const auto a = word(m, node + 0x150), b = word(m, partner + 0x150);
            std::uint32_t victim = 0;
            if ((a & 0xe000) == 0x8000 && weapon_of(b) >= 0) victim = node;
            else if ((b & 0xe000) == 0x8000 && weapon_of(a) >= 0) victim = partner;
            const int v = slot_of(victim);
            if (v >= 0) { slots_[std::size_t(v)].hit = m.frame_number + 1; }
            return;
        }
        case gsp::ObjectEvent::SmartBombVictim:
            if (slot >= 0 && killable(word(m, node + 0x150)) && !slots_[std::size_t(slot)].credited) {
                slots_[std::size_t(slot)].credited = true;
                ++owed_;
            }
            return;
        case gsp::ObjectEvent::Retag:
            if (slot >= 0 && killable(word(m, node + 0x150)) && !killable(std::uint16_t(partner))) death(m, slot);
            return;
        case gsp::ObjectEvent::Retire:
            if (slot >= 0 && killable(word(m, node + 0x150))) death(m, slot);
            if (slot >= 0) slots_[std::size_t(slot)] = {};
            return;
        default:
            return;
        }
    }

    // Once per emulated frame (vblank). Returns true on the frame a new game begins.
    bool frame(const gsp::Machine& m) {
        const auto scene = gsp::game_scene_state(m);
        bool started = false;
        if (m.frame_number < last_frame_) { reset(); }
        last_frame_ = m.frame_number;
        if (scene == 0x30 || scene == 0x40) { active_ = false; playing_ = false; }
        if (!active_ && scene == 0x18) {   // retail game start (same rule as the achievement tracker)
            active_ = true;
            playing_ = false;
            started = true;
            kills_ = {};
            deaths_ = {};
            lives_ = {};
            owed_ = 0;
            slots_ = {};
        }
        std::array<std::uint64_t, 2> score{};
        std::array<bool, 2> alive{};
        for (int p = 0; p < 2; ++p) {
            score[std::size_t(p)] = bcd(longword(m, kScore[p]));
            const std::uint16_t lv = word(m, kLives[p]) & 0xffu;
            alive[std::size_t(p)] = lv != 0;
            // A score back at zero is a new game (or a Classic continue) for that player: its counts
            // restart. A Widescreen continue only takes a price off the score and the run goes on.
            if (!score[std::size_t(p)] && score_[std::size_t(p)]) {
                kills_[std::size_t(p)] = 0;
                deaths_[std::size_t(p)] = 0;
            }
            if (playing_ && lv < lives_[std::size_t(p)]) ++deaths_[std::size_t(p)];
            lives_[std::size_t(p)] = lv;
            if (score[std::size_t(p)] > 0)
                final_[std::size_t(p)] = {score[std::size_t(p)], kills_[std::size_t(p)], deaths_[std::size_t(p)]};
        }
        if (!playing_ && scene == 0x10) playing_ = true;
        // The machine forgets players 3/4 at the game over, before the initials are entered. This
        // lasts until the next game's intro (START on the game over page skips the attract mode).
        if (m.xplayers.game == 1 && extra_game_ != 1) extra_players_ = false;
        extra_game_ = m.xplayers.game;
        if (m.xplayers.any_joined) extra_players_ = true;
        if (owed_) {
            const bool rose0 = score[0] > score_[0], rose1 = score[1] > score_[1];
            int to = -1;
            if (alive[0] != alive[1]) to = alive[0] ? 0 : 1;
            else if (rose0 != rose1) to = rose0 ? 0 : 1;
            else if (rose0 && rose1) to = score[0] - score_[0] >= score[1] - score_[1] ? 0 : 1;
            if (to >= 0 || ++owed_age_ > 30) {
                if (to < 0) to = 0;
                kills_[std::size_t(to)] += owed_;
                owed_ = 0;
                owed_age_ = 0;
                if (score[std::size_t(to)] > 0)
                    final_[std::size_t(to)] = {score[std::size_t(to)], kills_[std::size_t(to)], deaths_[std::size_t(to)]};
            }
        }
        score_ = score;
        return started;
    }

    struct Stats { int player = 0; std::uint32_t kills = 0; std::uint32_t deaths = 0; };
    std::uint32_t kills(int p) const { return kills_[std::size_t(p & 1)]; }
    // Players 3 or 4 were in the last game: its scores are not 1-2 player runs.
    bool extra_players() const { return extra_players_; }
    std::uint32_t deaths(int p) const { return deaths_[std::size_t(p & 1)]; }
    // The player whose last non-zero score was `score`, and their kills at that score.
    std::optional<std::pair<int, std::uint32_t>> for_score(std::uint64_t score) const {
        for (int p = 0; p < 2; ++p)
            if (final_[std::size_t(p)].score == score) return std::pair<int, std::uint32_t>{p, final_[std::size_t(p)].kills};
        return std::nullopt;
    }
    std::optional<Stats> stats_for_score(std::uint64_t score) const {
        for (int p = 0; p < 2; ++p)
            if (final_[std::size_t(p)].score == score)
                return Stats{p, final_[std::size_t(p)].kills, final_[std::size_t(p)].deaths};
        return std::nullopt;
    }

private:
    struct Slot { std::uint64_t hit = 0; bool credited = false; };
    struct Final { std::uint64_t score = 0; std::uint32_t kills = 0; std::uint32_t deaths = 0; };
    static std::uint16_t word(const gsp::Machine& m, std::uint32_t a) {
        const std::uint32_t i = (a - 0x01000000u) >> 4;
        return a >= 0x01000000u && i < m.ram.size() ? m.ram[i] : 0;
    }
    static std::uint32_t longword(const gsp::Machine& m, std::uint32_t a) { return word(m, a) | (std::uint32_t(word(m, a + 16)) << 16); }
    static std::uint64_t bcd(std::uint32_t v) {
        std::uint64_t out = 0;
        for (int i = 7; i >= 0; --i) {
            const unsigned d = (v >> (4 * i)) & 15u;
            if (d > 9) return 0;
            out = out * 10 + d;
        }
        return out;
    }
    static int slot_of(std::uint32_t node) {
        const auto off = node - gsp::object_pool_base;
        if (node < gsp::object_pool_base || off % gsp::object_stride || off / gsp::object_stride >= gsp::object_slots) return -1;
        return int(off / gsp::object_stride);
    }
    void death(const gsp::Machine& m, int slot) {
        auto& s = slots_[std::size_t(slot)];
        if (s.credited || !s.hit || m.frame_number + 1 > s.hit + achievement_detail::kContactWindow) return;
        s.credited = true;
        ++owed_;
    }

    std::array<Slot, gsp::object_slots> slots_{};
    std::array<std::uint32_t, 2> kills_{};
    std::array<std::uint32_t, 2> deaths_{};
    std::array<std::uint16_t, 2> lives_{};
    std::array<std::uint64_t, 2> score_{};
    std::array<Final, 2> final_{};
    std::uint32_t owed_ = 0, owed_age_ = 0;
    std::uint64_t last_frame_ = 0;
    bool active_ = false, playing_ = false, extra_players_ = false;
    std::uint8_t extra_game_ = 0;
};

}  // namespace stv::host
