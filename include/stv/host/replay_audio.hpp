// Room-clear replay sound (host presentation only; board PCM, audits and
// replays never see it).
//
// ReplaySfxRing keeps the effects stem the player heard (stereo, music removed)
// for the last few seconds, tagged by game frame; the room's best clip can be
// pinned out of it so a highlight older than the ring keeps its gunfire.
// ReplaySound plays it back following the replay cursor, so slow motion plays
// the effects slowed down (tape-style, pitch follows speed), adds a bright
// "zing" for every enemy killed in the clip, and synthesizes a riser and a
// sub-boom/shutter for the replay's hard cut. Original host synthesis; no game
// audio assets.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace stv::host {

class ReplaySfxRing {
public:
    static constexpr double kSeconds = 8.0;

    void reset() { written_ = 0; marks_.clear(); unpin(); }
    // One game frame of effects audio: `frames` interleaved stereo frames at `rate`.
    void record(std::uint64_t frame, const float* lr, std::size_t frames, std::uint32_t rate) {
        if (!rate) return;
        if (rate != rate_ || buf_.empty()) {
            rate_ = rate;
            buf_.assign(std::size_t(kSeconds * rate) * 2, 0.0f);
            reset();
        }
        if (!marks_.empty() && frame <= marks_.back().frame) reset();   // reset or rewind
        marks_.push_back({frame, written_});
        const std::size_t cap = buf_.size() / 2;
        for (std::size_t i = 0; i < frames; ++i, ++written_) {
            const std::size_t at = std::size_t(written_ % cap) * 2;
            buf_[at] = lr[2 * i];
            buf_[at + 1] = lr[2 * i + 1];
        }
        while (!marks_.empty() && written_ - marks_.front().start > cap) marks_.pop_front();
    }
    std::uint32_t rate() const { return rate_; }
    // Ring position (stereo frames) at fractional game frame `f`.
    bool position(double f, double& pos) const { return position_in(marks_, f, double(written_), pos); }
    // Snapshot the effects for game frames [from,to] out of the live ring, so a
    // highlight older than kSeconds still plays its gunfire and explosions.
    void pin(std::uint64_t from, std::uint64_t to) {
        unpin();
        double a = 0, b = 0;
        if (!position(double(from), a) || !position(double(to), b) || b <= a) return;
        const std::size_t cap = buf_.size() / 2;
        if (!cap) return;
        const std::uint64_t n = std::uint64_t(b - a);
        clipBuf_.resize(std::size_t(n) * 2);
        for (std::uint64_t i = 0; i < n; ++i) {
            const std::size_t at = std::size_t((std::uint64_t(a) + i) % cap) * 2;
            clipBuf_[std::size_t(i) * 2] = buf_[at];
            clipBuf_[std::size_t(i) * 2 + 1] = buf_[at + 1];
        }
        clipStart_ = std::uint64_t(a); clipN_ = n; clipRate_ = rate_;
        for (const auto& m : marks_)
            if (m.frame >= from && m.frame <= to) clipMarks_.push_back(m);
    }
    void unpin() { clipBuf_.clear(); clipMarks_.clear(); clipStart_ = clipN_ = 0; }
    bool pinned() const { return clipN_ != 0; }
    bool position_pinned(double f, double& pos) const { return position_in(clipMarks_, f, double(clipStart_ + clipN_), pos); }
    // Linear-interpolated stereo sample; silence outside what the ring holds.
    void read(double pos, float& l, float& r) const {
        l = r = 0;
        const std::size_t cap = buf_.size() / 2;
        if (!cap || marks_.empty() || pos < double(marks_.front().start) || pos + 1 >= double(written_)) return;
        const std::uint64_t i = std::uint64_t(pos);
        const float t = float(pos - std::floor(pos));
        const std::size_t a = std::size_t(i % cap) * 2, b = std::size_t((i + 1) % cap) * 2;
        l = buf_[a] + (buf_[b] - buf_[a]) * t;
        r = buf_[a + 1] + (buf_[b + 1] - buf_[a + 1]) * t;
    }
    void read_pinned(double pos, float& l, float& r) const {
        l = r = 0;
        if (!clipN_ || pos < double(clipStart_) || pos + 1 >= double(clipStart_ + clipN_)) return;
        const std::uint64_t i = std::uint64_t(pos) - clipStart_;
        const float t = float(pos - std::floor(pos));
        const std::size_t a = std::size_t(i) * 2, b = std::size_t(i + 1) * 2;
        l = clipBuf_[a] + (clipBuf_[b] - clipBuf_[a]) * t;
        r = clipBuf_[a + 1] + (clipBuf_[b + 1] - clipBuf_[a + 1]) * t;
    }

private:
    struct Mark { std::uint64_t frame, start; };
    static bool position_in(const std::deque<Mark>& marks, double f, double end_value, double& pos) {
        if (marks.size() < 2 || f < double(marks.front().frame)) return false;
        const std::uint64_t whole = std::uint64_t(f);
        const auto it = std::lower_bound(marks.begin(), marks.end(), whole,
                                         [](const Mark& m, std::uint64_t v) { return m.frame < v; });
        if (it == marks.end()) { pos = end_value; return true; }
        const double start = double(it->start);
        const double end = std::next(it) != marks.end() ? double(std::next(it)->start) : end_value;
        pos = start + (end - start) * std::clamp(f - double(whole), 0.0, 1.0);
        return true;
    }
    std::vector<float> buf_, clipBuf_;
    std::deque<Mark> marks_, clipMarks_;
    std::uint64_t written_ = 0, clipStart_ = 0, clipN_ = 0;
    std::uint32_t rate_ = 0, clipRate_ = 0;
};

