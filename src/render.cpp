// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#include "render.h"

#include "analysis_cache.h"
#include "common.h"
#include "formants.h"
#include "pitch_curve.h"
#include "timing.h"
#include "world_model.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace tainah {
namespace {

// Linear interpolation between two neighbouring source bins.
struct BinSource {
    int left = 0, right = 0;
    double fraction = 0.0;
};

BinSource bin_source(double source_bin, int bins) {
    BinSource s;
    s.left = static_cast<int>(source_bin);
    s.right = std::min(s.left + 1, bins - 1);
    s.fraction = source_bin - s.left;
    return s;
}

double piecewise(double x, const double *xs, const double *ys, int n) {
    if (x <= xs[0]) return ys[0];
    for (int i = 1; i < n; ++i) {
        if (x <= xs[i]) {
            const double span = xs[i] - xs[i - 1];
            const double t = span > 1e-9 ? (x - xs[i - 1]) / span : 0.0;
            return ys[i - 1] + t * (ys[i] - ys[i - 1]);
        }
    }
    return ys[n - 1];
}

double db_to_power(double db) { return std::pow(10.0, db / 10.0); }

// Median voiced F0 over the oto.ini region, 0 when it has no voiced frame.
double median_voiced_f0(const WorldModel &m, size_t start, size_t end, uint32_t sample_rate) {
    std::vector<double> voiced;
    const double last = double(m.frames() - 1);
    const size_t first_frame = static_cast<size_t>(std::clamp((start * 1000.0 / sample_rate) / m.frame_period, 0.0, last));
    const size_t end_frame = static_cast<size_t>(std::clamp((end * 1000.0 / sample_rate) / m.frame_period, 0.0, double(m.frames())));
    for (size_t k = first_frame; k < end_frame; ++k)
        if (m.f0[k] > 0.0) voiced.push_back(m.f0[k]);
    if (voiced.empty()) return 0.0;
    const size_t mid = voiced.size() / 2;
    std::nth_element(voiced.begin(), voiced.begin() + mid, voiced.end());
    return voiced[mid];
}

// ---- Time-invariant per-bin shaping -----------------------------------------

struct StaticShaping {
    std::vector<double> filter;     // envelope gain per bin
    std::vector<double> air_weight; // extra aperiodicity per bin
};

double tension_gain(double tension, double hz) {
    if (std::abs(tension) <= 1e-6) return 1.0;
    const double t = tension / 100.0;
    double db = 0.0;
    if (t > 0) {
        db += 3.5 * t * std::exp(-0.5 * sqr((hz - 1400.0) / 700.0));
        db += 1.8 * t * std::clamp((hz - 2800.0) / 2000.0, 0.0, 1.0);
        db -= 1.5 * t * std::exp(-0.5 * sqr(hz / 160.0));
    } else {
        const double nt = -t;
        db += 2.0 * nt * std::exp(-0.5 * sqr(hz / 220.0));
        db -= 3.8 * nt * std::clamp((hz - 1000.0) / 2500.0, 0.0, 1.0);
    }
    return db_to_power(db);
}

double warmth_gain(double warmth, double hz) {
    if (std::abs(warmth) <= 1e-6) return 1.0;
    const double w = warmth / 100.0;
    return db_to_power(4.0 * w * std::exp(-0.5 * sqr((hz - 220.0) / 100.0)));
}

StaticShaping build_static_shaping(const RenderParams &p, int bins, int fft_size) {
    const auto *o = p.o;
    StaticShaping s;
    s.filter.resize(bins);
    s.air_weight.assign(bins, 0.0);
    for (int bin = 0; bin < bins; ++bin) {
        const double hz = double(bin) * o->sample_rate / fft_size;
        const double tilt = std::pow(std::max(1.0, hz / 1000.0), -std::clamp(o->gender, -100.0, 100.0) / 200.0);
        const double high_cut = o->high_frequency_cutoff > 0 && hz > o->high_frequency_cutoff ?
            std::exp(-6.0 * (hz - o->high_frequency_cutoff) / o->sample_rate) : 1.0;
        double air_boost = 1.0;
        if (p.airiness > 1e-6) {
            const double a = p.airiness / 100.0;
            const double trans = std::clamp((hz - 3200.0) / 3800.0, 0.0, 1.0);
            s.air_weight[bin] = a * 0.85 * trans;
            const double shelf_db = 2.5 * a * std::clamp((hz - 4500.0) / 4000.0, 0.0, 1.0);
            air_boost = db_to_power(shelf_db);
        }
        s.filter[bin] = tilt * high_cut * tension_gain(p.tension, hz) * warmth_gain(p.warmth, hz) * air_boost;
    }
    return s;
}

// ---- Vowel formant warp ------------------------------------------------------

struct VowelPlan {
    FormantEstimate source;          // analysed F1-F3 of the source vowel
    double t1 = 0, t2 = 0, t3 = 0;   // target formants
    double t4 = 0;                   // upper anchor, kept fixed
    std::vector<double> eq_gain;     // nasality, rhotic and singer's formant EQ
    double transition_start_ms = 0.0;
    double transition_duration_ms = 80.0;
};

std::vector<double> vowel_eq(const RenderParams &p, const VowelPlan &v, int bins, int fft_size) {
    std::vector<double> gain(bins, 1.0);
    const double rhotic = p.f3_ratio < 0.88 ? std::clamp((0.88 - p.f3_ratio) / 0.38, 0.0, 1.0) : 0.0;
    for (int bin = 0; bin < bins; ++bin) {
        const double hz = double(bin) * p.o->sample_rate / fft_size;
        double db = 0.0;
        if (p.nasality > 1e-6) {
            // Acoustic nasality: low nasal pole ~270 Hz, anti-formant notch ~1.38*F1, F1 damping.
            db += 3.5 * p.nasality * std::exp(-0.5 * sqr((hz - 270.0) / 75.0));
            db -= 6.0 * p.nasality * std::exp(-0.5 * sqr((hz - (v.t1 * 1.38)) / 110.0));
            db -= 3.0 * p.nasality * std::exp(-0.5 * sqr((hz - v.t1) / 90.0));
            db -= 2.0 * p.nasality * std::clamp((hz - 2600.0) / 1800.0, 0.0, 1.0);
        }
        if (rhotic > 1e-6) {
            // Retroflex/rhotic R: merged F2-F3 boost and sublingual notch above F3.
            db += 3.8 * rhotic * std::exp(-0.5 * sqr((hz - v.t3) / 160.0));
            db -= 4.5 * rhotic * std::exp(-0.5 * sqr((hz - (v.t3 + 550.0)) / 260.0));
        }
        if (std::abs(p.singers_formant) > 1e-6) {
            // Singer's formant (~3 kHz ring / projection).
            db += 6.5 * p.singers_formant * std::exp(-0.5 * sqr((hz - 3000.0) / 420.0));
        }
        gain[bin] = db_to_power(db);
    }
    return gain;
}

VowelPlan plan_vowel(const RenderParams &p, const WorldModel &m, size_t start, double source_duration, double larynx_ratio) {
    const auto *o = p.o;
    VowelPlan v;
    const double region_start = start * 1000.0 / o->sample_rate;
    v.source = estimate_formants(m, region_start + std::clamp(o->consonant_ms, 0.0, source_duration),
                                 region_start + source_duration);
    if (!v.source.ok) { v.source.f1 = 500.0; v.source.f2 = 1500.0; v.source.f3 = 2500.0; }
    const auto &e = v.source;
    const double nyquist = o->sample_rate / 2.0;
    v.t3 = std::clamp(e.f3 * p.f3_ratio * larynx_ratio, std::max(e.f2 * p.f2_ratio * larynx_ratio + 250.0, 1500.0), nyquist * 0.9);
    v.t1 = std::clamp(e.f1 * p.f1_ratio * larynx_ratio, 150.0, std::min(v.t3 - 450.0, 1150.0));
    v.t2 = std::clamp(e.f2 * p.f2_ratio * larynx_ratio, std::max(v.t1 + 250.0, 550.0), std::min(v.t3 - 200.0, 3400.0));
    v.t4 = std::clamp((e.f3 + 1200.0) * larynx_ratio, v.t3 + 300.0, nyquist * 0.95);
    v.eq_gain = vowel_eq(p, v, m.bins, m.fft_size);
    // The warp starts shortly before the consonant boundary.
    const double boundary = p.has_target_consonant ? p.target_consonant_ms : std::max(0.0, o->consonant_ms);
    const double lead = std::min(boundary * 0.65, 55.0);
    v.transition_start_ms = std::max(0.0, boundary - lead);
    v.transition_duration_ms = std::max(70.0, lead + 55.0);
    return v;
}

double vowel_weight(const VowelPlan &v, double time) {
    if (time <= v.transition_start_ms) return 0.0;
    if (time >= v.transition_start_ms + v.transition_duration_ms) return 1.0;
    const double u = (time - v.transition_start_ms) / v.transition_duration_ms;
    return 0.5 * (1.0 - std::cos(3.14159265358979323846 * u));
}

// ---- Per-frame voice effects -------------------------------------------------

// Modulation depth at `time` (ms on the render timeline): the curve when present, else the scalar.
double modulation_depth_at(const RenderParams &p, double time) {
    if (!p.modulation_curve_count) return p.modulation_depth;
    const lt_curve_point *c = p.modulation_curve;
    const uint32_t n = p.modulation_curve_count;
    if (time <= c[0].time_ms) return c[0].value;
    for (uint32_t i = 1; i < n; ++i) {
        if (time > c[i].time_ms) continue;
        const double f = (time - c[i-1].time_ms) / (c[i].time_ms - c[i-1].time_ms);
        return c[i-1].value + f * (c[i].value - c[i-1].value);
    }
    return c[n-1].value;
}

// True when modulation can be non-zero anywhere in the render.
bool modulation_active(const RenderParams &p) {
    if (p.modulation_depth > 1e-6) return true;
    for (uint32_t i = 0; i < p.modulation_curve_count; ++i) {
        if (p.modulation_curve[i].value > 1e-6) return true;
    }
    return false;
}

// Multiplier on target F0 following the source's own F0 movement (vibrato blend).
double modulation_multiplier(double depth, double source_f0, double source_median) {
    if (depth <= 1e-6 || source_median <= 20.0 || source_f0 <= 20.0) return 1.0;
    return 1.0 + (depth / 100.0) * (source_f0 / source_median - 1.0);
}

struct Humanize { double jitter_cents = 0.0, shimmer_gain = 1.0; };

Humanize humanize_at(double amount, double time) {
    Humanize h;
    if (amount <= 1e-6 || time <= 15.0) return h;
    const double a = amount / 100.0;
    const double sec = time / 1000.0;
    const double flutter = std::sin(2.0 * kPi * 4.6 * sec) * 0.5 +
                           std::sin(2.0 * kPi * 5.8 * sec + 1.2) * 0.35 +
                           std::sin(2.0 * kPi * 7.1 * sec + 2.4) * 0.15;
    h.jitter_cents = a * 12.0 * flutter;
    const double shimmer_db = a * 0.6 * std::sin(2.0 * kPi * 5.2 * sec + 0.7);
    h.shimmer_gain = std::pow(10.0, shimmer_db / 20.0);
    return h;
}

struct Growl { double amplitude = 1.0, breath = 0.0; };

Growl growl_at(double amount, double source_f0, double time, size_t frame) {
    Growl g;
    if (amount <= 1e-6 || source_f0 <= 0.0) return g;
    const double a = amount / 100.0;
    const double chaos = std::sin(2.0 * kPi * 55.0 * (time / 1000.0));
    g.amplitude = 1.0 - a * 0.35 * (1.0 + chaos);
    g.breath = a * 0.25 * (0.5 + 0.5 * std::sin(17.3 * frame));
    return g;
}

constexpr double kSibilanceLow = 5000.0, kSibilanceHigh = 9500.0;
bool in_sibilance_band(double hz) { return hz >= kSibilanceLow && hz <= kSibilanceHigh; }

// Dynamic de-esser: attenuation of the sibilance band, stronger when it
// dominates the frame and for unvoiced frames.
double deesser_gain(double amount, const std::vector<double> &envelope, double source_f0, uint32_t sample_rate, int fft_size) {
    if (amount <= 1e-6) return 1.0;
    double sibilance = 0.0, total = 0.0;
    for (size_t b = 0; b < envelope.size(); ++b) {
        const double hz = double(b) * sample_rate / fft_size;
        total += envelope[b];
        if (in_sibilance_band(hz)) sibilance += envelope[b];
    }
    if (total <= 1e-12) return 1.0;
    const double ratio = sibilance / total;
    const double dominance = source_f0 > 0.0 ? std::min(1.0, ratio * 20.0 + 0.25) : std::min(1.0, ratio * 5.0 + 0.50);
    return std::pow(10.0, -(amount / 100.0) * 12.0 * dominance / 20.0);
}

// ---- Output post-processing --------------------------------------------------

void apply_saturation(float *pcm, uint64_t length, double saturation) {
    if (std::abs(saturation) <= 1e-6) return;
    const double s = saturation / 100.0;
    if (s > 0.0) {
        // Normalised tanh drive.
        const double alpha = 1.0 + s * 2.5;
        const double inv_tanh_alpha = 1.0 / std::tanh(alpha);
        for (uint64_t i = 0; i < length; ++i) {
            const double x = std::clamp(double(pcm[i]), -1.0, 1.0);
            pcm[i] = static_cast<float>(std::tanh(alpha * x) * inv_tanh_alpha);
        }
    } else {
        // Gentle peak softening.
        const double att = -s * 0.2;
        for (uint64_t i = 0; i < length; ++i) {
            const double x = pcm[i];
            pcm[i] = static_cast<float>(x * (1.0 - att * std::abs(x)));
        }
    }
}

// Boost or soften the first 60 ms of the note.
void apply_attack_edge(float *pcm, uint64_t length, uint32_t sample_rate, double attack_edge) {
    if (std::abs(attack_edge) <= 1e-6) return;
    const double e = attack_edge / 100.0;
    for (uint64_t i = 0; i < length; ++i) {
        const double t_ms = i * 1000.0 / sample_rate;
        if (t_ms > 60.0) break;
        const double gain = e > 0 ? 1.0 + e * 0.65 * std::exp(-t_ms / 15.0)
                                  : 1.0 - (-e) * 0.75 * std::exp(-t_ms / 12.0);
        pcm[i] = static_cast<float>(pcm[i] * gain);
    }
}

} // namespace

