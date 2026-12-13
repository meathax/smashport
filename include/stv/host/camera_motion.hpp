#pragma once
#include "stv/host/enhance.hpp"
#include <algorithm>
#include <cstdlib>

namespace stv::host {
struct CameraMotion {
    uint64_t frame{};
    int x{}, y{}, width{};
    float dx{}, dy{};
    bool active{};
    // Picture cadence: video frames between the last two camera steps (2+
    // when the game slows down and scrolls every other frame), and video
    // frames since the newest step.
    int frames{1}, age{};
    uint64_t changed{};
    // Place the latest picture between the previous camera step and this one.
    // The glide spans the frames a step lasts, so a scroll at half rate under
    // slowdown stays even instead of jumping and holding. Actor animation and
    // input feedback use the newest frame at every phase.
    float offset(float delta, float phase) const noexcept {
        const float f = float(std::max(frames, 1));
        return -delta * std::clamp(1.0f - (float(age) + std::clamp(phase, 0.0f, 1.0f)) / f, 0.0f, 1.0f);
    }
    bool panning() const noexcept {
        return (dx != 0.0f || dy != 0.0f) && age <= std::max(frames, 1);
    }
    void observe(const EffectScene& scene) {
        // Repainting the same page must not cancel its in-flight glide.
        if (active && scene.in_arena && width == scene.width && scene.frame == frame &&
            scene.camera_x == x && scene.camera_y == y) return;
        const uint64_t gap = scene.frame - frame;
        const int reach = 16 * int(gap <= 4 ? gap : 0);
        const bool moved = active && scene.in_arena && width == scene.width && scene.frame > frame && gap <= 4 &&
            std::abs(scene.camera_x - x) <= reach && std::abs(scene.camera_y - y) <= reach &&
            (scene.camera_x != x || scene.camera_y != y);
        if (moved) {
            // Preserve position continuity across cadence changes (e.g. 2-frame
            // slowdown returning to 1-frame scroll) by carrying any un-glided
            // remainder from the previous step into the new glide.
            // Catch-up ticks have already elapsed. Interpolate only the last
            // interval of a combined scroll, just like the newest sprite page.
            age += int(gap - 1);
            const float rem_x = -offset(dx, 1.0f);
            const float rem_y = -offset(dy, 1.0f);
            dx = float(scene.camera_x - x) / float(gap) + rem_x;
            dy = float(scene.camera_y - y) / float(gap) + rem_y;
            const uint64_t since = scene.frame - changed;
            frames = gap == 1 && since >= 1 && since <= 3 ? int(since) : 1;
            changed = scene.frame;
            age = 0;
        } else if (active && scene.in_arena && width == scene.width && scene.frame > frame && gap <= 4 &&
                   scene.camera_x == x && scene.camera_y == y) {
            age = int(std::min<uint64_t>(scene.frame - changed, 8));   // still gliding into the last step
        } else {
            dx = dy = 0.0f; frames = 1; age = 0; changed = scene.frame;
        }
        x = scene.camera_x; y = scene.camera_y; width = scene.width;
        frame = scene.frame; active = scene.in_arena;
    }
};
} // namespace stv::host
