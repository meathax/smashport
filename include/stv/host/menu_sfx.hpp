// Menu navigation sounds: short, quiet game-show console ticks and blips.
// Original host synthesis (pulse and bell partials like PickupChime), mixed
// only into the speaker copy; board PCM, audits and replays never see it.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace stv::host {

enum class MenuSound : std::uint8_t { Move, Adjust, Select, Back };

class MenuSfx {
public:
    static constexpr float kGain = 0.11f;

    void trigger(MenuSound sound) {
        // A new press restarts the voice (fast scrolling gives a crisp tick per row).
        voice_ = Voice{};
        voice_.sound = sound;
        voice_.on = true;
    }
    bool active() const { return voice_.on; }

    // Add to interleaved stereo `lr` (`frames` frames at `rate` Hz).
    void mix(float* lr, std::size_t frames, std::uint32_t rate) {
        for (std::size_t i = 0; i < frames && voice_.on; ++i) {
            const float v = next(rate);
            lr[2 * i] += v;
            lr[2 * i + 1] += v;
        }
    }
    // Mono variant for the arcade-board menu tune path.
    void mix_mono(float* s, std::size_t n, std::uint32_t rate) {
        for (std::size_t i = 0; i < n && voice_.on; ++i) s[i] += next(rate);
    }

private:
    struct Note { double at, hz, tau; float level, pulse; };
    struct Voice { MenuSound sound = MenuSound::Move; bool on = false; double t = 0; std::array<double, 2> phase{}; };

    // Move: one bright tick. Adjust: a lower double tick. Select: a rising
    // fifth with a bell tail. Back: a falling fourth, softer and shorter.
    static constexpr std::array<Note, 2> notes(MenuSound s) {
        switch (s) {
        case MenuSound::Move:   return {{{0.000, 1760.0, 0.010, 0.85f, 0.6f}, {0.000, 3520.0, 0.004, 0.25f, 0.0f}}};
        case MenuSound::Adjust: return {{{0.000, 1174.7, 0.009, 0.75f, 0.6f}, {0.030, 1318.5, 0.009, 0.65f, 0.6f}}};
        case MenuSound::Select: return {{{0.000, 1046.5, 0.028, 0.80f, 0.5f}, {0.045, 1568.0, 0.090, 0.85f, 0.3f}}};
        case MenuSound::Back:   return {{{0.000, 1174.7, 0.024, 0.70f, 0.5f}, {0.040, 880.0, 0.050, 0.60f, 0.5f}}};
        }
        return {};
    }
    static constexpr double length(MenuSound s) {
        return s == MenuSound::Select ? 0.40 : s == MenuSound::Back ? 0.26 : s == MenuSound::Adjust ? 0.09 : 0.05;
    }

    float next(std::uint32_t rate) {
        if (!rate) { voice_.on = false; return 0; }
        const double dt = 1.0 / double(rate);
        if (voice_.t >= length(voice_.sound)) { voice_.on = false; return 0; }
        const auto ns = notes(voice_.sound);
        float v = 0;
        for (std::size_t n = 0; n < ns.size(); ++n) {
            const Note& note = ns[n];
            const double local = voice_.t - note.at;
            if (local < 0 || note.level <= 0) continue;
            voice_.phase[n] += note.hz * dt;
            voice_.phase[n] -= std::floor(voice_.phase[n]);
            const double ph = voice_.phase[n];
            const float square = ph < 0.25 ? 1.f : -0.333f;               // 25% duty, DC-balanced
            const float sine = float(std::sin(6.2832 * ph));
            const float attack = float(std::min(1.0, local / 0.0015));
            const float decay = float(std::exp(-local / note.tau));
            v += (square * note.pulse + sine * (1.f - note.pulse)) * attack * decay * note.level;
        }
        voice_.t += dt;
        return v * kGain;
    }

    Voice voice_;
};

}  // namespace stv::host
