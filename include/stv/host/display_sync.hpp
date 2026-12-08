// Display lock for the SDL player. The board draws 54.70684 pictures a second;
// a fixed 60 Hz display must repeat one about five times a second, which reads
// as scroll judder. When the display runs within 1% of a whole multiple of the
// board rate (55, 110, 165, 220 Hz), the player can instead advance one game
// frame per N display refreshes: every picture is shown for the same time and
// the game runs at most 1% off the arcade speed (55 Hz: +0.54%). The sound
// stream is resampled by the same ratio, so pitch and sync follow. No picture
// is blended or interpolated.
#pragma once

#include <algorithm>
#include <cmath>

namespace stv::host {

struct DisplayLock {
    int repeats = 0;      // display refreshes per game frame; 0 = no lock (timer pacing)
    double speed = 1.0;   // game speed relative to the arcade board while locked
};

inline DisplayLock plan_display_lock(double refresh_hz, double game_hz, double tolerance = 0.01) {
    if (!(refresh_hz >= 30.0) || !(game_hz > 0.0)) return {};
    for (int n = 1; n <= 6; ++n) {
        const double speed = refresh_hz / double(n) / game_hz;
        if (std::fabs(speed - 1.0) <= tolerance) return {n, speed};
    }
    return {};
}

// Output resampling ratio that holds the queued sound near target_s: the game
// and the sound device run on different clocks, so without it the queue slowly
// drains (crackle) or fills (dropped sound). At most 0.5% around the game speed.
inline float audio_rate_ratio(double speed, double queued_s, double target_s) {
    const double error = target_s > 0.0 ? std::clamp((queued_s - target_s) / target_s, -1.0, 1.0) : 0.0;
    return float(speed * (1.0 + 0.005 * error));
}

}  // namespace stv::host
