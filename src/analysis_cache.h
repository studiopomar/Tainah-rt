// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#pragma once
#include "tainah.h"
#include "world_model.h"
#include <memory>

namespace tainah {

// WORLD model of the complete recording, from the memory cache, the disk cache
// or a fresh analysis. Analysing the whole WAV keeps context around oto.ini
// cuts and lets every alias sharing the recording reuse it. Returns null with
// `status` and `error` set on failure or cancellation.
std::shared_ptr<const WorldModel> obtain_analysis(const lt_render_options *o, lt_error *error, int32_t &status);

void clear_memory_cache();

// Bytes used by the on-disk cache, and removal of its files.
uint64_t disk_cache_usage();
void clear_disk_cache();
// Sets the disk cache size cap in bytes (least recently used files are removed past it).
void set_disk_cache_cap(uint64_t bytes);

} // namespace tainah
