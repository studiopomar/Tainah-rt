// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#include "options.h"
#include "common.h"
#include <algorithm>
#include <cmath>

namespace tainah {
namespace {

bool in_range(double value, double lo, double hi) {
    return std::isfinite(value) && value >= lo && value <= hi;
}

// Analysis inputs shared by render and formant analysis.
bool valid_analysis_inputs(const lt_render_options *o) {
    return o->input && o->input_length >= 64 && o->input_length <= INT32_MAX &&
        o->sample_rate >= 8000 && o->sample_rate <= 192000 &&
        std::isfinite(o->offset_ms) && std::isfinite(o->consonant_ms) && std::isfinite(o->cutoff_ms) &&
        in_range(o->frame_period_ms, 1, 20) &&
        std::isfinite(o->f0_floor) && std::isfinite(o->f0_ceiling) &&
        o->f0_floor >= 20 && o->f0_ceiling > o->f0_floor &&
        (o->f0_method == 1 || o->f0_method == 2);
}

void resolve_vowel(const lt_render_options *o, RenderParams &p) {
    const bool requested = TAINAH_HAS_FIELD(o, has_vowel_formant) && o->has_vowel_formant != 0;
    if (!requested) return;
    p.f1_ratio = o->f1_ratio;
    p.f2_ratio = o->f2_ratio;
    if (TAINAH_HAS_FIELD(o, singers_formant)) {
        p.f3_ratio = o->f3_ratio == 0.0 ? 1.0 : o->f3_ratio;
        p.nasality = o->nasality;
        p.singers_formant = o->singers_formant;
    }
}

bool valid_vowel(const RenderParams &p) {
    return in_range(p.f1_ratio, 0.5, 2.0) && in_range(p.f2_ratio, 0.5, 2.0) &&
        in_range(p.f3_ratio, 0.5, 2.0) && in_range(p.nasality, 0.0, 1.0) &&
        in_range(p.singers_formant, -1.0, 1.0);
}

bool valid_advanced(const RenderParams &p) {
    return in_range(p.tension, -100, 100) && in_range(p.airiness, 0, 100) &&
        in_range(p.warmth, -100, 100) && in_range(p.attack_edge, -100, 100) &&
        in_range(p.modulation_depth, 0, 100) && in_range(p.deesser, 0, 100) &&
        in_range(p.growl, 0, 100) && in_range(p.saturation, -100, 100) &&
        in_range(p.humanize, 0, 100) && in_range(p.adaptive_larynx, -100, 100);
}

bool valid_base(const lt_render_options *o, const RenderParams &p) {
    return valid_analysis_inputs(o) &&
        std::isfinite(o->duration_ms) && o->duration_ms > 0 && o->duration_ms <= 600000 &&
        std::isfinite(o->pitch_hz) && o->pitch_hz > 0 && std::isfinite(o->gender) &&
        std::isfinite(o->pitch_cents) && std::isfinite(o->breathiness) &&
        std::isfinite(o->high_frequency_cutoff) &&
        std::isfinite(p.target_consonant_ms) && p.target_consonant_ms >= 0 &&
        in_range(p.formant_shift, -100.0, 100.0) &&
        in_range(p.consonant_adjustment, -100.0, 100.0) &&
        o->pitch_point_count <= 100000 && (!o->pitch_point_count || o->pitch_points) &&
        std::all_of(o->input, o->input + o->input_length, [](float v) { return std::isfinite(v); });
}

bool valid_modulation_curve(const lt_render_options *o) {
    if (!TAINAH_HAS_FIELD(o, modulation_curve_count) || !o->modulation_curve_count) return true;
    if (!o->modulation_curve) return false;
    for (uint32_t i = 0; i < o->modulation_curve_count; ++i) {
        const auto &point = o->modulation_curve[i];
        if (!std::isfinite(point.time_ms) || !std::isfinite(point.value) ||
            point.value < 0.0 || point.value > 100.0 ||
            (i && point.time_ms <= o->modulation_curve[i-1].time_ms)) return false;
    }
    return true;
}

bool valid_pitch_curve(const lt_render_options *o) {
    for (uint32_t i = 0; i < o->pitch_point_count; ++i) {
        const auto &point = o->pitch_points[i];
        if (!std::isfinite(point.time_ms) || !std::isfinite(point.cents) ||
            (i && point.time_ms <= o->pitch_points[i-1].time_ms)) return false;
    }
    return true;
}

} // namespace

int32_t resolve_render_params(const lt_render_options *o, RenderParams &p, lt_error *error) {
    p = RenderParams{};
    if (!o || o->struct_size < offsetof(lt_render_options, formant_shift)) {
        set_error(error, kInvalidArgument, "invalid render arguments");
        return kInvalidArgument;
    }
    p.o = o;
    if (TAINAH_HAS_FIELD(o, formant_shift)) p.formant_shift = o->formant_shift;
    if (TAINAH_HAS_FIELD(o, consonant_adjustment)) p.consonant_adjustment = o->consonant_adjustment;
    p.has_target_consonant = TAINAH_HAS_FIELD(o, has_target_consonant) && o->has_target_consonant != 0;
    if (p.has_target_consonant) p.target_consonant_ms = o->target_consonant_ms;

    resolve_vowel(o, p);
    if (TAINAH_HAS_FIELD(o, tension)) p.tension = o->tension;
    if (TAINAH_HAS_FIELD(o, airiness)) p.airiness = o->airiness;
    if (TAINAH_HAS_FIELD(o, warmth)) p.warmth = o->warmth;
    if (TAINAH_HAS_FIELD(o, attack_edge)) p.attack_edge = o->attack_edge;
    if (TAINAH_HAS_FIELD(o, modulation_depth)) p.modulation_depth = o->modulation_depth;
    if (TAINAH_HAS_FIELD(o, modulation_curve_count) && o->modulation_curve_count) {
        p.modulation_curve = o->modulation_curve;
        p.modulation_curve_count = o->modulation_curve_count;
    }
    if (TAINAH_HAS_FIELD(o, deesser)) p.deesser = o->deesser;
    if (TAINAH_HAS_FIELD(o, growl)) p.growl = o->growl;
    if (TAINAH_HAS_FIELD(o, saturation)) p.saturation = o->saturation;
    if (TAINAH_HAS_FIELD(o, humanize)) p.humanize = o->humanize;
    if (TAINAH_HAS_FIELD(o, adaptive_larynx)) p.adaptive_larynx = o->adaptive_larynx;

    // Fields a struct does not carry hold neutral values, which always pass.
    if (!valid_vowel(p)) { set_error(error, kInvalidArgument, "invalid vowel formant ratios"); return kInvalidArgument; }
    if (!valid_advanced(p)) { set_error(error, kInvalidArgument, "invalid advanced render options"); return kInvalidArgument; }
    if (!valid_base(o, p)) { set_error(error, kInvalidArgument, "invalid render arguments"); return kInvalidArgument; }
    if (!valid_pitch_curve(o)) { set_error(error, kInvalidArgument, "invalid pitch curve"); return kInvalidArgument; }
    if (!valid_modulation_curve(o)) { set_error(error, kInvalidArgument, "invalid modulation curve"); return kInvalidArgument; }

    p.vowel_active = std::abs(p.f1_ratio - 1.0) > 1e-6 || std::abs(p.f2_ratio - 1.0) > 1e-6 ||
        std::abs(p.f3_ratio - 1.0) > 1e-6 || p.nasality > 1e-6 || std::abs(p.singers_formant) > 1e-6;
    return kOk;
}

int32_t validate_analysis_options(const lt_render_options *o, lt_error *error) {
    if (!o || o->struct_size < offsetof(lt_render_options, formant_shift) || !valid_analysis_inputs(o)) {
        set_error(error, kInvalidArgument, "invalid analysis arguments");
        return kInvalidArgument;
    }
    return kOk;
}

} // namespace tainah
