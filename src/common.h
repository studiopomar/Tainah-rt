// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#pragma once
#include "tainah.h"
#include <cstddef>
#include <cstdio>

namespace tainah {

// Also part of the analysis cache key: change it whenever analysis output changes.
inline constexpr const char *kVersion = "tainah-rt/3.1.0-world";

enum Status : int32_t {
    kOk = 0,
    kInvalidArgument = 1,
    kCancelled = 2,
    kInsufficientCoverage = 3,
    kSynthesisFailed = 4,
    kSilence = 5,
    kInternalError = 6,
};

inline void set_error(lt_error *error, int32_t code, const char *message) {
    if (!error || error->struct_size < sizeof(lt_error)) return;
    error->code = code;
    std::snprintf(error->message, sizeof(error->message), "%s", message);
}

inline bool cancelled(const lt_render_options *o) {
    return o->cancel && o->cancel(o->cancel_user_data) != 0;
}

inline double sqr(double v) { return v * v; }
inline constexpr double kPi = 3.141592653589793;

} // namespace tainah

// True when a caller's lt_render_options is new enough to carry `field`.
#define TAINAH_HAS_FIELD(options, field) \
    ((options)->struct_size >= offsetof(lt_render_options, field) + sizeof((options)->field))
