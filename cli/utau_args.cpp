// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#include "utau_args.h"
#include <algorithm>
#include <cctype>

namespace tainah::cli {

int note_number(const std::string &s) {
    static const char *names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (s.size() < 2) return -1;
    const size_t key_end = s.find_last_not_of("0123456789") + 1;
    int octave;
    try { octave = std::stoi(s.substr(key_end)); } catch (...) { return -1; }
    const std::string key = s.substr(0, key_end);
    for (int i = 0; i < 12; ++i)
        if (key == names[i]) return (octave + 1) * 12 + i;
    return -1;
}

std::vector<double> decode_pitch(const std::string &s) {
    static const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<int> values;
    for (size_t i = 0; i + 1 < s.size();) {
        if (s[i] == '#') {
            const size_t e = s.find('#', i + 1);
            if (e == std::string::npos) break;
            int count = 0;
            try { count = std::stoi(s.substr(i + 1, e - i - 1)); } catch (...) { break; }
            if (!values.empty())
                for (int n = 0; n < std::clamp(count, 0, 100000); ++n) values.push_back(values.back());
            i = e + 1;
            continue;
        }
        const auto a = alphabet.find(s[i]), b = alphabet.find(s[i + 1]);
        if (a == std::string::npos || b == std::string::npos) break;
        int v = int((a << 6) | b);
        if (v & 0x800) v -= 4096; // 12-bit two's complement
        values.push_back(v);
        i += 2;
    }
    return std::vector<double>(values.begin(), values.end());
}

bool has_flag(const std::string &flags, char key) {
    return flags.find(key) != std::string::npos;
}

double flag_value(const std::string &flags, char key, double fallback) {
    const auto p = flags.find(key);
    if (p == std::string::npos) return fallback;
    size_t end = p + 1;
    if (end < flags.size() && (flags[end] == '-' || flags[end] == '+')) ++end;
    bool has_dot = false;
    while (end < flags.size()) {
        if (std::isdigit(static_cast<unsigned char>(flags[end]))) ++end;
        else if (flags[end] == '.' && !has_dot) { has_dot = true; ++end; }
        else break;
    }
    if (end == p + 1 || (end == p + 2 && (flags[p + 1] == '-' || flags[p + 1] == '+'))) return fallback;
    try { return std::stod(flags.substr(p + 1, end - p - 1)); } catch (...) { return fallback; }
}

} // namespace tainah::cli
