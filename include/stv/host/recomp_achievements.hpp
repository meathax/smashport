#pragma once
// Player-side achievements: the local tracker (achievements.hpp) plus the
// RecompLauncher code events, presence and completion leaderboards.
// Automated and online runs never unlock anything.

#include "stv/gsp/scene.hpp"
#include "stv/host/achievements.hpp"

#include <ctime>
#include <string>
#include <vector>

#ifdef STV_RECOMP_ACHIEVEMENTS
#include <rl_achievements.h>
#endif

namespace stv::host {
// One unlock for the on-screen achievement card.
struct AchievementNotice { std::string title, description; int points = 0; };

class RecompAchievements {
public:
    // profile: lifetime progress file, or empty to keep progress in memory.
    void start(bool automated, const std::filesystem::path& profile = {}) {
        automated_ = automated;
        if (automated_) return;
        tracker_.load(profile);
#ifdef STV_RECOMP_ACHIEVEMENTS
        started_ = true;
        enabled_ = rl_ach_init("", nullptr, nullptr) != 0;
#endif
    }
    ~RecompAchievements() {
        tracker_.save();
#ifdef STV_RECOMP_ACHIEVEMENTS
        if (started_) rl_ach_shutdown();
#endif
    }

    void frame(const gsp::Machine& machine, bool online) {
        if (automated_) return;
#ifdef STV_RECOMP_ACHIEVEMENTS
        if (enabled_) rl_ach_frame();
#endif
        const auto scene = gsp::game_scene_state(machine);
        if (online) { tracker_.abandon(); return; }
        if (day_refresh_countdown_ == 0 || cached_day_ == 0) {
            cached_day_ = local_day();
            day_refresh_countdown_ = 3300;
        } else {
            --day_refresh_countdown_;
        }
        tracker_.frame(machine, cached_day_);
#ifdef STV_RECOMP_ACHIEVEMENTS
        if (enabled_) {
            if (scene == 0x40 && previous_scene_ != scene) rl_ach_casual("operator_menu");
            if (tracker_.run_started()) rl_ach_presence(machine.enhanced ? "Custom Widescreen" : "Arcade Original");
            if (tracker_.run_completed() && tracker_.run_frames() <= 0x7fffffff)
                rl_ach_lboard(machine.enhanced ? 2 : 1, static_cast<int32_t>(tracker_.run_frames()));
            if (scene == 0x30 && previous_scene_ != scene) rl_ach_presence("Attract mode");
        }
#endif
        publish();
        previous_scene_ = scene;
    }
    void object(const gsp::Machine& machine, gsp::ObjectEvent event, std::uint32_t node, std::uint32_t partner) {
        if (!automated_) tracker_.object(machine, event, node, partner);
    }
    int unlocked_count() const { return tracker_.unlocked_count(); }
    int points() const { return tracker_.points(); }
    void pickup(const gsp::Machine& machine, int player, std::uint16_t id) {
        if (!automated_) tracker_.pickup(machine, player, id);
    }
    // Titles of achievements unlocked since the last call, for the host's own
    // notice. Empty while RecompLauncher shows its own unlock toasts.
    std::vector<AchievementNotice> take_notices() { std::vector<AchievementNotice> r; r.swap(notices_); return r; }
    const AchievementTracker& tracker() const { return tracker_; }
    const AchievementProfile& profile() const { return tracker_.profile(); }
    // Compendium: a found variant has been looked at (clears its NEW badge); saved at once.
    void mark_viewed(std::uint16_t v) {
        auto& p = tracker_.profile();
        if (v < 1 || v >= p.viewed.size() || !p.seen[v] || p.viewed[v]) return;
        p.viewed[v] = true;
        tracker_.mark_dirty();
        tracker_.save();
    }

private:
    static std::uint32_t local_day() {
        const std::time_t now = std::time(nullptr);
        std::tm tm{};
#ifdef _WIN32
        if (localtime_s(&tm, &now)) return 0;
#else
        if (!localtime_r(&now, &tm)) return 0;
#endif
        return std::uint32_t((tm.tm_year + 1900) * 10000 + (tm.tm_mon + 1) * 100 + tm.tm_mday);
    }
    void publish() {
        bool quiet = false;
#ifdef STV_RECOMP_ACHIEVEMENTS
        if (enabled_) quiet = rl_ach_quiet_toasts() != 0;
#endif
        auto& profile = tracker_.profile();
        for (const auto [id, first] : tracker_.take_unlocks()) {
            const auto& def = kAchievements[id - 1];
            if (first && id != 1 && !quiet) notices_.push_back({def.title, def.description, int(def.points)});
#ifdef STV_RECOMP_ACHIEVEMENTS
            // Start/completion events repeat as before; every other event is sent once.
            if (enabled_ && (id <= 2 || !profile.sent[std::size_t(id)])) {
                rl_ach_event(def.event);
                if (!profile.sent[std::size_t(id)]) { profile.sent[std::size_t(id)] = true; tracker_.mark_dirty(); }
            }
#endif
        }
#ifdef STV_RECOMP_ACHIEVEMENTS
        // Unlocks earned while RecompLauncher was not running reach it once.
        if (enabled_ && !backlog_sent_) {
            backlog_sent_ = true;
            for (int id = 3; id <= kAchievementCount; ++id)
                if (profile.unlocked[std::size_t(id)] && !profile.sent[std::size_t(id)]) {
                    rl_ach_event(kAchievements[id - 1].event);
                    profile.sent[std::size_t(id)] = true;
                    tracker_.mark_dirty();
                }
        }
#endif
    }

    AchievementTracker tracker_;
    std::vector<AchievementNotice> notices_;
    bool automated_ = true;
    gsp::u16 previous_scene_ = 0;
    std::uint32_t cached_day_ = 0;
    std::uint32_t day_refresh_countdown_ = 0;
#ifdef STV_RECOMP_ACHIEVEMENTS
    bool started_ = false, enabled_ = false, backlog_sent_ = false;
#endif
};
} // namespace stv::host
