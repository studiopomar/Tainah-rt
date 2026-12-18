// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#include "analysis_cache.h"
#include "common.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace tainah {
namespace {

namespace fs = std::filesystem;

constexpr size_t kMemoryEntries = 256;
constexpr uint64_t kDiskMagic = 0x3257414e4941544cull; // "LTAINAW2"
constexpr uint64_t kMaxFrames = 100000;
constexpr uint64_t kMaxModelBytes = 256ull * 1024 * 1024;

uint64_t hash_bytes(uint64_t hash, const void *data, size_t length) {
    const auto *bytes = static_cast<const unsigned char *>(data);
    for (size_t i = 0; i < length; ++i) { hash ^= bytes[i]; hash *= 1099511628211ull; }
    return hash;
}

// FNV-1a over everything that determines the analysis.
uint64_t analysis_key(const lt_render_options *o) {
    uint64_t key = 14695981039346656037ull;
    key = hash_bytes(key, kVersion, std::strlen(kVersion));
    key = hash_bytes(key, o->input, o->input_length * sizeof(float));
    key = hash_bytes(key, &o->sample_rate, sizeof(o->sample_rate));
    key = hash_bytes(key, &o->frame_period_ms, sizeof(double));
    key = hash_bytes(key, &o->f0_floor, sizeof(double));
    key = hash_bytes(key, &o->f0_ceiling, sizeof(double));
    key = hash_bytes(key, &o->f0_method, sizeof(o->f0_method));
    return key;
}

std::mutex &memory_mutex() {
    static auto *mutex = new std::mutex();
    return *mutex;
}
std::unordered_map<uint64_t, std::shared_ptr<const WorldModel>> &memory_cache() {
    static auto *cache = new std::unordered_map<uint64_t, std::shared_ptr<const WorldModel>>();
    return *cache;
}

// ---- Disk cache -------------------------------------------------------------

fs::path disk_cache_dir() {
    if (const char *custom = std::getenv("TAINAH_ANALYSIS_CACHE_DIR")) return fs::path(custom);
#if defined(_WIN32)
    if (const char *local = std::getenv("LOCALAPPDATA")) return fs::path(local) / "Kamafeu" / "tainah-analysis";
#else
    if (const char *xdg = std::getenv("XDG_CACHE_HOME")) return fs::path(xdg) / "kamafeu" / "tainah-analysis";
    if (const char *home = std::getenv("HOME")) {
# if defined(__APPLE__)
        return fs::path(home) / "Library" / "Caches" / "Kamafeu" / "tainah-analysis";
# else
        return fs::path(home) / ".cache" / "kamafeu" / "tainah-analysis";
# endif
    }
    if (const char *tmpdir = std::getenv("TMPDIR")) return fs::path(tmpdir) / "kamafeu" / "tainah-analysis";
#endif
    std::error_code ec;
    auto temp = fs::temp_directory_path(ec);
    if (!ec && !temp.empty()) return temp / "kamafeu" / "tainah-analysis";
    return {};
}

fs::path disk_cache_file(uint64_t key) {
    char name[40];
    std::snprintf(name, sizeof(name), "v2-%016llx.bin", static_cast<unsigned long long>(key));
    return disk_cache_dir() / name;
}

template<class T> bool read_value(std::ifstream &stream, T &value) {
    return bool(stream.read(reinterpret_cast<char *>(&value), sizeof(T)));
}
template<class T> void write_value(std::ofstream &stream, const T &value) {
    stream.write(reinterpret_cast<const char *>(&value), sizeof(T));
}

bool all_finite_non_negative(const std::vector<double> &values) {
    return std::all_of(values.begin(), values.end(), [](double x) { return std::isfinite(x) && x >= 0; });
}

// File layout: magic, key, rate (u32), frame period (f64), fft (u32),
// bins (u32), frames (u64), f0[frames], spectrogram[frames][bins],
// aperiodicity[frames][bins]. Any mismatch or damage reads as a miss.
std::shared_ptr<const WorldModel> load_from_disk(uint64_t key, uint32_t sample_rate, double frame_period) {
    try {
        if (disk_cache_dir().empty()) return {};
        std::ifstream stream(disk_cache_file(key), std::ios::binary);
        if (!stream) return {};
        uint64_t magic = 0, stored_key = 0, frames = 0;
        uint32_t rate = 0, fft = 0, bins = 0;
        double period = 0;
        if (!read_value(stream, magic) || !read_value(stream, stored_key) || !read_value(stream, rate) ||
            !read_value(stream, period) || !read_value(stream, fft) || !read_value(stream, bins) ||
            !read_value(stream, frames) || magic != kDiskMagic || stored_key != key ||
            rate != sample_rate || period != frame_period || frames < 2 || frames > kMaxFrames ||
            fft < 64 || fft > 16384 || bins != fft / 2 + 1 ||
            frames * uint64_t(bins) * sizeof(double) * 2 > kMaxModelBytes) return {};
        auto model = std::make_shared<WorldModel>();
        model->sample_rate = static_cast<int>(rate);
        model->frame_period = period;
        model->fft_size = static_cast<int>(fft);
        model->bins = static_cast<int>(bins);
        model->f0.resize(frames);
        if (!stream.read(reinterpret_cast<char *>(model->f0.data()), frames * sizeof(double))) return {};
        model->spectrogram.resize(frames, std::vector<double>(bins));
        model->aperiodicity.resize(frames, std::vector<double>(bins));
        for (auto *matrix : {&model->spectrogram, &model->aperiodicity})
            for (auto &row : *matrix)
                if (!stream.read(reinterpret_cast<char *>(row.data()), bins * sizeof(double))) return {};
        if (!all_finite_non_negative(model->f0)) return {};
        for (const auto *matrix : {&model->spectrogram, &model->aperiodicity})
            for (const auto &row : *matrix)
                if (!all_finite_non_negative(row)) return {};
        return model;
    } catch (...) { return {}; }
}

void save_to_disk(uint64_t key, const WorldModel &model) {
    try {
        const uint64_t frames = model.frames();
        const uint32_t bins = static_cast<uint32_t>(model.bins);
        if (frames < 2 || frames > kMaxFrames || bins == 0 ||
            frames * uint64_t(bins) * sizeof(double) * 2 > kMaxModelBytes) return;
        const auto directory = disk_cache_dir();
        if (directory.empty()) return;
        fs::create_directories(directory);
        const auto destination = disk_cache_file(key);
        // Write to a per-thread temporary, then rename: readers never see a partial file.
        const auto temporary = destination.string() + "." +
            std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + ".tmp";
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        const uint32_t rate = static_cast<uint32_t>(model.sample_rate), fft = static_cast<uint32_t>(model.fft_size);
        write_value(stream, kDiskMagic); write_value(stream, key); write_value(stream, rate);
        write_value(stream, model.frame_period); write_value(stream, fft); write_value(stream, bins); write_value(stream, frames);
        stream.write(reinterpret_cast<const char *>(model.f0.data()), frames * sizeof(double));
        for (const auto &row : model.spectrogram) stream.write(reinterpret_cast<const char *>(row.data()), bins * sizeof(double));
        for (const auto &row : model.aperiodicity) stream.write(reinterpret_cast<const char *>(row.data()), bins * sizeof(double));
        stream.close();
        if (!stream) { fs::remove(temporary); return; }
        fs::remove(destination);
        fs::rename(temporary, destination);
    } catch (...) { /* Cache I/O never changes render semantics. */ }
}

AnalysisSettings settings_for(const lt_render_options *o) {
    AnalysisSettings s;
    s.frame_period_ms = o->frame_period_ms;
    s.f0_floor = o->f0_floor;
    s.f0_ceiling = o->f0_ceiling;
    s.method = o->f0_method == 2 ? F0Method::Dio : F0Method::Harvest;
    return s;
}

} // namespace