class ReplaySound {
public:
    static constexpr float kSfxGain = 1.0f, kZingGain = 0.36f, kHitGain = 0.62f;
    static constexpr double kZingSpacing = 0.040;   // simultaneous kills ring out crisply one after another

    void begin() { have_ = false; dcx_ = {}; dcy_ = {}; zings_.clear(); hits_.clear(); combo_ = 0; queue_t_ = 0; }

    // One enemy killed: `pan` -1 (left) .. +1 (right).
    void zing(float pan) {
        if (zings_.size() >= 48) return;
        // Climbing pentatonic run: each kill rings a step higher, wrapping after two octaves.
        static constexpr std::array<double, 10> kSteps{0, 2, 4, 7, 9, 12, 14, 16, 19, 21};
        const int n = combo_++;
        const double semis = kSteps[std::size_t(n % 10)] + 12.0 * ((n / 10) % 2);
        Zing z;
        z.hz = 1318.51 * std::pow(2.0, semis / 12.0);                  // from E6
        z.t = -std::max(0.0, queue_t_);                                 // stagger kills on one frame
        z.combo = n;
        queue_t_ += kZingSpacing;
        z.gl = float(std::sqrt(0.5 * (1.0 - std::clamp(pan, -1.f, 1.f))));
        z.gr = float(std::sqrt(0.5 * (1.0 + std::clamp(pan, -1.f, 1.f))));
        zings_.push_back(z);
    }
    // Host-synthesized punctuation: a tight riser during the zoom-in and a punchy
    // sub-boom + camera-shutter snap when slow-mo lands.
    void riser() { if (hits_.size() < 8) hits_.push_back({1, 0, 1.f}); }
    void drop() { if (hits_.size() < 8) { hits_.push_back({0, 0, 1.15f}); hits_.push_back({2, 0, .85f}); } }