int32_t render(const RenderParams &p, lt_pcm *out, lt_error *error) {
    const auto *o = p.o;
    const auto output_length = static_cast<uint64_t>(std::llround(o->duration_ms * o->sample_rate / 1000.0));
    if (!output_length || output_length > INT32_MAX) {
        set_error(error, kInvalidArgument, "requested duration out of range"); return kInvalidArgument;
    }
    size_t start = 0, end = 0;
    if (!source_region(o, start, end)) {
        set_error(error, kInsufficientCoverage, "oto.ini source region has insufficient coverage"); return kInsufficientCoverage;
    }
    int32_t analysis_status = kOk;
    const std::shared_ptr<const WorldModel> source = obtain_analysis(o, error, analysis_status);
    if (!source) return analysis_status ? analysis_status : kInsufficientCoverage;

    const int bins = source->bins;
    const int fft_size = source->fft_size;
    const double frame_period = source->frame_period;
    const double source_duration = (end - start) * 1000.0 / o->sample_rate;
    const double region_start_ms = start * 1000.0 / o->sample_rate;
    const double nyquist = o->sample_rate / 2.0;

    const double source_f0_median = modulation_active(p) || std::abs(p.adaptive_larynx) > 1e-6 ?
        median_voiced_f0(*source, start, end, o->sample_rate) : 0.0;

    // Adaptive larynx: formants follow a fraction of the pitch change.
    double larynx_ratio = 1.0;
    if (std::abs(p.adaptive_larynx) > 1e-6 && source_f0_median > 20.0 && o->pitch_hz > 20.0) {
        const double target_pitch = o->pitch_hz * std::pow(2.0, o->pitch_cents / 1200.0);
        larynx_ratio = std::clamp(std::pow(target_pitch / source_f0_median, (p.adaptive_larynx / 100.0) * 0.18), 0.5, 2.0);
    }
    const double formant_ratio = std::pow(2.0, p.formant_shift / 400.0) * larynx_ratio;

    const StaticShaping shaping = build_static_shaping(p, bins, fft_size);
    VowelPlan vowel;
    std::vector<BinSource> bin_map(bins);
    if (p.vowel_active) {
        vowel = plan_vowel(p, *source, start, source_duration, larynx_ratio);
    } else {
        for (int bin = 0; bin < bins; ++bin)
            bin_map[bin] = bin_source(std::clamp(bin / formant_ratio, 0.0, double(bins - 1)), bins);
    }
    std::vector<double> eq_gain(bins, 1.0);
    const double breath = std::clamp(o->breathiness / 100.0, 0.0, 0.95);

    WorldModel target;
    target.sample_rate = source->sample_rate;
    target.frame_period = frame_period;
    target.fft_size = fft_size;
    target.bins = bins;
    const size_t frames = static_cast<size_t>(std::ceil(o->duration_ms / frame_period)) + 2;
    target.f0.reserve(frames);
    target.spectrogram.reserve(frames);
    target.aperiodicity.reserve(frames);

    for (size_t i = 0; i < frames; ++i) {
        if (cancelled(o)) { set_error(error, kCancelled, "render cancelled"); return kCancelled; }
        const double time = std::min(o->duration_ms, i * frame_period);
        const double mapped = source_time(o, time, source_duration);
        const double pos = std::clamp((region_start_ms + mapped) / frame_period, 0.0, double(source->frames() - 1));
        const size_t left = static_cast<size_t>(pos);
        const size_t right = std::min(left + 1, source->frames() - 1);
        const double f = pos - left;
        // Voicing follows the left frame: interpolation must not voice an
        // unvoiced consonant merely because the next frame has an F0.
        const double source_f0 = source->f0[left];

        const Humanize human = humanize_at(p.humanize, time);
        const Growl growl = growl_at(p.growl, source_f0, time, i);
        const double target_f0 = o->pitch_hz *
            std::pow(2.0, (pitch_cents(o, time) + o->pitch_cents + human.jitter_cents) / 1200.0) *
            modulation_multiplier(modulation_depth_at(p, time), source_f0, source_f0_median);
        target.f0.push_back(source_f0 > 0 ? std::clamp(target_f0, o->f0_floor, o->f0_ceiling) : 0.0);

        const double deess = deesser_gain(p.deesser, source->spectrogram[left], source_f0, o->sample_rate, fft_size);
        const double frame_gain = human.shimmer_gain * growl.amplitude;

        if (p.vowel_active) {
            // Warp the frequency axis from the source formants towards the targets.
            const double w = vowel_weight(vowel, time);
            const auto &e = vowel.source;
            const double src_anchors[6] = {0.0, e.f1, e.f2, e.f3, vowel.t4, nyquist};
            const double dst_anchors[6] = {0.0, (1.0 - w) * e.f1 + w * vowel.t1, (1.0 - w) * e.f2 + w * vowel.t2,
                                           (1.0 - w) * e.f3 + w * vowel.t3, vowel.t4, nyquist};
            for (int bin = 0; bin < bins; ++bin) {
                const double hz = double(bin) * o->sample_rate / fft_size;
                const double warped_hz = piecewise(hz, dst_anchors, src_anchors, 6);
                bin_map[bin] = bin_source(std::clamp((warped_hz / formant_ratio) * (fft_size / double(o->sample_rate)), 0.0, double(bins - 1)), bins);
                eq_gain[bin] = (1.0 - w) + w * vowel.eq_gain[bin];
            }
        }

        const auto &env_l = source->spectrogram[left], &env_r = source->spectrogram[right];
        const auto &ap_source = source->aperiodicity[f > 0.5 ? right : left];
        auto &envelope = target.spectrogram.emplace_back(bins);
        auto &aperiodicity = target.aperiodicity.emplace_back(bins);
        for (int bin = 0; bin < bins; ++bin) {
            const BinSource &s = bin_map[bin];
            const double spectrum_left = env_l[s.left] * (1.0 - s.fraction) + env_l[s.right] * s.fraction;
            const double spectrum_right = env_r[s.left] * (1.0 - s.fraction) + env_r[s.right] * s.fraction;
            const double spectrum = spectrum_left * (1.0 - f) + spectrum_right * f;
            const double hz = double(bin) * o->sample_rate / fft_size;
            const double deess_mult = in_sibilance_band(hz) ? deess : 1.0;
            envelope[bin] = std::max(0.0, spectrum * eq_gain[bin] * shaping.filter[bin] * frame_gain * deess_mult);
            const double ap = ap_source[bin];
            const double combined_breath = std::clamp(breath + shaping.air_weight[bin] + growl.breath, 0.0, 0.98);
            aperiodicity[bin] = std::clamp(ap + combined_breath * (1.0 - ap), 0.0, 1.0);
        }
    }
    if (cancelled(o)) { set_error(error, kCancelled, "render cancelled"); return kCancelled; }

    const std::vector<double> rendered = synthesize(target, static_cast<int>(output_length));
    auto buffer = std::make_unique<float[]>(static_cast<size_t>(output_length));
    for (uint64_t i = 0; i < output_length; ++i) {
        if (!std::isfinite(rendered[i])) {
            set_error(error, kSynthesisFailed, "WORLD synthesis returned non-finite PCM"); return kSynthesisFailed;
        }
        buffer[i] = static_cast<float>(rendered[i]);
    }
    apply_saturation(buffer.get(), output_length, p.saturation);
    apply_attack_edge(buffer.get(), output_length, o->sample_rate, p.attack_edge);
    double peak = 0.0;
    for (uint64_t i = 0; i < output_length; ++i) peak = std::max(peak, double(std::abs(buffer[i])));
    if (peak <= 1e-5) { set_error(error, kSilence, "WORLD synthesis returned silence"); return kSilence; }
    if (cancelled(o)) { set_error(error, kCancelled, "render cancelled"); return kCancelled; }
    out->samples = buffer.release();
    out->length = output_length;
    out->sample_rate = o->sample_rate;
    return kOk;
}

} // namespace tainah
