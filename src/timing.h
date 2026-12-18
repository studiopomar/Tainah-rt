// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#pragma once
// Mapping between the output timeline and the oto.ini region of the source.
#include "common.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace tainah {

// oto.ini region [start, end) in samples, shared by render and analysis.
// Returns false when it is too short to work with.
inline bool source_region(const lt_render_options *o, size_t &start, size_t &end) {
    start = std::min<size_t>(o->input_length, static_cast<size_t>(std::max(0.0, o->offset_ms) * o->sample_rate / 1000.0));
    if (o->cutoff_ms > 0) {
        end = o->input_length - std::min<uint64_t>(o->input_length, static_cast<uint64_t>(o->cutoff_ms * o->sample_rate / 1000.0));
    } else if (o->cutoff_ms < 0) {
        end = std::min<uint64_t>(o->input_length, start + static_cast<uint64_t>(-o->cutoff_ms * o->sample_rate / 1000.0));
    } else {
        end = o->input_length;
    }
    return end > start && end - start >= 64;
}

// Source position (ms after offset) for output time `time` (ms).
inline double source_time(const lt_render_options *o, double time, double source_duration) {
    const double marked_begin = o->loop_start_ms - o->offset_ms;
    const double marked_end = o->loop_end_ms - o->offset_ms;
    const double tail = o->tail_start_ms - o->offset_ms;
    const bool valid_loop = std::isfinite(marked_begin) && std::isfinite(marked_end) &&
        marked_begin >= 0 && marked_end > marked_begin && marked_end <= source_duration;
    // oto.ini consonant is a length after offset, not an absolute WAV position.
    // Velocity and flag C change output time, never the source boundary.
    const double begin = valid_loop ? marked_begin : std::clamp(o->consonant_ms, 0.0, source_duration);
    const double end = valid_loop ? marked_end :
        (std::isfinite(tail) && tail > begin && tail <= source_duration ? tail : source_duration);
    const bool has_target = TAINAH_HAS_FIELD(o, has_target_consonant) && o->has_target_consonant != 0;
    const bool has_adjustment = TAINAH_HAS_FIELD(o, consonant_adjustment);
    double attack = has_target ? o->target_consonant_ms : begin;
    if (valid_loop && has_target) {
        attack = o->consonant_ms > 0 ? begin * attack / o->consonant_ms : begin;
    }
    attack *= has_adjustment ? 1.0 + o->consonant_adjustment / 100.0 : 1.0;
    if (time < attack) return std::clamp(time * begin / attack, 0.0, source_duration);
    const double tail_begin = std::isfinite(tail) && tail >= end && tail <= source_duration ? tail : source_duration;
    const double release = source_duration - tail_begin;
    // Preserve explicitly marked release audio where it fits, without shortening
    // the fixed attack to accommodate a short note.
    const double target_tail = std::max(attack, o->duration_ms - release);
    if (release > 0 && time >= target_tail && target_tail < o->duration_ms) {
        return std::clamp(tail_begin + time - target_tail, 0.0, source_duration);
    }
    // Classic UTAU stretch: a vowel shorter than the recording is truncated,
    // never accelerated through the remaining audio and its transitions; a
    // longer one is slowed down.
    const double rate = std::min(1.0, std::max(0.0, end - begin) /
        std::max(target_tail - attack, 1e-9));
    return std::clamp(begin + (time - attack) * rate, 0.0, source_duration);
}

} // namespace tainah
