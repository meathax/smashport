#include "stv/snd/hifi.hpp"

#include "ym_chip.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>

namespace stv::snd {

namespace {
constexpr double kPi = 3.14159265358979323846;

double bessel_i0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 40; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < 1e-12 * sum) break;
    }
    return sum;
}

// Kaiser-windowed sinc low-pass: cutoff c in cycles per sample, half width w samples.
double windowed_sinc(double u, double c, double w, double beta) {
    if (std::fabs(u) >= w) return 0.0;
    const double x = 2.0 * c * u;
    const double sinc = std::fabs(x) < 1e-12 ? 1.0 : std::sin(kPi * x) / (kPi * x);
    const double r = u / w;
    return 2.0 * c * sinc * bessel_i0(beta * std::sqrt(1.0 - r * r)) / bessel_i0(beta);
}

constexpr int kSineBits = 12;
constexpr int kSineSize = 1 << kSineBits;

// attenuation_to_volume(0): the 13-bit full-scale operator magnitude.
constexpr double kOpPeak = 8168.0;
constexpr uint32_t kEgQuiet = 0x380;     // fm_operator::EG_QUIET

struct Tables {
    float sine[kSineSize + 1];
    float decim[HiResFm::kDecimTaps];
    float amp[1024];
    Tables() {
        for (int i = 0; i <= kSineSize; ++i) sine[i] = float(std::sin(2.0 * kPi * i / kSineSize));
        const double fs = double(kYmRate) * HiResFm::kOs;
        const double half = double(HiResFm::kDecimTaps) / 2.0;
        double sum = 0;
        for (int m = 0; m < HiResFm::kDecimTaps; ++m) {
            const double u = m - (HiResFm::kDecimTaps - 1) / 2.0;
            decim[m] = float(windowed_sinc(u, 21000.0 / fs, half, 9.0));
            sum += decim[m];
        }
        for (float& d : decim) d = float(d / sum);
        for (int a = 0; a < 1024; ++a) amp[a] = float(kOpPeak * std::exp2(-double(a) / 64.0));
    }
};
const Tables& tables() { static const Tables t; return t; }

inline double fast_floor(double x) noexcept {
    const double f = double(int64_t(x));
    return f - (x < f ? 1.0 : 0.0);
}

inline float sine_cycles(const float* tab, double phase) {
    phase -= fast_floor(phase);
    const double p = phase * kSineSize;
    const int idx = int(p);
    const int i = idx & (kSineSize - 1);
    const float f = float(p - idx);
    return tab[i] + (tab[i + 1] - tab[i]) * f;
}

// ymfm fm_channel::output_4op connection table (OPM algorithms 0-7).
constexpr uint16_t alg(int op2in, int op3in, int op4in, int op1out, int op2out, int op3out) {
    return uint16_t(op2in | (op3in << 1) | (op4in << 4) | (op1out << 7) | (op2out << 8) | (op3out << 9));
}
constexpr uint16_t kAlgorithm[8] = {
    alg(1, 2, 3, 0, 0, 0), alg(0, 5, 3, 0, 0, 0), alg(0, 2, 6, 0, 0, 0), alg(1, 0, 7, 0, 0, 0),
    alg(1, 0, 3, 0, 1, 0), alg(1, 1, 1, 0, 1, 1), alg(1, 0, 0, 0, 1, 1), alg(0, 0, 0, 1, 1, 1),
};
}  // namespace

// --------------------------------------------------------------------------- HiResFm
HiResFm::HiResFm() { (void)tables(); reset(); }

void HiResFm::reset() {
    for (Op& o : ops_) o = Op{};
    for (auto& f : fb_) std::fill(std::begin(f), std::end(f), 0.0f);
    fb_pos_ = 0;
    std::fill(std::begin(hist_), std::end(hist_), 0.0f);
    hist_pos_ = 0;
    silent_subs_ = kDecimTaps;
}

