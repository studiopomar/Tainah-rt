// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#pragma once
#include "tainah.h"

namespace tainah {

// lt_render_options with every optional ABI v2 extension resolved: fields a
// caller's (older, smaller) struct does not carry take their neutral value.
struct RenderParams {
    const lt_render_options *o = nullptr; // base fields are read from here
    const lt_curve_point *modulation_curve = nullptr; // optional time-varying modulation depth
    uint32_t modulation_curve_count = 0;

    double formant_shift = 0.0;        // -100..100
    double consonant_adjustment = 0.0; // -100..100
    bool has_target_consonant = false;
    double target_consonant_ms = 0.0;

    bool vowel_active = false; // any vowel-formant setting away from neutral
    double f1_ratio = 1.0, f2_ratio = 1.0, f3_ratio = 1.0;
    double nasality = 0.0;
    double singers_formant = 0.0;

    double tension = 0.0;
    double airiness = 0.0;
    double warmth = 0.0;
    double attack_edge = 0.0;
    double modulation_depth = 0.0;
    double deesser = 0.0;
    double growl = 0.0;
    double saturation = 0.0;
    double humanize = 0.0;
    double adaptive_larynx = 0.0;
};

// Resolves and validates render options. Returns 0, or kInvalidArgument with
// `error` describing the first problem.
int32_t resolve_render_params(const lt_render_options *o, RenderParams &params, lt_error *error);

// Validates the subset of options lt_analyze_formants uses.
int32_t validate_analysis_options(const lt_render_options *o, lt_error *error);

} // namespace tainah
