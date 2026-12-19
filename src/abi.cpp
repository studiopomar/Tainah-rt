// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// C ABI entry points declared in tainah.h.
#include "tainah.h"

#include "analysis_cache.h"
#include "common.h"
#include "formants.h"
#include "options.h"
#include "render.h"
#include "timing.h"

#include <algorithm>
#include <exception>

using namespace tainah;

namespace {

void fill_formant_analysis(const lt_render_options *o, const WorldModel &m, const FormantEstimate &est,
                           lt_formant_analysis *out) {
    out->f0_hz = est.f0;
    out->f1_hz = est.f1;
    out->f2_hz = est.f2;
    out->f3_hz = est.f3;
    out->envelope_len = LT_FORMANT_ENVELOPE_POINTS;
    out->envelope_max_hz = std::min(5000.0, o->sample_rate / 2.0);
    // Resample the smoothed envelope to LT_FORMANT_ENVELOPE_POINTS from 0 Hz.
    const int bins = m.bins;
    const double hz_per_bin = m.bin_hz();
    for (uint32_t p = 0; p < LT_FORMANT_ENVELOPE_POINTS; ++p) {
        const double target_hz = (p / double(LT_FORMANT_ENVELOPE_POINTS - 1)) * out->envelope_max_hz;
        const double b = std::clamp(target_hz / hz_per_bin, 0.0, double(bins - 1));
        const int lo = static_cast<int>(b);
        const int hi = std::min(lo + 1, bins - 1);
        const double frac = b - lo;
        out->envelope_db[p] = est.smoothed_db[lo] * (1.0 - frac) + est.smoothed_db[hi] * frac;
    }
}

} // namespace

extern "C" {

uint32_t lt_abi_version(void) { return LT_ABI_VERSION; }
uint32_t lt_render_options_size(void) { return static_cast<uint32_t>(sizeof(lt_render_options)); }
const char *lt_version(void) { return kVersion; }

void lt_pcm_free(lt_pcm *pcm) {
    if (!pcm || pcm->struct_size < sizeof(lt_pcm)) return;
    delete[] pcm->samples;
    pcm->samples = nullptr;
    pcm->length = 0;
    pcm->sample_rate = 0;
}

void lt_cache_clear_memory(void) { clear_memory_cache(); }
uint64_t lt_cache_disk_usage(void) { return disk_cache_usage(); }
void lt_cache_set_disk_limit(uint64_t bytes) { set_disk_cache_cap(bytes); }
void lt_cache_clear_disk(void) {
    clear_memory_cache();
    clear_disk_cache();
}

int32_t lt_analyze_formants(const lt_render_options *o, lt_formant_analysis *out, lt_error *error) {
    if (!out || out->struct_size < sizeof(lt_formant_analysis) || !error || error->struct_size < sizeof(lt_error))
        return kInvalidArgument;
    out->f0_hz = out->f1_hz = out->f2_hz = out->f3_hz = 0.0;
    out->envelope_len = 0;
    out->envelope_max_hz = 0.0;
    std::fill(out->envelope_db, out->envelope_db + LT_FORMANT_ENVELOPE_POINTS, -120.0);
    set_error(error, kOk, "");
    if (const int32_t status = validate_analysis_options(o, error)) return status;

    size_t start = 0, end = 0;
    if (!source_region(o, start, end)) {
        set_error(error, kInsufficientCoverage, "oto.ini source region has insufficient coverage");
        return kInsufficientCoverage;
    }
    int32_t status = kOk;
    const auto model = obtain_analysis(o, error, status);
    if (!model) return status ? status : kInsufficientCoverage;

    const double source_duration = (end - start) * 1000.0 / o->sample_rate;
    const double region_start = start * 1000.0 / o->sample_rate;
    const FormantEstimate est = estimate_formants(*model, region_start + std::clamp(o->consonant_ms, 0.0, source_duration),
                                                  region_start + source_duration);
    if (!est.ok) {
        set_error(error, kInsufficientCoverage, "unable to estimate formants from vowel region");
        return kInsufficientCoverage;
    }
    fill_formant_analysis(o, *model, est, out);
    return kOk;
}

int32_t lt_render(const lt_render_options *o, lt_pcm *out, lt_error *error) {
    if (!out || out->struct_size < sizeof(lt_pcm) || !error || error->struct_size < sizeof(lt_error))
        return kInvalidArgument;
    out->samples = nullptr;
    out->length = 0;
    out->sample_rate = 0;
    set_error(error, kOk, "");
    RenderParams params;
    if (const int32_t status = resolve_render_params(o, params, error)) return status;
    if (cancelled(o)) { set_error(error, kCancelled, "render cancelled"); return kCancelled; }
    try {
        return render(params, out, error);
    } catch (const std::exception &e) {
        set_error(error, kInternalError, e.what());
        return kInternalError;
    } catch (...) {
        set_error(error, kInternalError, "unknown WORLD error");
        return kInternalError;
    }
}

} // extern "C"
