// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#include "world_model.h"

#include "world/cheaptrick.h"
#include "world/d4c.h"
#include "world/dio.h"
#include "world/harvest.h"
#include "world/stonemask.h"
#include "world/synthesis.h"

namespace tainah {
namespace {

constexpr double kD4CThreshold = 0.10;

// Row-pointer view of a matrix, as WORLD's C interface expects.
std::vector<double *> row_pointers(std::vector<std::vector<double>> &matrix) {
    std::vector<double *> rows(matrix.size());
    for (size_t i = 0; i < matrix.size(); ++i) rows[i] = matrix[i].data();
    return rows;
}
std::vector<const double *> row_pointers(const std::vector<std::vector<double>> &matrix) {
    std::vector<const double *> rows(matrix.size());
    for (size_t i = 0; i < matrix.size(); ++i) rows[i] = matrix[i].data();
    return rows;
}

void estimate_f0_harvest(const double *x, int length, const AnalysisSettings &s, WorldModel &m, std::vector<double> &time_axis) {
    HarvestOption option = {0};
    InitializeHarvestOption(&option);
    option.frame_period = m.frame_period;
    option.f0_floor = s.f0_floor;
    if (s.f0_ceiling > option.f0_floor) option.f0_ceil = s.f0_ceiling;
    const int frames = GetSamplesForHarvest(m.sample_rate, length, m.frame_period);
    m.f0.assign(frames, 0.0);
    time_axis.assign(frames, 0.0);
    Harvest(x, length, m.sample_rate, &option, time_axis.data(), m.f0.data());
}

void estimate_f0_dio(const double *x, int length, const AnalysisSettings &s, WorldModel &m, std::vector<double> &time_axis) {
    DioOption option = {0};
    InitializeDioOption(&option);
    option.frame_period = m.frame_period;
    option.speed = 1;
    option.f0_floor = s.f0_floor;
    if (s.f0_ceiling > option.f0_floor) option.f0_ceil = s.f0_ceiling;
    option.allowed_range = 0.1;
    const int frames = GetSamplesForDIO(m.sample_rate, length, m.frame_period);
    std::vector<double> raw_f0(frames, 0.0);
    time_axis.assign(frames, 0.0);
    Dio(x, length, m.sample_rate, &option, time_axis.data(), raw_f0.data());
    m.f0.assign(frames, 0.0);
    StoneMask(x, length, m.sample_rate, time_axis.data(), raw_f0.data(), frames, m.f0.data());
}

} // namespace

std::recursive_mutex &world_mutex() {
    static auto *mutex = new std::recursive_mutex();
    return *mutex;
}

WorldModel analyze(const std::vector<double> &signal, int sample_rate, const AnalysisSettings &settings) {
    std::lock_guard<std::recursive_mutex> lock(world_mutex());
    WorldModel m;
    m.sample_rate = sample_rate;
    m.frame_period = settings.frame_period_ms;
    const double *x = signal.data();
    const int length = static_cast<int>(signal.size());

    std::vector<double> time_axis;
    if (settings.method == F0Method::Dio) estimate_f0_dio(x, length, settings, m, time_axis);
    else estimate_f0_harvest(x, length, settings, m, time_axis);
    const int frames = static_cast<int>(m.f0.size());

    CheapTrickOption envelope = {0};
    InitializeCheapTrickOption(sample_rate, &envelope);
    envelope.f0_floor = settings.f0_floor;
    envelope.fft_size = GetFFTSizeForCheapTrick(sample_rate, &envelope);
    m.fft_size = envelope.fft_size;
    m.bins = m.fft_size / 2 + 1;
    m.spectrogram.assign(frames, std::vector<double>(m.bins));
    auto spectrogram = row_pointers(m.spectrogram);
    CheapTrick(x, length, sample_rate, time_axis.data(), m.f0.data(), frames, &envelope, spectrogram.data());

    D4COption aperiodicity_option = {0};
    InitializeD4COption(&aperiodicity_option);
    aperiodicity_option.threshold = kD4CThreshold;
    m.aperiodicity.assign(frames, std::vector<double>(m.bins));
    auto aperiodicity = row_pointers(m.aperiodicity);
    D4C(x, length, sample_rate, time_axis.data(), m.f0.data(), frames, m.fft_size, &aperiodicity_option, aperiodicity.data());
    return m;
}

std::vector<double> synthesize(const WorldModel &m, int length) {
    std::vector<double> out(length > 0 ? length : 0, 0.0);
    if (m.f0.empty() || length <= 0) return out;
    std::lock_guard<std::recursive_mutex> lock(world_mutex());
    auto spectrogram = row_pointers(m.spectrogram);
    auto aperiodicity = row_pointers(m.aperiodicity);
    Synthesis(m.f0.data(), static_cast<int>(m.f0.size()), spectrogram.data(), aperiodicity.data(),
              m.fft_size, m.frame_period, m.sample_rate, length, out.data());
    return out;
}

} // namespace tainah
