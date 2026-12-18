// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#pragma once
#include "world_model.h"
#include <vector>

namespace tainah {

struct FormantEstimate {
    double f0 = 0.0, f1 = 0.0, f2 = 0.0, f3 = 0.0;
    std::vector<double> smoothed_db; // one value per WORLD bin
    bool ok = false;
};

// Mean log envelope of the voiced frames in [start_ms, end_ms), followed by
// peak picking for F1-F3 and the median voiced F0.
FormantEstimate estimate_formants(const WorldModel &m, double start_ms, double end_ms);

} // namespace tainah