    // Add `frames` stereo frames at `rate` to `lr`. The ring is read from where
    // the replay cursor was (`from_pos`) to where it is now (`to_pos`), so the
    // effects keep the replay's speed exactly. `pinned` selects the clip copy.
    void render(float* lr, std::size_t frames, std::uint32_t rate, const ReplaySfxRing& ring,
                bool cursor_ok, double to_pos, bool pinned = false) {
        if (!frames || !rate) return;
        const double dt = 1.0 / double(rate);
        if (!cursor_ok) have_ = false;
        const double from = have_ ? last_ : to_pos;
        const double ratio = double(ring.rate()) / double(rate);
        // Never read faster than real time (a jump after a stall would chirp).
        const double step = cursor_ok ? std::clamp((to_pos - from) / double(frames), 0.0, ratio) : 0.0;
        double pos = from;
        for (std::size_t i = 0; i < frames; ++i, pos += step) {
            float l = 0, r = 0;
            if (cursor_ok) { if (pinned) ring.read_pinned(pos, l, r); else ring.read(pos, l, r); }
            // DC blocker: the boards idle at a DAC offset.
            const float yl = l - dcx_[0] + 0.995f * dcy_[0], yr = r - dcx_[1] + 0.995f * dcy_[1];
            dcx_ = {l, r}; dcy_ = {yl, yr};
            float zl = 0, zr = 0;
            for (auto& z : zings_) {
                const double t = z.t;
                z.t += dt;
                if (t < 0) continue;
                const float v = voice(z, t, dt);
                zl += v * z.gl; zr += v * z.gr;
            }
            for (auto& h : hits_) {
                const float v = hit_voice(h, dt) * kHitGain * h.gain;
                zl += v; zr += v;
            }
            zl = std::tanh(zl * kZingGain * 1.6f) / 1.6f;   // many at once stay clean
            zr = std::tanh(zr * kZingGain * 1.6f) / 1.6f;
            lr[2 * i] += yl * kSfxGain + zl;
            lr[2 * i + 1] += yr * kSfxGain + zr;
        }
        if (cursor_ok) { last_ = pos; have_ = true; }
        std::erase_if(zings_, [](const Zing& z) { return z.t > kZingLength; });
        std::erase_if(hits_, [](const Hit& h) { return h.t > (h.kind == 1 ? 0.36 : 0.70); });
        queue_t_ = std::max(0.0, queue_t_ - double(frames) * dt);
    }

private:
    struct Zing { double hz = 0, t = 0; std::array<double, 4> ph{}; float gl = .7f, gr = .7f; int combo = 0; };
    struct Hit { int kind = 0; double t = 0, ph = 0; float gain = 1; unsigned rng = 0x9e3779b9u; };
    static constexpr double kZingLength = 0.55;

    // Electric metallic "zing-ping": crisp upward pitch-glide into a bright bell
    // with an extra high-shimmer partial that opens up as the kill combo climbs.
    static float voice(Zing& z, double t, double dt) {
        const double glide = 1.0 - 0.38 * std::exp(-t / 0.009);
        static constexpr std::array<double, 4> kRatio{1.0, 2.0, 2.76, 5.40};
        static constexpr std::array<double, 4> kTau{0.17, 0.11, 0.075, 0.028};
        const float shimmer = z.combo >= 4 ? .38f : .18f;
        const std::array<float, 4> level{1.0f, shimmer, 0.48f, 0.34f};
        float v = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            z.ph[k] += z.hz * glide * kRatio[k] * dt;
            z.ph[k] -= std::floor(z.ph[k]);
            v += float(std::sin(6.283185307 * z.ph[k])) * level[k] * float(std::exp(-t / kTau[k]));
        }
        return v * float(std::min(1.0, t / 0.0012));
    }
    static float hit_voice(Hit& h, double dt) {
        h.t += dt;
        const double t = h.t;
        h.rng = h.rng * 1664525u + 1013904223u;
        const float noise = float(h.rng >> 8) * (2.f / 16777216.f) - 1.f;
        if (h.kind == 1) {   // tight riser over the zoom-in into slow motion
            if (t > 0.36) return 0.f;
            const double u = t / 0.36, f = 560.0 + 4800.0 * u * u;
            h.ph += f * dt; h.ph -= std::floor(h.ph);
            return (noise * .52f + float(std::sin(6.283185307 * h.ph)) * .38f) * float(u * u) * float(h.gain);
        }
        if (h.kind == 2) {   // crisp camera shutter snap
            if (t > 0.016) return 0.f;
            return noise * float(1.0 - t / 0.016) * h.gain;
        }
        // Punchy sub boom: 140 -> 36 Hz with a sharp transient crack.
        const double f = 36.0 + 104.0 * std::exp(-t / 0.095);
        h.ph += f * dt; h.ph -= std::floor(h.ph);
        const float low = float(std::sin(6.283185307 * h.ph)) * float(std::exp(-t / 0.28));
        const float crack = noise * float(std::exp(-t / 0.022f)) * .65f;
        return (low + crack) * float(std::min(1.0, t / 0.003)) * h.gain;
    }

    std::vector<Zing> zings_;
    std::vector<Hit> hits_;
    std::array<float, 2> dcx_{}, dcy_{};
    double last_ = 0, queue_t_ = 0;
    bool have_ = false;
    int combo_ = 0;
};

}  // namespace stv::host