void HiResFm::capture(YmChip& chip, float& l, float& r) {
    const Tables& t = tables();
    auto& eng = chip.engine();
    auto& regs = eng.regs();
    using Cache = ymfm::opdata_cache;

    float sub[kOs][2] = {};
    bool any_channel = false;
    for (uint32_t ch = 0; ch < 8; ++ch) {
        auto* chn = eng.debug_channel(ch);
        // Per operator: phase at the previous and this native sample, amplitude ramp.
        double ph0[4], inc[4];
        float a0[4], a1[4];
        uint32_t att_now[4];
        bool any = false;
        for (int i = 0; i < 4; ++i) {
            auto* op = chn->debug_operator(uint32_t(i));
            Op& o = ops_[ch * 4 + uint32_t(i)];
            Cache& cache = op->debug_cache();
            const uint32_t raw = op->debug_eg_attenuation();
            uint32_t att = raw >> cache.eg_shift;
            if (regs.op_lfo_am_enable(op->opoffs())) att += regs.lfo_am_offset(op->choffs());
            att = std::min<uint32_t>(att + cache.total_level, 0x3ff);
            att_now[i] = att;
            const float amp = raw > kEgQuiet ? 0.0f : t.amp[att];
            a0[i] = o.tracked ? float(o.att) : amp;
            a1[i] = amp;
            o.att = amp;            // previous sample's amplitude (linear) from here on
            any = any || amp != 0.0f || a0[i] != 0.0f;

            // Phase: ymfm keeps 10.10 fixed point; phase() exposes the 10-bit sine
            // index. Track a float phase that advances by the chip's step and stays
            // inside that index's interval (sub-LSB precision, chip-exact pitch).
            const uint32_t step_reg = cache.phase_step == Cache::PHASE_STEP_DYNAMIC
                ? regs.compute_phase_step(op->choffs(), op->opoffs(), cache, 0)
                : cache.phase_step;
            const double step = double(step_reg) / double(1u << 20);
            const double lo = double(op->phase() & 0x3ff) / 1024.0;
            constexpr double q = 1.0 / 1024.0;
            if (!o.tracked) { o.phase = lo + 0.5 * q - step; o.tracked = true; }
            double pred = o.phase + step;
            pred -= fast_floor(pred);
            double d = pred - lo;
            d -= fast_floor(d + 0.5);
            double cur;
            if (d >= 0.0 && d < q) cur = pred;
            else if (d > -2.0 * q && d < 3.0 * q) cur = lo + std::clamp(d, 0.02 * q, 0.98 * q);
            else { cur = lo + 0.5 * q; o.phase = cur - step; }      // key-on restart or a jump
            double dd = cur - (o.phase + step);
            dd -= fast_floor(dd + 0.5);
            ph0[i] = o.phase;
            inc[i] = step + dd;
            o.phase = cur;
            o.step = step;
        }
        const uint32_t choffs = ch;
        float* fb = fb_[ch];
        if (!any) {
            for (int s = 0; s < 2 * kOs; ++s) fb[s] = 0.0f;
            continue;
        }
        any_channel = true;
        const uint32_t ops = kAlgorithm[regs.ch_algorithm(choffs) & 7];
        const uint32_t feedback = regs.ch_feedback(choffs);
        const bool out0 = regs.ch_output_0(choffs) != 0, out1 = regs.ch_output_1(choffs) != 0;
        const bool noise = regs.noise_enable() && ch == 7;
        float noise_value = 0.0f;
        if (noise) {
            const float v = float((att_now[3] ^ 0x3ffu) << 1);
            noise_value = (regs.noise_state() & 1) ? -v : v;
        }
        float gl = 0.0f, gr = 0.0f;
        if (out0 && out1) gl = gr = 0.2f;
        else if (out0) gl = 0.1f * (1.0f + width_), gr = 0.1f * (1.0f - width_);
        else if (out1) gr = 0.1f * (1.0f + width_), gl = 0.1f * (1.0f - width_);
        gl /= 32768.0f; gr /= 32768.0f;

        for (int s = 0; s < kOs; ++s) {
            const float f = float(s + 1) / float(kOs);
            const int pos = (fb_pos_ + s) % (2 * kOs);
            const float older = fb[pos], newer = fb[(pos + kOs) % (2 * kOs)];
            float opout[8];
            opout[0] = 0.0f;
            // operator 1 with self-feedback: (O1[n-1] + O1[n-2]) >> (10 - FB) in 1/1024 cycles
            const double fbmod = feedback ? double(older + newer) / double(1u << (10 - feedback)) / 1024.0 : 0.0;
            auto value = [&](int i, double mod) {
                const float a = a0[i] + (a1[i] - a0[i]) * f;
                if (a == 0.0f) return 0.0f;
                return a * sine_cycles(t.sine, ph0[i] + inc[i] * f + 0.5 / 1024.0 + mod);
            };
            opout[1] = value(0, fbmod);
            fb[pos] = opout[1];
            opout[2] = value(1, double(opout[ops & 1]) / 2048.0);
            opout[5] = opout[1] + opout[2];
            opout[3] = value(2, double(opout[(ops >> 1) & 7]) / 2048.0);
            opout[6] = opout[1] + opout[3];
            opout[7] = opout[2] + opout[3];
            float result = noise ? noise_value : value(3, double(opout[(ops >> 4) & 7]) / 2048.0);
            if (ops & (1u << 7)) result += opout[1];
            if (ops & (1u << 8)) result += opout[2];
            if (ops & (1u << 9)) result += opout[3];
            sub[s][0] += result * gl;
            sub[s][1] += result * gr;
        }
    }
    fb_pos_ = (fb_pos_ + kOs) % (2 * kOs);

    // Decimate: push the sub-samples, then one linear-phase FIR output.
    if (!any_channel && silent_subs_ >= kDecimTaps) {
        l = r = 0.0f;
        return;
    }
    for (int s = 0; s < kOs; ++s) {
        const std::size_t p0 = hist_pos_ * 2;
        const std::size_t p1 = (hist_pos_ + std::size_t(kDecimTaps)) * 2;
        hist_[p0] = hist_[p1] = sub[s][0];
        hist_[p0 + 1] = hist_[p1 + 1] = sub[s][1];
        if (++hist_pos_ == std::size_t(kDecimTaps)) hist_pos_ = 0;
    }
    if (any_channel) silent_subs_ = 0;
    else if (silent_subs_ < kDecimTaps) silent_subs_ += kOs;
    double acc_l = 0, acc_r = 0;
    const float* const h = hist_ + hist_pos_ * 2;
    const float* const d = t.decim;
    for (std::size_t m = 0; m < std::size_t(kDecimTaps); ++m) {
        const double dm = double(d[m]);
        acc_l += dm * h[m * 2];
        acc_r += dm * h[m * 2 + 1];
    }
    l = float(acc_l);
    r = float(acc_r);
}

