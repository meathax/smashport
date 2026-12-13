#pragma once
// Hardware VRR (G-Sync / FreeSync / Adaptive-Sync) precision frame pacer and
// hardware flip-cadence detector.
//
// Design:
// - Retail Smash TV runs at exact rational 8,000,000 / 146,234 Hz (~54.70684 Hz,
//   18.27925 ms).
// - On a VRR display, locking presentation to an exact integer multiple
//   N * 54.70684 Hz safely below (max_hz - headroom) gives:
//     * 120 / 144 / 165 Hz VRR -> 2x = 109.41368 Hz (9.139625 ms, phases 0.5 / 1.0)
//     * 170 - 180 Hz VRR       -> 3x = 164.12052 Hz (6.093083 ms)
//     * 240 Hz VRR             -> 4x = 218.82736 Hz (4.569813 ms)
//     * 360 Hz VRR             -> 6x = 328.24104 Hz (3.046542 ms)
//     * Arcade mode (54.7 FPS) -> 1x =  54.70684 Hz (18.27925 ms, above 48 Hz LFC floor)
//   Every arcade frame gets exact equal sub-frame intervals, zero V-Sync ceiling
//   collisions, zero LFC flicker drops, zero 2-2-2-2-3 cel beat, and 0.000 ms
//   motion step error.
// - On a fixed-refresh display (no VRR), IDXGISwapChain::GetFrameStatistics()
//   SyncQPCTime intervals snap to the fixed refresh grid rather than our VRR
//   target cadence. VrrPacer detects that automatically within ~0.2 s and hands
//   off cleanly to Fixed-Refresh display-locked VSync (PresentClock).
#include "stv/host/frame_clock.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace stv::host {

struct VrrPlan {
    bool vrr_target{};          // true when a VRR target cadence exists for this display/mode
    int subframes{1};           // exact integer subframes per arcade tick (N >= 1), or 0 for non-integer VRR rate
    double max_hz{60.0};
    double target_hz{double(FrameClock::kRateNumerator) / double(FrameClock::kRateDenominator)};
    double target_period_s{FrameClock::kSeconds};
    double lead_seconds{0.0048};
};

inline VrrPlan compute_vrr_plan(double max_hz, bool unlocked_fps) noexcept {
    static constexpr double kArcadeHz =
        double(FrameClock::kRateNumerator) / double(FrameClock::kRateDenominator);
    VrrPlan plan{};
    plan.max_hz = std::clamp(max_hz, 30.0, 1000.0);
    const double headroom = std::max(3.0, plan.max_hz * 0.025);
    const double safe_max_hz = std::max(kArcadeHz, plan.max_hz - headroom);

    if (!unlocked_fps) {
        plan.subframes = 1;
        plan.target_hz = kArcadeHz;
        plan.target_period_s = FrameClock::kSeconds;
        plan.vrr_target = plan.max_hz >= 57.0;
        plan.lead_seconds = 0.0048;
        return plan;
    }

    const int mult = int(std::floor(safe_max_hz / kArcadeHz));
    if (mult >= 2) {
        plan.subframes = mult;
        plan.target_hz = double(mult) * kArcadeHz;
        plan.target_period_s = FrameClock::kSeconds / double(mult);
        plan.vrr_target = true;
        // Keep sub-frame 0 lead strictly below one sub-frame period so the final
        // sub-frame (N - 1) always flips cleanly before the next arcade tick.
        plan.lead_seconds = std::min(0.0048, plan.target_period_s * 0.78);
    } else if (plan.max_hz >= 70.0) {
        // 75 - 112 Hz VRR where 2x arcade (109.41 Hz) doesn't fit below headroom:
        // pace smoothly at safe_max_hz inside the VRR window.
        plan.subframes = 0;
        plan.target_hz = safe_max_hz;
        plan.target_period_s = 1.0 / safe_max_hz;
        plan.vrr_target = true;
        plan.lead_seconds = std::min(0.0040, plan.target_period_s * 0.50);
    } else {
        // 60 Hz VRR: exact 1x arcade rate eliminates 54.7-into-60 judder.
        plan.subframes = 1;
        plan.target_hz = kArcadeHz;
        plan.target_period_s = FrameClock::kSeconds;
        plan.vrr_target = plan.max_hz >= 57.0;
        plan.lead_seconds = 0.0048;
    }
    return plan;
}

