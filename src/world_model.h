// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#pragma once
// Thin C++ layer over the WORLD vocoder: whole-recording analysis into an
// F0 / spectral envelope / aperiodicity model, and synthesis back to PCM.
#include <cstddef>
#include <mutex>
#include <vector>

namespace tainah {

enum class F0Method { Harvest = 1, Dio = 2 };

struct AnalysisSettings {
    double frame_period_ms = 5.0;
    double f0_floor = 55.0;
    double f0_ceiling = 1760.0;
    F0Method method = F0Method::Harvest;
};

struct WorldModel {
    int sample_rate = 0;
    double frame_period = 0.0; // ms
    int fft_size = 0;
    int bins = 0;              // fft_size / 2 + 1
    std::vector<double> f0;    // Hz per frame, 0 when unvoiced
    std::vector<std::vector<double>> spectrogram;
    std::vector<std::vector<double>> aperiodicity;

    size_t frames() const { return f0.size(); }
    bool complete() const {
        return f0.size() >= 2 && spectrogram.size() == f0.size() &&
            aperiodicity.size() == f0.size() && bins > 0;
    }
    double bin_hz() const { return double(sample_rate) / fft_size; }
};

// F0 (Harvest, or DIO refined by StoneMask), CheapTrick envelope and D4C
// aperiodicity for the complete signal.
WorldModel analyze(const std::vector<double> &signal, int sample_rate, const AnalysisSettings &settings);

// WORLD synthesis of exactly `length` samples; all zeros for an empty model.
std::vector<double> synthesize(const WorldModel &model, int length);

// WORLD's random generator is process-global: CheapTrick, D4C and Synthesis
// reseed and consume it, so overlapping calls could change the PCM. Every
// WORLD call is made under this lock.
std::recursive_mutex &world_mutex();

} // namespace tainah