std::shared_ptr<const WorldModel> obtain_analysis(const lt_render_options *o, lt_error *error, int32_t &status) {
    status = kOk;
    const uint64_t key = analysis_key(o);
    std::shared_ptr<const WorldModel> model;
    {
        std::lock_guard<std::mutex> lock(memory_mutex());
        auto &cache = memory_cache();
        auto it = cache.find(key);
        if (it != cache.end()) model = it->second;
    }
    if (!model) model = load_from_disk(key, o->sample_rate, o->frame_period_ms);
    if (!model) {
        if (cancelled(o)) { set_error(error, kCancelled, "render cancelled"); status = kCancelled; return {}; }
        const std::vector<double> signal(o->input, o->input + o->input_length);
        auto fresh = std::make_shared<WorldModel>(analyze(signal, static_cast<int>(o->sample_rate), settings_for(o)));
        if (!fresh->complete()) {
            set_error(error, kInsufficientCoverage, "WORLD analysis returned incomplete coverage");
            status = kInsufficientCoverage;
            return {};
        }
        model = std::move(fresh);
        if (cancelled(o)) { set_error(error, kCancelled, "render cancelled"); status = kCancelled; return {}; }
        save_to_disk(key, *model);
    }
    {
        std::lock_guard<std::mutex> lock(memory_mutex());
        auto &cache = memory_cache();
        if (cache.size() >= kMemoryEntries && cache.find(key) == cache.end()) cache.erase(cache.begin());
        cache[key] = model;
    }
    return model;
}

void clear_memory_cache() {
    std::lock_guard<std::mutex> lock(memory_mutex());
    memory_cache().clear();
}

} // namespace tainah