// --------------------------------------------------------------------------- HiFiMixer
namespace {
constexpr int kFmHalf = 32;            // resampler half width (input samples)
constexpr int kFmPhases = 256;
constexpr int kStepHalf = 16;          // band-limited step half width (output samples)
constexpr int kStepRes = 64;           // table points per output sample
}  // namespace

struct MixTables {
    uint32_t rate{};
    std::vector<float> fm;     // [(kFmPhases + 1) * 2 * kFmHalf]
    std::vector<float> step;   // [2 * kStepHalf * kStepRes + 1]
    explicit MixTables(uint32_t r) : rate(r) {
        const double cut = std::min(20500.0, 0.427 * r);
        fm.resize(std::size_t(kFmPhases + 1) * 2 * kFmHalf);
        for (int p = 0; p <= kFmPhases; ++p) {
            double sum = 0;
            float* row = &fm[std::size_t(p) * 2 * kFmHalf];
            for (int t = 0; t < 2 * kFmHalf; ++t) {
                const double u = double(p) / kFmPhases + (kFmHalf - 1) - t;
                row[t] = float(windowed_sinc(u, cut / double(kYmRate), kFmHalf, 8.0));
                sum += row[t];
            }
            for (int t = 0; t < 2 * kFmHalf; ++t) row[t] = float(row[t] / sum);
        }
        // Integrated windowed sinc (band-limited unit step) over [-half, half].
        const int n = 2 * kStepHalf * kStepRes;
        step.resize(std::size_t(n) + 1);
        const double c = std::min(20000.0, 0.42 * r) / r;
        const int sub = 8;
        double acc = 0;
        step[0] = 0;
        for (int i = 0; i < n; ++i) {
            for (int s = 0; s < sub; ++s) {
                const double u = -kStepHalf + (i + (s + 0.5) / sub) / kStepRes;
                acc += windowed_sinc(u, c, kStepHalf, 8.0) / (kStepRes * sub);
            }
            step[std::size_t(i) + 1] = float(acc);
        }
        for (float& v : step) v = float(v / acc);
    }
};

