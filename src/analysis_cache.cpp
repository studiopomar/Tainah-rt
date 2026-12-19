// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#include "analysis_cache.h"
#include "common.h"

#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <list>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace tainah {
namespace {

namespace fs = std::filesystem;

// The memory cache is bounded by bytes (least recently used evicted first): a
// WORLD model is ~2 x frames x bins doubles, i.e. several MB per recording.
constexpr size_t kMemoryCacheBudget = 384ull * 1024 * 1024;
// When the disk cache grows past its cap, the least recently used files (by
// modification time, refreshed on every hit) are removed down to 80% of it.
// Default 2 GB: the CLI runs one process per note and relies on this cache alone.
// Hosts may change it at run time (lt_cache_set_disk_limit).
std::atomic<uint64_t> g_disk_cache_cap{2048ull * 1024 * 1024};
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

class MemoryCache {
public:
    std::shared_ptr<const WorldModel> find(uint64_t key) {
        auto it = entries_.find(key);
        if (it == entries_.end()) return {};
        lru_.splice(lru_.begin(), lru_, it->second.lru);
        return it->second.model;
    }
    void put(uint64_t key, std::shared_ptr<const WorldModel> model) {
        if (find(key)) return;
        const size_t size = sizeof(WorldModel) + model->frames() * sizeof(double) * (1 + 2 * size_t(model->bins));
        lru_.push_front(key);
        entries_[key] = Entry{std::move(model), size, lru_.begin()};
        bytes_ += size;
        while (bytes_ > kMemoryCacheBudget && lru_.size() > 1) {
            auto victim = entries_.find(lru_.back());
            bytes_ -= victim->second.bytes;
            entries_.erase(victim);
            lru_.pop_back();
        }
    }
    void clear() { entries_.clear(); lru_.clear(); bytes_ = 0; }

private:
    struct Entry { std::shared_ptr<const WorldModel> model; size_t bytes; std::list<uint64_t>::iterator lru; };
    std::unordered_map<uint64_t, Entry> entries_;
    std::list<uint64_t> lru_; // front = most recently used
    size_t bytes_ = 0;
};

MemoryCache &memory_cache() {
    static auto *cache = new MemoryCache();
    return *cache;
}

std::shared_ptr<const WorldModel> find_in_memory(uint64_t key) {
    std::lock_guard<std::mutex> lock(memory_mutex());
    return memory_cache().find(key);
}

// One lock per recording being analysed: two notes on the same WAV wait for a
// single analysis while different WAVs are analysed in parallel.
std::shared_ptr<std::mutex> analysis_lock(uint64_t key) {
    static auto *locks = new std::unordered_map<uint64_t, std::weak_ptr<std::mutex>>();
    std::lock_guard<std::mutex> lock(memory_mutex());
    auto &slot = (*locks)[key];
    auto mutex = slot.lock();
    if (!mutex) { mutex = std::make_shared<std::mutex>(); slot = mutex; }
    if (locks->size() > 4096)
        for (auto it = locks->begin(); it != locks->end();) it = it->second.expired() ? locks->erase(it) : std::next(it);
    return mutex;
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

bool is_disk_cache_file(const fs::path &path, bool include_temporary) {
    const auto name = path.filename().string();
    return name.rfind("v2-", 0) == 0 &&
        (path.extension() == ".bin" || (include_temporary && path.extension() == ".tmp"));
}

void prune_disk_cache(const fs::path &directory) {
    std::error_code ec;
    struct Item { fs::file_time_type time; uint64_t size; fs::path path; };
    std::vector<Item> items;
    uint64_t total = 0;
    for (const auto &entry : fs::directory_iterator(directory, ec)) {
        std::error_code fec;
        if (!entry.is_regular_file(fec) || !is_disk_cache_file(entry.path(), false)) continue;
        const uint64_t size = entry.file_size(fec);
        items.push_back({entry.last_write_time(fec), size, entry.path()});
        total += size;
    }
    if (total <= g_disk_cache_cap.load()) return;
    std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.time < b.time; });
    for (const auto &item : items) {
        if (total <= g_disk_cache_cap.load() / 10 * 8) break;
        std::error_code rec;
        if (fs::remove(item.path, rec)) total -= item.size;
    }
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
        std::error_code touch_ec; // mark as recently used for the disk cache cap
        fs::last_write_time(disk_cache_file(key), fs::file_time_type::clock::now(), touch_ec);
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
        prune_disk_cache(directory);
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
    std::shared_ptr<const WorldModel> model = find_in_memory(key);
    if (model) return model;
    const auto key_lock = analysis_lock(key);
    std::lock_guard<std::mutex> analysing(*key_lock);
    // Another thread may have finished this recording while we waited.
    if ((model = find_in_memory(key))) return model;
    model = load_from_disk(key, o->sample_rate, o->frame_period_ms);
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
        memory_cache().put(key, model);
    }
    return model;
}

void clear_memory_cache() {
    std::lock_guard<std::mutex> lock(memory_mutex());
    memory_cache().clear();
}

uint64_t disk_cache_usage() {
    uint64_t total = 0;
    std::error_code ec;
    const auto directory = disk_cache_dir();
    if (directory.empty() || !fs::is_directory(directory, ec)) return 0;
    for (const auto &entry : fs::directory_iterator(directory, ec)) {
        std::error_code fec;
        if (entry.is_regular_file(fec) && is_disk_cache_file(entry.path(), true)) total += entry.file_size(fec);
    }
    return total;
}

void clear_disk_cache() {
    std::error_code ec;
    const auto directory = disk_cache_dir();
    if (directory.empty() || !fs::is_directory(directory, ec)) return;
    for (const auto &entry : fs::directory_iterator(directory, ec)) {
        std::error_code fec;
        if (entry.is_regular_file(fec) && is_disk_cache_file(entry.path(), true)) fs::remove(entry.path(), fec);
    }
}

void set_disk_cache_cap(uint64_t bytes) {
    g_disk_cache_cap.store(std::max<uint64_t>(bytes, 16ull * 1024 * 1024));
}

} // namespace tainah
