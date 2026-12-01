// Widescreen enemy-death tick: a tiny, crisp "tk" for every kill. Original host
// synthesis, mixed only into the speaker copy; board PCM, audits and replays
// never see it. Built to be layered hundreds of times: each tick is a 3 ms snap
// (falling sine glide + soft wood body + sub-millisecond grain), pitch and pan
// vary per kill, same-frame kills stagger into a short rattle, and a density
// limiter lowers every new tick while kills pile up, so a 40-enemy wave sounds
// like a quick ripple instead of a wall.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace stv::host {

class KillTick {
public:
    static constexpr float kGain = 0.055f;            // quiet: sits under the board mix
    static constexpr double kLength = 0.045;          // seconds per voice
    static constexpr std::size_t kVoices = 24;

    // `pan` -1 (left) .. 1 (right); `order` is the kill's index within this frame.
    void trigger(float pan, unsigned order = 0) {
        seed_ = seed_ * 1664525u + 1013904223u;
        const float r1 = float((seed_ >> 8) & 0xffff) / 65535.f;
        seed_ = seed_ * 1664525u + 1013904223u;
        const float r2 = float((seed_ >> 8) & 0xffff) / 65535.f;
        energy_ += 1.0;
        const float duck = float(1.0 / std::sqrt(1.0 + 0.6 * energy_));
        Voice* v = nullptr;
        for (auto& c : voices_) if (!c.on) { v = &c; break; }
        if (!v) {   // steal the oldest (already the quietest)
            v = &voices_[0];
            for (auto& c : voices_) if (c.t > v->t) v = &c;
        }
        pan = std::clamp(pan, -1.f, 1.f) * .55f;
        v->on = true;
        v->t = -std::min(0.08, order * (0.0045 + 0.0045 * r2));   // stagger same-frame kills
        v->hz = 2650.0 * (1.0 + 0.11 * (r1 - .5));                 // +/- 5.5% pitch spread
        v->ph = v->ph2 = 0;
        v->gain = duck * (0.85f + 0.3f * r2);
        v->l = std::sqrt(.5f * (1.f - pan));
        v->r = std::sqrt(.5f * (1.f + pan));
    }
    bool active() const { for (auto& v : voices_) if (v.on) return true; return false; }
    void stop() { for (auto& v : voices_) v.on = false; energy_ = 0; }

    // Add ticks to interleaved stereo `lr` (`frames` frames at `rate` Hz).
    void mix(float* lr, std::size_t frames, std::uint32_t rate) {
        if (!rate) return;
        const double dt = 1.0 / double(rate);
        energy_ *= std::exp(-double(frames) * dt / 0.35);   // density memory ~350 ms
        for (auto& v : voices_) {
            if (!v.on) continue;
            for (std::size_t i = 0; i < frames; ++i, v.t += dt) {
                if (v.t < 0) continue;
                if (v.t >= kLength) { v.on = false; break; }
                const double t = v.t;
                // Snap: a short downward glide gives the "tk" its click without harshness.
                v.ph += v.hz * (1.0 + 0.35 * std::exp(-t / 0.0025)) * dt;
                v.ph -= std::floor(v.ph);
                v.ph2 += v.hz * 0.42 * dt;                       // woody body an octave+ below
                v.ph2 -= std::floor(v.ph2);
                noise_ = noise_ * 1103515245u + 12345u;
                const float grain = float(std::int32_t(noise_) >> 8) * (1.f / 8388608.f);
                const float attack = float(std::min(1.0, t / 0.0004));   // no DC pop
                const float snap = float(std::sin(6.283185307 * v.ph) * std::exp(-t / 0.0032));
                const float body = float(std::sin(6.283185307 * v.ph2) * std::exp(-t / 0.0085));
                const float air = grain * float(std::exp(-t / 0.0006));
                const float s = (0.62f * snap + 0.38f * body + 0.18f * air) * attack * v.gain * kGain;
                lr[2 * i] += s * v.l;
                lr[2 * i + 1] += s * v.r;
            }
        }
    }

private:
    struct Voice { bool on = false; double t = 0, hz = 0, ph = 0, ph2 = 0; float gain = 0, l = 0, r = 0; };
    std::array<Voice, kVoices> voices_{};
    double energy_ = 0;
    std::uint32_t seed_ = 0x5eed1234u, noise_ = 0x2545f491u;
};

}  // namespace stv::host