class VrrPacer {
public:
    enum class Override : std::uint8_t { Auto, ForceOn, ForceOff };
    enum class Status : std::uint8_t { Probing, Active, FixedRefresh };

    void set_override(Override mode) noexcept {
        override_ = mode;
        reset();
    }
    Override override_mode() const noexcept { return override_; }
    Status status() const noexcept { return status_; }
    const VrrPlan& plan() const noexcept { return plan_; }
    std::uint64_t hw_flips() const noexcept { return hw_flips_; }
    double hw_jitter_max_ms() const noexcept { return hw_jitter_max_ms_; }
    double hw_mean_dt_ms() const noexcept { return hw_dt_count_ ? (hw_dt_sum_s_ * 1000.0 / double(hw_dt_count_)) : 0.0; }

    // keep_verdict: the display has not changed (resume after a pause or a
    // menu, frame-rate mode switch), so a finished probe still holds. Probing
    // again paces a fixed-refresh display off its grid for about a second,
    // which shows as a burst of repeated frames after every pause.
    void reset(bool keep_verdict = false) noexcept {
        const Status verdict = status_;
        status_ = (override_ == Override::ForceOff) ? Status::FixedRefresh
                : (override_ == Override::ForceOn)  ? Status::Active
                                                    : Status::Probing;
        if (keep_verdict && override_ == Override::Auto && verdict != Status::Probing) status_ = verdict;
        else { retries_ = 0; retry_at_qpc_ = 0; }
        has_frame_ = false;
        subframe_index_ = 0;
        frame_epoch_qpc_ = 0;
        next_flip_qpc_ = 0;
        prev_refresh_ = 0;
        prev_sync_qpc_ = 0;
        warmup_ = 0;
        probe_samples_ = 0;
        no_stats_frames_ = 0;
        fixed_streak_ = 0;
        vrr_votes_ = 0;
        hw_flips_ = 0;
        hw_dt_count_ = 0;
        hw_dt_sum_s_ = 0.0;
        hw_jitter_max_ms_ = 0.0;
    }

    void configure(double max_hz, bool unlocked_fps, std::uint64_t freq) noexcept {
        const bool display_changed = (freq != freq_) || std::abs(max_hz - plan_.max_hz) > 0.05;
        const bool changed = display_changed || (unlocked_fps != unlocked_fps_);
        freq_ = freq;
        unlocked_fps_ = unlocked_fps;
        plan_ = compute_vrr_plan(max_hz, unlocked_fps);
        arcade_ticks_ = double(freq_) * FrameClock::kSeconds;
        if (changed) reset(!display_changed);
        if (!plan_.vrr_target) status_ = Status::FixedRefresh;
    }

    // Arcade frame rate only: a probe that found a fixed grid is repeated twice
    // (1.5 s and 4 s later), because G-SYNC can take a moment to engage after
    // the window appears or regains focus. Probing costs nothing there (54.7 Hz
    // on a fixed grid repeats frames either way). Unlocked is not retried: each
    // probe paces a fixed display off its grid. Call once per present attempt.
    void poll(std::uint64_t now_qpc) noexcept {
        if (status_ != Status::FixedRefresh || !retry_at_qpc_ || now_qpc < retry_at_qpc_) return;
        if (override_ != Override::Auto || !plan_.vrr_target) { retry_at_qpc_ = 0; return; }
        retry_at_qpc_ = 0;
        status_ = Status::Probing;
        subframe_index_ = 0;
        next_flip_qpc_ = 0;
        prev_refresh_ = 0;
        prev_sync_qpc_ = 0;
        warmup_ = 0;
        probe_samples_ = 0;
        no_stats_frames_ = 0;
        vrr_votes_ = 0;
    }
    int probe_retries() const noexcept { return retries_; }

