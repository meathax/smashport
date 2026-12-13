#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace stv::host {
// Presentation time locked to the display cadence.
//
// A display-paced present is shown on a refresh boundary, and those are evenly
// spaced. The instant the host thread happens to draw is not: it moves with
// scheduler wake-up, with a game tick that ran first, and with render cost.
// Interpolating motion at that instant turns the timing noise into uneven
// steps on screen. This clock advances by whole refresh periods instead and
// only follows the host counter slowly, so every shown frame is one exact
// period of game motion after the last.
//
// Presents that outrun the display (tearing, variable refresh) are shown when
// they are made; the clock then returns the host counter unchanged.
class PresentClock {
public:
    void reset() noexcept { locked_ = false; free_ = 0; fast_ = 0; drift_ = 0; }
    bool locked() const noexcept { return locked_ && !free_; }
    double period() const noexcept { return period_; }
    std::uint64_t missed() const noexcept { return missed_; }

    // `now`: host counter at the present. `nominal_period`: refresh period in
    // counter ticks. Returns the counter value to interpolate at.
    std::uint64_t sample(std::uint64_t now, double nominal_period) noexcept {
        if (!(nominal_period > 1.0)) { reset(); return now; }
        if (!locked_ || std::abs(nominal_period - nominal_) > nominal_ * 0.005 || now < last_) {
            nominal_ = period_ = nominal_period;
            return relock(now);
        }
        const double since_last = double(now - last_);
        last_ = now;
        if (free_) {
            // Faster than the display: keep following the host counter until
            // the cadence has matched the display for a while.
            free_ = since_last < period_ * 0.6 ? kFreeHold : free_ - 1;
            if (free_) return now;
            return relock(now);
        }
        const double ahead = double(now) - time_;
        if (ahead < period_ * 0.25) {
            if (++fast_ >= 2) { free_ = kFreeHold; fast_ = 0; return now; }
            return std::uint64_t(std::max(time_, 0.0));   // a second picture for the same refresh
        } else if (fast_) {
            --fast_;
        }
        if (ahead > period_ * 12.0) return relock(now);   // stall, pause, window move
        // A late wake can still belong to this refresh. Leave only a small
        // tolerance for clock error at the next boundary, otherwise a 90%
        // late draw advances twice and the following on-time draw holds.
        const double steps = std::max(1.0, std::floor(ahead / period_ + 0.05));
        if (steps > 1.0) missed_ += std::uint64_t(steps) - 1;
        time_ += steps * period_;
        // A present is never earlier than its refresh wake-up but is often
        // later (a game tick ran first), so the clock follows the earliest of
        // the recent presents: lateness cannot drag it.
        recent_[slot_++ % kRecent] = double(now) - time_;
        filled_ = std::min(filled_ + 1, kRecent);
        double earliest = recent_[0];
        for (int i = 1; i < filled_; ++i) earliest = std::min(earliest, recent_[i]);
        drift_ = std::abs(earliest) > period_ * 0.25 ? drift_ + 1 : 0;
        if (drift_ >= 12) return relock(now);
        const double correction = earliest * 0.1;
        time_ += correction;
        for (int i = 0; i < filled_; ++i) recent_[i] -= correction;
        // Refine the period from the long-run cadence: the reported refresh
        // rate is a rounded integer (59 for 59.94 Hz).
        span_ += steps;
        if (span_ >= 240.0) {
            const double measured = (time_ - anchor_) / span_;
            if (std::abs(measured - nominal_) <= nominal_ * 0.025) period_ += (measured - period_) * 0.5;
            anchor_ = time_;
            span_ = 0;
        }
        return std::uint64_t(std::max(time_, 0.0));
    }

private:
    static constexpr int kFreeHold = 240, kRecent = 8;
    std::uint64_t relock(std::uint64_t now) noexcept {
        locked_ = true;
        time_ = anchor_ = double(now);
        last_ = now;
        span_ = 0;
        drift_ = fast_ = filled_ = 0;
        slot_ = 0;
        return now;
    }
    bool locked_{};
    int free_{}, fast_{}, drift_{}, filled_{};
    unsigned slot_{};
    double nominal_{}, period_{}, time_{}, anchor_{}, span_{}, recent_[kRecent]{};
    std::uint64_t last_{}, missed_{};
};
} // namespace stv::host
