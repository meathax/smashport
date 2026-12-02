// Widescreen item pickup jingle. Original host synthesis, mixed only into the
// speaker copy; board PCM, audits and replays never see it. The fanfare grows
// with the item's tier (gsp::pickup_tier):
//   0 retail item  "ba-da-DING!" (three rising pulse notes into a shimmering bell chord)
//   1 Normal       the ding with a brighter sparkle
//   2 Strong       a four-note run, a fuller chord and a cymbal shimmer
//   3 Powerful     a bass hit, a rising sweep, a six-note arpeggio and a big chord
//   4 Ultra        sub drop, crash, long riser, a game-show fanfare and a triumphant
//                  held chord with vibrato, sparkle trills and a final crash
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace stv::host {

// At namespace scope: clang needs Note's default member initialisers complete before
// the constexpr song tables inside PickupChime (MSVC accepts them nested).
namespace chime_detail {
enum class Wave : std::uint8_t { Pulse, Bass, Noise };
struct Note { double at, len, hz, tau; float level; Wave wave = Wave::Pulse; double slide = 0; float pan = 0; };
struct Song { const Note* notes; std::size_t count; double length; };
}

class PickupChime {
public:
    static constexpr float kGain = 0.20f;

    void trigger(int tier = 0) {
        tier_ = std::clamp(tier, 0, 5);   // 5 = global leaderboard fanfare
        t_ = 0; on_ = true; phase_.fill(0); noise_ = 0x1234567u;
    }
    void stop() { on_ = false; }
    bool active() const { return on_; }
    int tier() const { return tier_; }

    // Add the jingle to interleaved stereo `lr` (`frames` frames at `rate` Hz).
    void mix(float* lr, std::size_t frames, std::uint32_t rate) {
        if (!on_ || !rate) return;
        const Song& song = kSongs[std::size_t(tier_)];
        const double dt = 1.0 / double(rate);
        for (std::size_t i = 0; i < frames; ++i, t_ += dt) {
            if (t_ >= song.length) { on_ = false; return; }
            float v = 0, pan = 0;
            for (std::size_t n = 0; n < song.count; ++n) {
                const Note& note = song.notes[n];
                const double local = t_ - note.at;
                if (local < 0 || local > note.len + 0.12) continue;
                double hz = note.hz;
                if (note.slide != 0) hz *= std::pow(2.0, note.slide * std::min(1.0, local / note.len) / 12.0);
                // Bright shimmer on held notes: gentle vibrato after it lands.
                const double vib = note.len > 0.2 ? 1.0 + 0.006 * std::sin(6.2832 * 7.0 * local) * std::min(1.0, local * 6) : 1.0;
                phase_[n] += hz * vib * dt;
                phase_[n] -= std::floor(phase_[n]);
                const double ph = phase_[n];
                float voice;
                switch (note.wave) {
                case Wave::Noise: {   // cymbal / crash: filtered LFSR noise
                    noise_ ^= noise_ << 13; noise_ ^= noise_ >> 17; noise_ ^= noise_ << 5;
                    voice = float(int(noise_ & 0xffff) - 32768) / 32768.f;
                    break;
                }
                case Wave::Bass: voice = float(std::sin(6.2832 * ph)) + 0.35f * float(std::sin(6.2832 * ph * 2.0)); break;
                default: {
                    const float pulse = ph < 0.25 ? 1.f : -0.333f;                    // 25% duty, DC-balanced
                    const float bell = float(std::sin(6.2832 * ph * 2.0)) * 0.55f;     // octave partial
                    voice = pulse * 0.6f + bell;
                    break;
                }
                }
                const float attack = float(std::min(1.0, local / 0.002));
                const float decay = float(std::exp(-local / note.tau));
                const float release = local > note.len ? float(std::max(0.0, 1.0 - (local - note.len) / 0.12)) : 1.f;
                const float s = voice * attack * decay * release * note.level;
                v += s;
                pan += s * note.pan;
            }
            v *= kGain; pan *= kGain;
            lr[2 * i] += v - pan;
            lr[2 * i + 1] += v + pan;
        }
    }

private:
    using Wave = chime_detail::Wave;
    using Note = chime_detail::Note;
    using Song = chime_detail::Song;

    static constexpr Note kRetail[] = {
        {0.000, 0.055, 783.99, 0.045, 0.80f},   // G5  "ba"
        {0.060, 0.055, 1046.50, 0.045, 0.85f},  // C6  "da"
        {0.120, 0.055, 1318.51, 0.050, 0.90f},  // E6  "da"
        {0.180, 0.380, 2093.00, 0.170, 0.85f},  // C7  "DING"
        {0.180, 0.380, 1567.98, 0.170, 0.55f},  // G6  chord
        {0.186, 0.300, 3135.96, 0.090, 0.25f},  // G7  sparkle
    };
    static constexpr Note kNormal[] = {
        {0.000, 0.050, 880.00, 0.045, 0.80f}, {0.055, 0.050, 1174.66, 0.045, 0.85f}, {0.110, 0.050, 1479.98, 0.050, 0.90f},
        {0.165, 0.420, 1760.00, 0.180, 0.85f}, {0.165, 0.420, 2217.46, 0.180, 0.50f},
        {0.170, 0.300, 3520.00, 0.090, 0.30f, Wave::Pulse, 0, 0.4f}, {0.260, 0.200, 4434.92, 0.070, 0.20f, Wave::Pulse, 0, -0.4f},
    };
    static constexpr Note kStrong[] = {
        {0.000, 0.045, 783.99, 0.040, 0.80f}, {0.050, 0.045, 987.77, 0.040, 0.85f}, {0.100, 0.045, 1174.66, 0.045, 0.90f},
        {0.150, 0.045, 1567.98, 0.045, 0.90f},
        {0.200, 0.520, 2093.00, 0.220, 0.85f}, {0.200, 0.520, 1567.98, 0.220, 0.55f}, {0.200, 0.520, 1318.51, 0.220, 0.45f},
        {0.200, 0.300, 130.81, 0.150, 0.70f, Wave::Bass},
        {0.200, 0.350, 8000.0, 0.120, 0.18f, Wave::Noise},
        {0.240, 0.300, 4186.01, 0.090, 0.25f, Wave::Pulse, 0, 0.5f}, {0.330, 0.250, 3135.96, 0.080, 0.22f, Wave::Pulse, 0, -0.5f},
    };
    static constexpr Note kPowerful[] = {
        {0.000, 0.180, 65.41, 0.120, 0.95f, Wave::Bass},                     // bass hit
        {0.000, 0.120, 8000.0, 0.060, 0.30f, Wave::Noise},
        {0.000, 0.300, 392.00, 0.250, 0.35f, Wave::Pulse, 12.0},              // rising sweep
        {0.150, 0.045, 1046.50, 0.040, 0.80f, Wave::Pulse, 0, -0.3f}, {0.195, 0.045, 1318.51, 0.040, 0.82f, Wave::Pulse, 0, 0.3f},
        {0.240, 0.045, 1567.98, 0.040, 0.85f, Wave::Pulse, 0, -0.3f}, {0.285, 0.045, 2093.00, 0.045, 0.88f, Wave::Pulse, 0, 0.3f},
        {0.330, 0.045, 2637.02, 0.045, 0.90f, Wave::Pulse, 0, -0.3f}, {0.375, 0.045, 3135.96, 0.045, 0.90f, Wave::Pulse, 0, 0.3f},
        {0.430, 0.650, 2093.00, 0.300, 0.90f}, {0.430, 0.650, 1567.98, 0.300, 0.60f}, {0.430, 0.650, 1318.51, 0.300, 0.50f},
        {0.430, 0.400, 130.81, 0.250, 0.80f, Wave::Bass},
        {0.430, 0.500, 8000.0, 0.180, 0.25f, Wave::Noise},
        {0.480, 0.400, 4186.01, 0.110, 0.28f, Wave::Pulse, 0, 0.6f}, {0.600, 0.350, 5274.04, 0.090, 0.22f, Wave::Pulse, 0, -0.6f},
    };
    static constexpr Note kUltra[] = {
        {0.000, 0.450, 98.00, 0.300, 1.00f, Wave::Bass, -12.0},              // sub drop
        {0.000, 0.600, 8000.0, 0.250, 0.40f, Wave::Noise},                  // crash
        {0.050, 0.550, 261.63, 0.500, 0.40f, Wave::Pulse, 24.0, -0.5f},       // long riser
        {0.050, 0.550, 329.63, 0.500, 0.30f, Wave::Pulse, 24.0, 0.5f},
        // game-show fanfare: da-da-da DAAA, da-da DAAAAA
        {0.600, 0.080, 1046.50, 0.070, 0.85f}, {0.690, 0.080, 1046.50, 0.070, 0.85f}, {0.780, 0.080, 1046.50, 0.070, 0.85f},
        {0.870, 0.260, 1396.91, 0.200, 0.95f}, {0.870, 0.260, 87.31, 0.200, 0.80f, Wave::Bass},
        {1.150, 0.080, 1318.51, 0.070, 0.85f}, {1.240, 0.080, 1567.98, 0.070, 0.90f},
        // triumphant held chord with vibrato, a bass and sparkle trills
        {1.330, 0.950, 2093.00, 0.500, 1.00f}, {1.330, 0.950, 1567.98, 0.500, 0.70f}, {1.330, 0.950, 1318.51, 0.500, 0.60f},
        {1.330, 0.950, 1046.50, 0.500, 0.50f}, {1.330, 0.700, 65.41, 0.400, 0.95f, Wave::Bass},
        {1.330, 0.700, 8000.0, 0.300, 0.40f, Wave::Noise},
        {1.400, 0.060, 4186.01, 0.050, 0.35f, Wave::Pulse, 0, 0.7f}, {1.470, 0.060, 5274.04, 0.050, 0.32f, Wave::Pulse, 0, -0.7f},
        {1.540, 0.060, 6271.93, 0.050, 0.30f, Wave::Pulse, 0, 0.7f}, {1.610, 0.060, 4186.01, 0.050, 0.30f, Wave::Pulse, 0, -0.7f},
        {1.680, 0.060, 5274.04, 0.050, 0.28f, Wave::Pulse, 0, 0.7f}, {1.750, 0.060, 6271.93, 0.050, 0.26f, Wave::Pulse, 0, -0.7f},
        {2.050, 0.400, 8000.0, 0.200, 0.30f, Wave::Noise},                  // final crash
        {2.050, 0.400, 130.81, 0.250, 0.70f, Wave::Bass},
    };
    // Global leaderboard: game-show "ta-da-da-DAAA" with a cash-register ka-ching.
    static constexpr Note kLeaderboard[] = {
        {0.000, 0.060, 523.25, 0.050, 0.75f, Wave::Pulse, 0, -0.2f}, {0.070, 0.060, 659.25, 0.050, 0.80f, Wave::Pulse, 0, 0.2f},
        {0.140, 0.060, 783.99, 0.050, 0.85f, Wave::Pulse, 0, -0.2f}, {0.210, 0.090, 1046.50, 0.070, 0.90f, Wave::Pulse, 0, 0.2f},
        {0.330, 0.520, 1046.50, 0.260, 0.85f}, {0.330, 0.520, 1318.51, 0.260, 0.60f}, {0.330, 0.520, 1567.98, 0.260, 0.55f},
        {0.330, 0.300, 130.81, 0.180, 0.70f, Wave::Bass},
        {0.330, 0.060, 8000.0, 0.030, 0.30f, Wave::Noise},
        {0.370, 0.350, 2637.02, 0.120, 0.40f, Wave::Pulse, 0, 0.5f},
        {0.400, 0.350, 3520.00, 0.110, 0.32f, Wave::Pulse, 0, -0.5f},
    };
    static constexpr Song kSongs[6] = {
        {kRetail, std::size(kRetail), 0.186 + 0.300 + 0.20},
        {kNormal, std::size(kNormal), 0.165 + 0.420 + 0.22},
        {kStrong, std::size(kStrong), 0.200 + 0.520 + 0.30},
        {kPowerful, std::size(kPowerful), 0.430 + 0.650 + 0.35},
        {kUltra, std::size(kUltra), 2.050 + 0.400 + 0.35},
        {kLeaderboard, std::size(kLeaderboard), 0.400 + 0.350 + 0.30},
    };
    std::array<double, 32> phase_{};
    double t_ = 0;
    bool on_ = false;
    int tier_ = 0;
    std::uint32_t noise_ = 0x1234567u;
};

}  // namespace stv::host