namespace {
const MixTables& mix_tables(uint32_t rate) {
    static std::mutex mu;
    static std::vector<std::unique_ptr<MixTables>> cache;
    std::lock_guard<std::mutex> lk(mu);
    for (auto& t : cache) if (t->rate == rate) return *t;
    cache.push_back(std::make_unique<MixTables>(rate));
    return *cache.back();
}
inline double seconds(const Atto& t) { return double(t.sec) + double(t.as) * 1e-18; }
}  // namespace

HiFiMixer::HiFiMixer(uint32_t out_rate)
    : rate_(out_rate ? out_rate : 48000), latency_(latency_for(rate_)), mt_(&mix_tables(rate_)) {
    static_assert(latency_for(48000) == kLatency, "48 kHz latency stays 1 ms");
    static_assert(latency_for(8000) > kStepHalf, "latency covers the step half width");
}

void HiFiMixer::attach(const Mixer& retail, uint64_t ym_next) {
    out_index_ = retail.out_index_;
    fm_.clear();
    fm_head_ = 0;
    fm_base_ = fm_last_loud_ = ym_next;
    auto copy = [](const Fifo<Mixer::Step>& from, float level, uint32_t rate, std::vector<Step>& to,
                   std::size_t& head, float& start, float& now) {
        to.clear(); head = 0; start = now = level;
        for (const Mixer::Step* s = from.begin(); s != from.end(); ++s) {
            if (s->value != now) to.push_back(Step{double(s->index) / rate, s->value - now});
            now = s->value;
        }
    };
    copy(retail.dac_, retail.dac_level_, kDacRate, dac_, dac_head_, dac_level_, dac_now_);
    copy(retail.cvsd_, retail.cvsd_level_, kCvsdRate, cvsd_, cvsd_head_, cvsd_level_, cvsd_now_);
    dc_set_ = false;
    attached_ = true;
}

void HiFiMixer::fm_sample(float l, float r) {
    fm_.push_back(l);
    fm_.push_back(r);
    if (l != 0.0f || r != 0.0f) fm_last_loud_ = fm_end();
}

void HiFiMixer::dac(const Atto& t, uint8_t code) {
    const float v = 0.25f * (-1.0f + 2.0f * float(code) / 256.0f);
    if (v != dac_now_) dac_.push_back(Step{seconds(t), v - dac_now_});
    dac_now_ = v;
}

void HiFiMixer::cvsd(const Atto& t, int32_t sample16) {
    const float v = 0.60f * float(sample16) / 32768.0f;
    if (v != cvsd_now_) cvsd_.push_back(Step{seconds(t), v - cvsd_now_});
    cvsd_now_ = v;
}

float HiFiMixer::steps_at(std::vector<Step>& steps, std::size_t& head, float& level, double t) {
    const MixTables& mt = *mt_;
    const double w = double(kStepHalf) / rate_;
    while (head < steps.size() && steps[head].t <= t - w) level += steps[head++].delta;
    float y = level;
    for (std::size_t i = head; i < steps.size() && steps[i].t < t + w; ++i) {
        const double u = ((t - steps[i].t) * rate_ + kStepHalf) * kStepRes;
        const int k = std::clamp(int(u), 0, 2 * kStepHalf * kStepRes - 1);
        const float f = float(std::clamp(u - k, 0.0, 1.0));
        y += steps[i].delta * (mt.step[std::size_t(k)] + (mt.step[std::size_t(k) + 1] - mt.step[std::size_t(k)]) * f);
    }
    if (head > 4096) { steps.erase(steps.begin(), steps.begin() + std::ptrdiff_t(head)); head = 0; }
    return y;
}

float HiFiMixer::fm_at(double x, int ch) const {
    const int64_t i0 = int64_t(fast_floor(x));
    const int64_t first = i0 - (kFmHalf - 1);
    const int64_t n = int64_t(fm_.size() / 2 - fm_head_);
    if (first >= int64_t(fm_last_loud_) || n == 0) return 0.0f;
    const MixTables& mt = *mt_;
    const double p = (x - double(i0)) * kFmPhases;
    const int pi = std::min(int(p), kFmPhases - 1);
    const float pf = float(p - pi);
    const float* r0 = &mt.fm[std::size_t(pi) * 2 * kFmHalf];
    const float* r1 = r0 + 2 * kFmHalf;
    const float* const fm_data = fm_.data() + fm_head_ * 2;
    double acc = 0;
    for (int t = 0; t < 2 * kFmHalf; ++t) {
        const int64_t j = first + t - int64_t(fm_base_);
        if (j < 0 || j >= n) continue;
        acc += double(fm_data[std::size_t(j) * 2 + std::size_t(ch)]) * double(r0[t] + (r1[t] - r0[t]) * pf);
    }
    return float(acc);
}

