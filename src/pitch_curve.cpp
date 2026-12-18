// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#include "pitch_curve.h"
#include <algorithm>
#include <cmath>

namespace tainah {
namespace {

enum Shape : uint32_t { kSmooth = 0, kLinear = 1, kEaseIn = 2, kEaseOut = 3, kHermite = 4 };

// Monotone cubic Hermite segment between points i-1 and i, with tangents
// from the neighbouring segments limited to avoid overshoot.
double hermite(const lt_pitch_point *p, uint32_t count, uint32_t i, double f) {
    const double delta = p[i].cents - p[i-1].cents;
    const double dt = p[i].time_ms - p[i-1].time_ms;
    const double slope = delta / dt;
    double m1 = delta, m2 = delta;
    if (i >= 2) {
        const double prev_dt = p[i-1].time_ms - p[i-2].time_ms;
        m1 = (dt * (p[i-1].cents - p[i-2].cents) / prev_dt + prev_dt * slope) / (prev_dt + dt) * dt;
    }
    if (i + 1 < count) {
        const double next_dt = p[i+1].time_ms - p[i].time_ms;
        m2 = (next_dt * slope + dt * (p[i+1].cents - p[i].cents) / next_dt) / (dt + next_dt) * dt;
    }
    if (std::abs(delta) < 1e-4) { m1 = 0; m2 = 0; }
    else {
        if (m1 * delta < 0) m1 = 0;
        if (m2 * delta < 0) m2 = 0;
        m1 = std::clamp(m1, -3.0 * std::abs(delta), 3.0 * std::abs(delta));
        m2 = std::clamp(m2, -3.0 * std::abs(delta), 3.0 * std::abs(delta));
    }
    const double f2 = f * f, f3 = f2 * f;
    return (2*f3 - 3*f2 + 1)*p[i-1].cents + (f3 - 2*f2 + f)*m1 +
        (-2*f3 + 3*f2)*p[i].cents + (f3 - f2)*m2;
}

} // namespace

double pitch_cents(const lt_render_options *o, double time) {
    if (!o->pitch_point_count) return 0.0;
    const auto *p = o->pitch_points;
    const uint32_t count = o->pitch_point_count;
    if (time <= p[0].time_ms) return p[0].cents;
    for (uint32_t i = 1; i < count; ++i) {
        if (time > p[i].time_ms) continue;
        const double f = (time - p[i-1].time_ms) / (p[i].time_ms - p[i-1].time_ms);
        double factor;
        switch (p[i-1].shape) {
        case kLinear: factor = f; break;
        case kEaseIn: factor = 1.0 - std::cos(f * 1.5707963267948966); break;
        case kEaseOut: factor = std::sin(f * 1.5707963267948966); break;
        case kHermite: return hermite(p, count, i, f);
        default: factor = 0.5 - 0.5 * std::cos(f * 3.141592653589793); break;
        }
        return p[i-1].cents + factor * (p[i].cents - p[i-1].cents);
    }
    return p[count-1].cents;
}

} // namespace tainah
