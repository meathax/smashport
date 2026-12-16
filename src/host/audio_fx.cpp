#include "stv/host/audio_fx.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>
#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
#include <xmmintrin.h>
#define STV_AUDIO_FTZ 1
#endif

namespace stv::host {

namespace {
constexpr float kPi = 3.14159265358979f;

// RBJ cookbook biquads.
void lowpass(float& b0, float& b1, float& b2, float& a1, float& a2, float rate, float f, float q) {
    const float w = 2 * kPi * f / rate, c = std::cos(w), al = std::sin(w) / (2 * q), a0 = 1 + al;
    b0 = (1 - c) / 2 / a0; b1 = (1 - c) / a0; b2 = b0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
}
void highpass(float& b0, float& b1, float& b2, float& a1, float& a2, float rate, float f, float q) {
    const float w = 2 * kPi * f / rate, c = std::cos(w), al = std::sin(w) / (2 * q), a0 = 1 + al;
    b0 = (1 + c) / 2 / a0; b1 = -(1 + c) / a0; b2 = b0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
}
void lowshelf(float& b0, float& b1, float& b2, float& a1, float& a2, float rate, float f, float db) {
    const float A = std::pow(10.0f, db / 40), w = 2 * kPi * f / rate, c = std::cos(w), s = std::sin(w);
    const float al = s / 2 * std::sqrt(2.0f), sa = 2 * std::sqrt(A) * al;
    const float a0 = (A + 1) + (A - 1) * c + sa;
    b0 = A * ((A + 1) - (A - 1) * c + sa) / a0;
    b1 = 2 * A * ((A - 1) - (A + 1) * c) / a0;
    b2 = A * ((A + 1) - (A - 1) * c - sa) / a0;
    a1 = -2 * ((A - 1) + (A + 1) * c) / a0;
    a2 = ((A + 1) + (A - 1) * c - sa) / a0;
}
std::size_t scaled(int samples44k, uint32_t rate) {
    return std::max<std::size_t>(1, std::size_t(std::lround(double(samples44k) * rate / 44100.0)));
}
}  // namespace

void AudioFx::configure(uint32_t rate, const AudioFxSettings& s) {
    s_ = s;
    rate_ = rate ? rate : 48000;
    const float r = float(rate_);
    for (int c = 0; c < 2; ++c) {
        auto& l = lp_[c];
        lowpass(l.b0, l.b1, l.b2, l.a1, l.a2, r, std::min(11000.0f, r * 0.45f), 0.707f);
        auto& h = shelf_[c];
        lowshelf(h.b0, h.b1, h.b2, h.a1, h.a2, r, 120.0f, 2.5f);
    }
    dc_r_ = 1.0f - 2 * kPi * 18.0f / r;
    wide_buf_.assign(scaled(620, rate_), 0.0f);            // ~14 ms
    highpass(wide_hp_.b0, wide_hp_.b1, wide_hp_.b2, wide_hp_.a1, wide_hp_.a2, r, 300.0f, 0.707f);
    static constexpr int kComb[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
    static constexpr int kAp[4] = {556, 441, 341, 225};
    std::size_t total = 0;
    for (int c = 0; c < 2; ++c) {
        for (int i = 0; i < 8; ++i) {
            const std::size_t len = scaled(kComb[i] + c * 23, rate_);
            comb_[c][i].off = total;
            comb_[c][i].len = len;
            total += len;
        }
        for (int i = 0; i < 4; ++i) {
            const std::size_t len = scaled(kAp[i] + c * 23, rate_);
            ap_[c][i].off = total;
            ap_[c][i].len = len;
            total += len;
        }
    }
    reverb_buf_.assign(total, 0.0f);
    // Studio: the TV set, a bright medium room. Arena: a big hall.
    const bool arena = s_.reverb == 2;
    room_ = arena ? 0.86f : 0.74f;
    damp_ = arena ? 0.28f : 0.42f;
    wet_ = s_.reverb == 0 ? 0.0f : (arena ? 0.30f : 0.20f);
    pre_.assign(std::max<std::size_t>(1, std::size_t(r * (arena ? 0.032f : 0.014f))), 0.0f);
    highpass(verb_hp_.b0, verb_hp_.b1, verb_hp_.b2, verb_hp_.a1, verb_hp_.a2, r, 180.0f, 0.707f);
    lowpass(verb_lp_.b0, verb_lp_.b1, verb_lp_.b2, verb_lp_.a1, verb_lp_.a2, r, std::min(7000.0f, r * 0.45f), 0.707f);
    attack_ = 1.0f - std::exp(-1.0f / (0.0008f * r));
    release_ = 1.0f - std::exp(-1.0f / (0.180f * r));
    reset();
}

void AudioFx::reset() {
    for (int c = 0; c < 2; ++c) {
        lp_[c].clear(); shelf_[c].clear();
        dc_x_[c] = dc_y_[c] = 0;
        for (auto& k : comb_[c]) { k.i = 0; k.store = 0; }
        for (auto& a : ap_[c]) { a.i = 0; }
    }
    std::fill(reverb_buf_.begin(), reverb_buf_.end(), 0.0f);
    std::fill(wide_buf_.begin(), wide_buf_.end(), 0.0f);
    std::fill(pre_.begin(), pre_.end(), 0.0f);
    wide_i_ = pre_i_ = 0;
    wide_hp_.clear(); verb_hp_.clear(); verb_lp_.clear();
    env_ = 0; gain_ = 1.0f;
}

void AudioFx::process(float* lr, std::size_t frames) {
    if (!s_.any()) return;
#ifdef STV_AUDIO_FTZ
    // Reverb tails and filter states decay into denormals during quiet
    // passages, which made this the hottest host function. Flush them to zero
    // for this output-only stage and restore the caller's mode afterwards.
    struct FlushDenormals {
        unsigned saved = _mm_getcsr();
        FlushDenormals() { _mm_setcsr(saved | 0x8040u); }   // FTZ | DAZ
        ~FlushDenormals() { _mm_setcsr(saved); }
    } flush;
#endif
    const bool do_hifi = s_.hifi;
    const bool do_wide = s_.wide && !wide_buf_.empty();
    const bool do_reverb = s_.reverb != 0 && !pre_.empty();
    auto run = [&](auto hifi_tag, auto wide_tag, auto reverb_tag) {
        constexpr bool kHifi = decltype(hifi_tag)::value;
        constexpr bool kWide = decltype(wide_tag)::value;
        constexpr bool kReverb = decltype(reverb_tag)::value;
        [[maybe_unused]] const float feedback = room_, damp = damp_, wet = wet_;
        [[maybe_unused]] float* const rbuf = reverb_buf_.data();
        [[maybe_unused]] const std::size_t wide_len = wide_buf_.size();
        [[maybe_unused]] const std::size_t pre_len = pre_.size();
        for (std::size_t n = 0; n < frames; ++n) {
            float l = lr[2 * n], r = lr[2 * n + 1];
            if (!std::isfinite(l)) l = 0;
            if (!std::isfinite(r)) r = 0;
            if constexpr (kHifi) {
                dc_y_[0] = l - dc_x_[0] + dc_r_ * dc_y_[0];
                dc_x_[0] = l;
                l = 1.25f * shelf_[0].run(lp_[0].run(dc_y_[0]));   // headroom freed by the DC offset
                dc_y_[1] = r - dc_x_[1] + dc_r_ * dc_y_[1];
                dc_x_[1] = r;
                r = 1.25f * shelf_[1].run(lp_[1].run(dc_y_[1]));
            }
            if constexpr (kWide) {
                const float mid = 0.5f * (l + r);
                const float d = wide_buf_[wide_i_];
                wide_buf_[wide_i_] = mid;
                if (++wide_i_ == wide_len) wide_i_ = 0;
                const float side = 0.22f * wide_hp_.run(d);   // L/R opposite: cancels in a mono sum
                l += side;
                r -= side;
            }
            if constexpr (kReverb) {
                const float in = verb_lp_.run(verb_hp_.run(0.5f * (l + r))) * 0.03f;
                const float delayed = pre_[pre_i_];
                pre_[pre_i_] = in;
                if (++pre_i_ == pre_len) pre_i_ = 0;
                float out0 = 0.0f, out1 = 0.0f;
                for (auto& k : comb_[0]) out0 += k.run(rbuf, delayed, feedback, damp);
                for (auto& a : ap_[0]) out0 = a.run(rbuf, out0);
                for (auto& k : comb_[1]) out1 += k.run(rbuf, delayed, feedback, damp);
                for (auto& a : ap_[1]) out1 = a.run(rbuf, out1);
                l += wet * out0;
                r += wet * out1;
            }
            // Peak limiter at -1 dBFS with a soft knee for anything that still overshoots.
            const float peak = std::max(std::fabs(l), std::fabs(r));
            env_ += (peak > env_ ? attack_ : release_) * (peak - env_);
            const float ceiling = 0.89f;
            const float want = env_ > ceiling ? ceiling / env_ : 1.0f;
            gain_ += (want < gain_ ? 0.5f : release_ * 8.0f) * (want - gain_);
            l *= gain_;
            r *= gain_;
            auto soft = [](float v) { const float a = std::fabs(v); return a < 0.9f ? v : std::copysign(0.9f + 0.1f * std::tanh((a - 0.9f) * 10.0f), v); };
            lr[2 * n] = soft(l);
            lr[2 * n + 1] = soft(r);
        }
    };
    const int mode = (do_hifi ? 4 : 0) | (do_wide ? 2 : 0) | (do_reverb ? 1 : 0);
    switch (mode) {
    case 1: run(std::false_type{}, std::false_type{}, std::true_type{}); break;
    case 2: run(std::false_type{}, std::true_type{}, std::false_type{}); break;
    case 3: run(std::false_type{}, std::true_type{}, std::true_type{}); break;
    case 4: run(std::true_type{}, std::false_type{}, std::false_type{}); break;
    case 5: run(std::true_type{}, std::false_type{}, std::true_type{}); break;
    case 6: run(std::true_type{}, std::true_type{}, std::false_type{}); break;
    case 7: run(std::true_type{}, std::true_type{}, std::true_type{}); break;
    default: run(std::false_type{}, std::false_type{}, std::false_type{}); break;
    }
}

}  // namespace stv::host
