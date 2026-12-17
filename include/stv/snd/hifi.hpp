// Hi-fi sound rendering (host presentation only; never the audited board PCM).
//
// The retail Mixer reproduces MAME: the YM2151 stream (55,930 Hz, log-sin and
// YM3012 10.3 floating DAC quantisation) is linearly interpolated, the DAC and
// CVSD staircases are box-filtered, and the mono sum is clamped. That aliases
// every fast edge and clips loud passages. This renderer runs beside it from the
// same chip events and produces a clean stereo stream with the same sample count:
//
//  - HiResFm reads the YM2151's own state after each native sample (phase,
//    envelope, total level, LFO AM, algorithm, feedback, noise, L/R enables)
//    and re-renders the eight channels with float operators at 4x the chip rate,
//    without the sine/exponent tables or the YM3012 quantisation, then
//    decimates with a linear-phase FIR. Pitch, envelopes, LFO and key timing are
//    the chip's, so music and effects play exactly as programmed.
//  - HiFiMixer resamples that stream with a windowed-sinc polyphase filter and
//    reconstructs the DAC and CVSD staircases with band-limited steps at their
//    exact event times. No clamp: float headroom, DC removed, and the host's
//    lookahead limiter takes the peaks.
//
// The output runs kLatency samples behind the retail mixer (1 ms) so that every
// filter has its future input available.
#pragma once

#include "stv/snd/audio.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace stv::snd {

class YmChip;
struct MixTables;

class HiResFm {
public:
    static constexpr int kOs = 4;               // operator oversampling
    static constexpr int kDecimTaps = 96;       // linear phase: (taps - 1) / 2 sub-samples of delay
    // Stream delay in native YM samples: decimator group delay.
    static constexpr double kDelay = double(kDecimTaps - 1) / 2.0 / kOs;

    HiResFm();
    void reset();
    // After the chip generated one native sample: one stereo pair, in the
    // retail mixer's units (route gain 0.10 per output, mono sum preserved).
    void capture(YmChip& chip, float& l, float& r);
    // 0 = every channel centred (the board sums both outputs), 1 = hard L/R
    // for channels the program sends to one output only.
    void set_width(float w) { width_ = w; }

private:
    struct Op {
        double phase{};        // cycles [0, 1)
        double step{};         // cycles per native sample
        float att{1023.0f};    // previous native sample's total attenuation (4.6 units)
        bool tracked{};
    };
    Op ops_[32];
    float fb_[8][2 * kOs]{};    // operator-1 history per channel (sub-samples)
    int fb_pos_{};
    float hist_[kDecimTaps * 2 * 2]{};   // mirrored decimator ring: stereo sub-samples
    std::size_t hist_pos_{};
    int silent_subs_{kDecimTaps};
    float width_{0.6f};
};

class HiFiMixer {
public:
    static constexpr int kLatency = 48;          // output samples behind the retail mixer at 48 kHz
    // 1 ms at any rate (the FM resampler needs ~0.79 ms of future YM samples), and
    // never less than the band-limited step's half width.
    static constexpr int latency_for(uint32_t rate) { return std::max<int>(17, int((uint64_t(rate) + 999) / 1000)); }
    explicit HiFiMixer(uint32_t out_rate = 48000);
    int latency() const { return latency_; }

    // Start at the retail mixer's current position. `ym_next` is the board's
    // next YM sample index (Board::ym_samples after a ym_sync).
    void attach(const Mixer& retail, uint64_t ym_next);
    bool attached() const { return attached_; }
    uint32_t out_rate() const { return rate_; }
    void detach() { attached_ = false; }

    // producer side (sound board, same order as the retail mixer)
    void fm_sample(float l, float r);
    void dac(const Atto& t, uint8_t code);
    void cvsd(const Atto& t, int32_t sample16);

    // Render up to the retail mixer's position: appends exactly as many stereo
    // frames as the retail mixer produced since the last call (interleaved).
    // False (nothing appended) when the board or mixer moved under it (reset,
    // snapshot, new mixer): re-attach.
    bool render_to(const Mixer& retail, uint64_t ym_next, std::vector<float>& lr);
    uint64_t fm_end() const { return fm_base_ + (fm_.size() / 2 - fm_head_); }

private:
    struct Step { double t; float delta; };
    float steps_at(std::vector<Step>& steps, std::size_t& head, float& level, double t);
    float fm_at(double x, int ch) const;
    void trim(double t_done, double x_done);

    uint32_t rate_;
    int latency_;
    const MixTables* mt_{};
    bool attached_{};
    uint64_t out_index_{};
    std::vector<float> fm_;            // stereo FM stream from fm_base_
    std::size_t fm_head_{};
    uint64_t fm_base_{};
    uint64_t fm_last_loud_{};          // last FM index with a non-zero sample (+1)
    std::vector<Step> dac_, cvsd_;
    std::size_t dac_head_{}, cvsd_head_{};
    float dac_level_{}, cvsd_level_{};  // level before the first pending step
    float dac_now_{}, cvsd_now_{};      // level after the last pushed step
    float dc_[2]{};
    bool dc_set_{};
};

// Lookahead peak limiter (stereo, interleaved). The gain reaches its minimum
// before the peak leaves the delay line, so the ceiling is never exceeded and
// no fast attack distorts the waveform. Delay: lookahead samples.
class PeakLimiter {
public:
    void configure(uint32_t rate, float ceiling = 0.944f /* -0.5 dBFS */, float lookahead_ms = 1.5f, float release_ms = 120.0f);
    void reset();
    void process(float* lr, std::size_t frames);
    float gain() const { return gain_; }
    std::size_t delay() const { return n_ - 1; }

private:
    std::size_t n_{1};
    float ceiling_{0.944f}, release_{};
    std::vector<float> delay_;          // stereo delay line
    std::vector<float> need_;           // required gain per sample (window)
    std::vector<float> smooth_;         // window-min history for the box average
    std::vector<uint64_t> dq_idx_;      // monotonic deque sample indices
    std::vector<float> dq_val_;         // monotonic deque gain values
    std::size_t dq_head_{}, dq_tail_{}, dq_size_{}, dq_mask_{};
    uint64_t sample_idx_{};
    std::size_t pos_{};
    double box_sum_{};
    float gain_{1.0f};
    bool configured_{};
};

}  // namespace stv::snd