    // True while the host should pace presents on the VRR precision schedule
    // (both during the short ~0.2 s hardware probe and once VRR is confirmed).
    bool pacing_active() const noexcept {
        return plan_.vrr_target && freq_ > 0 && status_ != Status::FixedRefresh;
    }

    void on_game_frame(std::uint64_t sim_deadline_qpc) noexcept {
        if (!freq_) return;
        const std::uint64_t period_ticks = std::uint64_t(std::llround(arcade_ticks_));
        frame_epoch_qpc_ = sim_deadline_qpc >= period_ticks ? (sim_deadline_qpc - period_ticks) : 0;
        subframe_index_ = 0;
        has_frame_ = true;
    }

    // Computes the next VRR sub-frame flip timestamp and exact interpolation phase.
    // Returns false when all sub-frames for the current arcade frame have flipped
    // (or when a game tick belongs before the next flip).
    bool next_subframe(std::uint64_t now_qpc, std::uint64_t sim_deadline_qpc, std::uint64_t sim_completed,
                       std::uint64_t& out_flip_qpc, float& out_phase,
                       double& out_shown_seconds, double& out_shown_period) const noexcept {
        if (!pacing_active() || !has_frame_) return false;
        if (plan_.subframes >= 1) {
            if (subframe_index_ >= plan_.subframes) return false;
            const double lead_ticks = plan_.lead_seconds * double(freq_);
            const double sub_offset = (double(subframe_index_) / double(plan_.subframes)) * arcade_ticks_;
            out_flip_qpc = frame_epoch_qpc_ + std::uint64_t(std::llround(lead_ticks + sub_offset));
            out_phase = float(subframe_index_ + 1) / float(plan_.subframes);
            out_shown_seconds = (double(sim_completed) + double(out_phase)) * FrameClock::kSeconds;
            out_shown_period = FrameClock::kSeconds / double(plan_.subframes);
            return true;
        }
        // Non-integer VRR rate (e.g., 75-112 Hz VRR in Unlocked mode).
        const std::uint64_t target_ticks = std::uint64_t(std::llround(plan_.target_period_s * double(freq_)));
        std::uint64_t target = next_flip_qpc_;
        // A poll and the subsequent draw must see the same first deadline.
        // Recomputing now + 4 ms forever misses the 3.5 ms pre-render window.
        if (!target || now_qpc > target + target_ticks * 4)
            target = frame_epoch_qpc_ + std::uint64_t(std::llround(plan_.lead_seconds * double(freq_)));
        // A late game tick may have replaced the page for a pending flip.
        // Keep the original cadence and skip slots belonging to the old page.
        if (target_ticks && target < frame_epoch_qpc_)
            target += ((frame_epoch_qpc_ - target + target_ticks - 1) / target_ticks) * target_ticks;
        if (target >= sim_deadline_qpc) return false;
        out_flip_qpc = target;
        const double rem_s = double(sim_deadline_qpc - target) / double(freq_);
        out_phase = float(std::clamp(1.0 - rem_s / FrameClock::kSeconds, 0.0, 1.0));
        out_shown_seconds = (double(sim_completed) + double(out_phase)) * FrameClock::kSeconds;
        out_shown_period = plan_.target_period_s;
        return true;
    }

    void commit_subframe(std::uint64_t flip_qpc) noexcept {
        if (plan_.subframes >= 1) {
            ++subframe_index_;
        } else {
            const std::uint64_t target_ticks = std::uint64_t(std::llround(plan_.target_period_s * double(freq_)));
            next_flip_qpc_ = flip_qpc + target_ticks;
        }
    }