bool HiFiMixer::render_to(const Mixer& retail, uint64_t ym_next, std::vector<float>& lr) {
    if (!attached_) return false;
    const uint64_t target = retail.out_index_;
    if (target < out_index_ || target - out_index_ > uint64_t(rate_) * 2 || fm_end() != ym_next) {
        attached_ = false;
        return false;
    }
    const MixTables& mt = *mt_;
    const float* const step_tab = mt.step.data();
    const double step_w = double(kStepHalf) / rate_;
    auto eval_steps = [&](std::vector<Step>& steps, std::size_t& head, float& level, double t) -> float {
        while (head < steps.size() && steps[head].t <= t - step_w) level += steps[head++].delta;
        float y = level;
        for (std::size_t i = head; i < steps.size() && steps[i].t < t + step_w; ++i) {
            const double u = ((t - steps[i].t) * rate_ + kStepHalf) * kStepRes;
            const int k = std::clamp(int(u), 0, 2 * kStepHalf * kStepRes - 1);
            const float f = float(std::clamp(u - k, 0.0, 1.0));
            y += steps[i].delta * (step_tab[std::size_t(k)] + (step_tab[std::size_t(k) + 1] - step_tab[std::size_t(k)]) * f);
        }
        if (head > 4096) { steps.erase(steps.begin(), steps.begin() + std::ptrdiff_t(head)); head = 0; }
        return y;
    };
    const float* const fm_data = fm_.data() + fm_head_ * 2;
    const int64_t fm_n = int64_t(fm_.size() / 2 - fm_head_);
    auto eval_fm_stereo = [&](double x, float& fl, float& fr) {
        const int64_t i0 = int64_t(fast_floor(x));
        const int64_t first = i0 - (kFmHalf - 1);
        if (first >= int64_t(fm_last_loud_) || fm_n == 0) { fl = fr = 0.0f; return; }
        const double p = (x - double(i0)) * kFmPhases;
        const int pi = std::min(int(p), kFmPhases - 1);
        const float pf = float(p - pi);
        const float* const r0 = &mt.fm[std::size_t(pi) * 2 * kFmHalf];
        const float* const r1 = r0 + 2 * kFmHalf;
        const int64_t j0 = first - int64_t(fm_base_);
        const int t0 = j0 < 0 ? int(std::min<int64_t>(2 * kFmHalf, -j0)) : 0;
        const int t1 = int(std::min<int64_t>(2 * kFmHalf, fm_n - j0));
        double al = 0, ar = 0;
        for (int t = t0; t < t1; ++t) {
            const double coeff = double(r0[t] + (r1[t] - r0[t]) * pf);
            const std::size_t idx = std::size_t(j0 + t) * 2;
            al += double(fm_data[idx]) * coeff;
            ar += double(fm_data[idx + 1]) * coeff;
        }
        fl = float(al);
        fr = float(ar);
    };
    const float kDc = float(1.0 - std::exp(-2.0 * 3.141592653589793 * 5.0 / double(rate_)));   // 5 Hz at any rate
    lr.reserve(lr.size() + std::size_t(target - out_index_) * 2);
    double x = 0;
    for (uint64_t k = out_index_; k < target; ++k) {
        const double t = (double(k) + 0.5 - latency_) / rate_;
        x = t * double(kYmRate) + HiResFm::kDelay;
        const float s = eval_steps(dac_, dac_head_, dac_level_, t) + eval_steps(cvsd_, cvsd_head_, cvsd_level_, t);
        float fl = 0.0f, fr = 0.0f;
        eval_fm_stereo(x, fl, fr);
        float v[2] = {fl + s, fr + s};
        if (!dc_set_) { dc_[0] = v[0]; dc_[1] = v[1]; dc_set_ = true; }
        for (int c = 0; c < 2; ++c) {
            dc_[c] += kDc * (v[c] - dc_[c]);
            lr.push_back(v[c] - dc_[c]);
        }
    }
    for (int c = 0; c < 2; ++c)
        if (std::fabs(dc_[c]) < 1e-20f) dc_[c] = 0.0f;
    out_index_ = target;
    // Keep the FM history the next window needs.
    const int64_t keep_from = int64_t(fast_floor(x)) - kFmHalf - 8;
    if (keep_from > int64_t(fm_base_)) {
        const std::size_t avail = fm_.size() / 2 - fm_head_;
        const uint64_t drop = std::min<uint64_t>(uint64_t(keep_from) - fm_base_, avail);
        fm_head_ += std::size_t(drop);
        fm_base_ += drop;
        if (fm_head_ == fm_.size() / 2) {
            fm_.clear();
            fm_head_ = 0;
        } else if (fm_head_ >= 4096 && fm_head_ * 2 >= fm_.size() / 2) {
            fm_.erase(fm_.begin(), fm_.begin() + std::ptrdiff_t(fm_head_ * 2));
            fm_head_ = 0;
        }
    }
    return true;
}

