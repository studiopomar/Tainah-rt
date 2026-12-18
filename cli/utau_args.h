// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#pragma once
// Parsing of the classic UTAU resampler command line.
#include <string>
#include <vector>

namespace tainah::cli {

// MIDI note number of a name such as "A4" or "C#3"; -1 when invalid.
int note_number(const std::string &name);

// Decodes the UTAU pitch-bend string (2-char base64 values, "#n#" run-length
// repeats) into cents.
std::vector<double> decode_pitch(const std::string &encoded);

bool has_flag(const std::string &flags, char key);

// Numeric value after flag `key` (optional sign and decimal point), or `fallback`.
double flag_value(const std::string &flags, char key, double fallback = 0.0);

} // namespace tainah::cli
