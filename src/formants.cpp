// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#include "formants.h"
#include <algorithm>
#include <cmath>

namespace tainah {

FormantEstimate estimate_formants(const WorldModel &m, double start_ms, double end_ms) {
    FormantEstimate est;
    const int bins = m.bins;
    if (bins < 16 || m.f0.empty() || m.frame_period <= 0) return est;
    const double hz_per_bin = m.bin_hz();
    const size_t frames = m.frames();
    size_t first = static_cast<size_t>(std::clamp(start_ms / m.frame_period, 0.0, double(frames - 1)));
    size_t last = static_cast<size_t>(std::clamp(end_ms / m.frame_period, 0.0, double(frames)));
    if (last <= first + 1) { first = 0; last = frames; }

    // Average in dB over voiced frames; fall back to every frame when none is voiced.
    std::vector<double> acc(bins, 0.0);
    std::vector<double> f0s;
    size_t count = 0;
    for (int pass = 0; pass < 2 && count == 0; ++pass) {
        for (size_t i = first; i < last; ++i) {
            if (pass == 0 && !(m.f0[i] > 0.0)) continue;
            for (int b = 0; b < bins; ++b) acc[b] += 10.0 * std::log10(std::max(m.spectrogram[i][b], 1e-20));
            if (m.f0[i] > 0.0) f0s.push_back(m.f0[i]);
            ++count;
        }
    }
    if (!count) return est;
    for (double &v : acc) v /= double(count);
    if (!f0s.empty()) {
        const size_t mid = f0s.size() / 2;
        std::nth_element(f0s.begin(), f0s.begin() + mid, f0s.end());
        est.f0 = f0s[mid];
    }

    // CheapTrick envelopes are already harmonic-free, so a light ~80 Hz moving
    // average is enough to stabilise the peaks.
    const int hw = std::max(1, static_cast<int>(80.0 / hz_per_bin));
    std::vector<double> prefix(bins + 1, 0.0);
    for (int b = 0; b < bins; ++b) prefix[b + 1] = prefix[b] + acc[b];
    est.smoothed_db.resize(bins);
    for (int b = 0; b < bins; ++b) {
        const int lo = std::max(0, b - hw), hi = std::min(bins - 1, b + hw);
        est.smoothed_db[b] = (prefix[hi + 1] - prefix[lo]) / double(hi - lo + 1);
    }

    const auto &s = est.smoothed_db;
    // Parabolic interpolation of a peak bin to Hz.
    auto refine = [&](int b) {
        if (b <= 0 || b >= bins - 1) return b * hz_per_bin;
        const double a = s[b - 1], c = s[b], d = s[b + 1];
        const double denom = a - 2.0 * c + d;
        const double delta = std::abs(denom) > 1e-12 ? std::clamp(0.5 * (a - d) / denom, -0.5, 0.5) : 0.0;
        return (b + delta) * hz_per_bin;
    };
    auto find_peak = [&](double lo_hz, double hi_hz) -> double {
        const int lo = std::clamp(static_cast<int>(lo_hz / hz_per_bin), 1, bins - 2);
        const int hi = std::clamp(static_cast<int>(hi_hz / hz_per_bin), 1, bins - 2);
        if (hi <= lo) return 0.0;
        int best = -1;
        for (int b = lo; b <= hi; ++b)
            if (s[b] >= s[b - 1] && s[b] > s[b + 1] && (best < 0 || s[b] > s[best])) best = b;
        if (best < 0) {
            // Merged formants (back vowels): use the strongest shoulder.
            double best_curv = -1e300;
            for (int b = lo; b <= hi; ++b) {
                const double curv = -(s[b - 1] - 2.0 * s[b] + s[b + 1]);
                if (curv > best_curv) { best_curv = curv; best = b; }
            }
        }
        return best < 0 ? 0.0 : refine(best);
    };
    const double nyquist = m.sample_rate / 2.0;
    est.f1 = find_peak(200.0, 1100.0);
    if (est.f1 <= 0.0) est.f1 = 500.0;
    est.f2 = find_peak(std::max(est.f1 + 250.0, 600.0), std::min(3200.0, nyquist * 0.8));
    if (est.f2 <= 0.0) est.f2 = std::max(est.f1 + 700.0, 1500.0);
    est.f3 = find_peak(est.f2 + 250.0, std::min(4500.0, nyquist * 0.9));
    if (est.f3 <= 0.0) est.f3 = std::min(est.f2 + 1000.0, nyquist * 0.9);
    est.ok = true;
    return est;
}

} // namespace tainah
