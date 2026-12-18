// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#pragma once
#include "tainah.h"

namespace tainah {

// Pitch bend in cents at `time` (ms), interpolating the caller's points by the
// shape of each segment's starting point. 0 without points.
double pitch_cents(const lt_render_options *o, double time);

} // namespace tainah