    // Feed hardware flip statistics from IDXGISwapChain::GetFrameStatistics().
    // Distinguishes real VRR hardware flips (following target_period_s) from
    // fixed-refresh VSync grid flips (snapping to multiples of 1 / max_hz).
    void observe_flip(bool has_stats, std::uint64_t sync_refresh, std::uint64_t sync_qpc) noexcept {
        if (override_ == Override::ForceOn) {
            status_ = plan_.vrr_target ? Status::Active : Status::FixedRefresh;
        } else if (override_ == Override::ForceOff) {
            status_ = Status::FixedRefresh;
            return;
        }
        if (!freq_ || !plan_.vrr_target) return;
        if (!has_stats) {
            if (status_ == Status::Probing && ++no_stats_frames_ >= 45)
                status_ = Status::FixedRefresh;
            return;
        }
        no_stats_frames_ = 0;
        if (!prev_sync_qpc_ || sync_qpc <= prev_sync_qpc_ || sync_refresh <= prev_refresh_) {
            prev_sync_qpc_ = sync_qpc;
            prev_refresh_ = sync_refresh;
            return;
        }
        const std::uint64_t d_ref = sync_refresh - prev_refresh_;
        const double dt = double(sync_qpc - prev_sync_qpc_) / double(freq_);
        prev_sync_qpc_ = sync_qpc;
        prev_refresh_ = sync_refresh;

        const double fixed_period_s = 1.0 / plan_.max_hz;
        if (d_ref > 2 || dt < fixed_period_s * 0.5 || dt > plan_.target_period_s * 2.5) return;

        ++hw_flips_;
        hw_dt_sum_s_ += dt;
        ++hw_dt_count_;
        const double err_vrr = std::abs(dt - plan_.target_period_s);
        const double k = std::max(1.0, std::round(dt / fixed_period_s));
        const double err_fixed = std::abs(dt - k * fixed_period_s);
        if (status_ == Status::Active) {
            hw_jitter_max_ms_ = std::max(hw_jitter_max_ms_, err_vrr * 1000.0);
        }

        if (override_ == Override::ForceOn) return;

        if (status_ == Status::Probing) {
            if (++warmup_ <= 3) return;
            // A flip votes for VRR when it lands within 0.4 ms of the target
            // period and clearly nearer to it than to the fixed-refresh grid.
            // A vote count (not a mean) so a single hitch cannot spoil the probe.
            if (err_vrr < 0.0004 && err_vrr < err_fixed * 0.70) ++vrr_votes_;
            ++probe_samples_;
            if (probe_samples_ >= 24) {
                if (vrr_votes_ * 4 >= probe_samples_ * 3) {
                    status_ = Status::Active;
                } else {
                    status_ = Status::FixedRefresh;
                    if (!unlocked_fps_ && retries_ < 2)
                        retry_at_qpc_ = sync_qpc + std::uint64_t(double(freq_) * (retries_++ ? 4.0 : 1.5));
                }
            }
        } else if (status_ == Status::Active) {
            // Continuous sanity monitor: if the user disables VRR or exits to a
            // fixed-refresh composition mode, fall back gracefully to PresentClock.
            if (err_fixed < 0.00035 && err_vrr > 0.0006) {
                if (++fixed_streak_ >= 30) status_ = Status::FixedRefresh;
            } else {
                fixed_streak_ = 0;
            }
        }
    }

    const char* status_name() const noexcept {
        switch (status_) {
        case Status::Probing: return "probing";
        case Status::Active: return "vrr_locked";
        default: return "fixed_refresh";
        }
    }

private:
    Override override_{Override::Auto};
    Status status_{Status::Probing};
    VrrPlan plan_{};
    std::uint64_t freq_{};
    double arcade_ticks_{};
    bool unlocked_fps_{};
    bool has_frame_{};
    int subframe_index_{};
    std::uint64_t frame_epoch_qpc_{};
    std::uint64_t next_flip_qpc_{};
    std::uint64_t prev_refresh_{};
    std::uint64_t prev_sync_qpc_{};
    int warmup_{};
    int probe_samples_{};
    int no_stats_frames_{};
    int fixed_streak_{};
    int vrr_votes_{};
    int retries_{};
    std::uint64_t retry_at_qpc_{};
    std::uint64_t hw_flips_{};
    std::uint64_t hw_dt_count_{};
    double hw_dt_sum_s_{};
    double hw_jitter_max_ms_{};
};

} // namespace stv::host
