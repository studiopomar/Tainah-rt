// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#pragma once
#include "tainah.h"
#include <cstdint>
#include <string>
#include <vector>

namespace tainah::cli {

// Reads PCM 8/16/24/32-bit or 32-bit IEEE float WAV, downmixed to mono.
bool read_wav(const std::string &path, std::vector<float> &mono, uint32_t &rate);

// Writes 16-bit mono PCM, scaled by `gain` and clipped.
bool write_wav(const std::string &path, const lt_pcm &pcm, double gain);

} // namespace tainah::cli