// --------------------------------------------------------------------------- PeakLimiter
void PeakLimiter::configure(uint32_t rate, float ceiling, float lookahead_ms, float release_ms) {
    n_ = std::max<std::size_t>(1, std::size_t(double(rate) * lookahead_ms / 1000.0));
    ceiling_ = ceiling;
    release_ = 1.0f - float(std::exp(-1.0 / (double(rate) * release_ms / 1000.0)));
    configured_ = true;
    reset();
}

void PeakLimiter::reset() {
    delay_.assign(n_ * 2, 0.0f);
    need_.assign(n_, 1.0f);
    smooth_.assign(n_, 1.0f);
    std::size_t cap = 1;
    while (cap < n_) cap <<= 1;
    dq_idx_.assign(cap, 0);
    dq_val_.assign(cap, 1.0f);
    dq_head_ = dq_tail_ = dq_size_ = 0;
    dq_mask_ = cap - 1;
    sample_idx_ = 0;
    pos_ = 0;
    box_sum_ = double(n_);
    gain_ = 1.0f;
}

void PeakLimiter::process(float* lr, std::size_t frames) {
    if (!configured_) configure(48000);
    const std::size_t n = n_;
    const std::size_t mask = dq_mask_;
    for (std::size_t i = 0; i < frames; ++i) {
        float l = lr[2 * i], r = lr[2 * i + 1];
        if (!std::isfinite(l)) l = 0.0f;
        if (!std::isfinite(r)) r = 0.0f;
        const float peak = std::max(std::fabs(l), std::fabs(r));
        const float new_need = peak > ceiling_ ? ceiling_ / peak : 1.0f;
        need_[pos_] = new_need;
        const uint64_t t = sample_idx_++;
        while (dq_size_ && dq_idx_[dq_head_] + n <= t) {
            dq_head_ = (dq_head_ + 1) & mask;
            --dq_size_;
        }
        if (new_need < 1.0f) {
            while (dq_size_) {
                const std::size_t back = (dq_tail_ - 1) & mask;
                if (dq_val_[back] < new_need) break;
                dq_tail_ = back;
                --dq_size_;
            }
            dq_idx_[dq_tail_] = t;
            dq_val_[dq_tail_] = new_need;
            dq_tail_ = (dq_tail_ + 1) & mask;
            ++dq_size_;
        }
        const float wmin = dq_size_ ? dq_val_[dq_head_] : 1.0f;
        box_sum_ += double(wmin) - double(smooth_[pos_]);
        smooth_[pos_] = wmin;
        // The box average of the last n window minima ramps down over the lookahead
        // (no gain step) and reaches each peak's need by the time that peak leaves
        // the delay line: every one of those n windows contains it. The outgoing
        // sample's own need only guards the ceiling against rounding in box_sum_.
        const std::size_t out = (pos_ + 1 == n) ? 0 : pos_ + 1;
        const float target = std::min(need_[out], float(box_sum_ / double(n)));
        gain_ = std::min(target, gain_ + (1.0f - gain_) * release_);
        // Output the oldest sample in the window (n - 1 samples ago).
        delay_[pos_ * 2] = l;
        delay_[pos_ * 2 + 1] = r;
        const float dl = delay_[out * 2], dr = delay_[out * 2 + 1];
        lr[2 * i] = dl * gain_;
        lr[2 * i + 1] = dr * gain_;
        pos_ = out;
    }
}

}  // namespace stv::snd
