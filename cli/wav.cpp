// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#include "wav.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

namespace tainah::cli {
namespace {

uint16_t u16(const unsigned char *p) { return uint16_t(p[0]) | uint16_t(p[1]) << 8; }
uint32_t u32(const unsigned char *p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

float decode_sample(const unsigned char *p, uint16_t format, uint16_t bits) {
    if (format == 3 && bits == 32) { float v; std::memcpy(&v, p, 4); return v; }
    if (bits == 8) return (int(p[0]) - 128) / 128.f;
    if (bits == 16) return int16_t(u16(p)) / 32768.f;
    if (bits == 24) {
        int32_t v = int32_t(p[0]) | int32_t(p[1]) << 8 | int32_t(p[2]) << 16;
        if (v & 0x800000) v |= ~0xffffff;
        return v / 8388608.f;
    }
    return static_cast<int32_t>(u32(p)) / 2147483648.f;
}

} // namespace

bool read_wav(const std::string &path, std::vector<float> &mono, uint32_t &rate) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)), {});
    if (bytes.size() < 44 || std::memcmp(bytes.data(), "RIFF", 4) || std::memcmp(bytes.data() + 8, "WAVE", 4)) return false;

    uint16_t format = 0, channels = 0, bits = 0;
    uint32_t data_size = 0;
    size_t data = 0;
    for (size_t p = 12; p + 8 <= bytes.size();) {
        const uint32_t n = u32(bytes.data() + p + 4);
        const size_t body = p + 8;
        if (body + n > bytes.size()) return false;
        if (!std::memcmp(bytes.data() + p, "fmt ", 4) && n >= 16) {
            format = u16(bytes.data() + body);
            channels = u16(bytes.data() + body + 2);
            rate = u32(bytes.data() + body + 4);
            bits = u16(bytes.data() + body + 14);
        }
        if (!std::memcmp(bytes.data() + p, "data", 4)) { data = body; data_size = n; }
        p = body + n + (n & 1);
    }
    if (!data || !channels || !rate || (format != 1 && !(format == 3 && bits == 32)) ||
        (bits != 8 && bits != 16 && bits != 24 && bits != 32)) return false;
    const size_t stride = channels * (bits / 8);
    if (!stride || data_size % stride) return false;

    mono.resize(data_size / stride);
    for (size_t i = 0; i < mono.size(); ++i) {
        double sum = 0;
        for (uint16_t c = 0; c < channels; ++c) sum += decode_sample(bytes.data() + data + i * stride + c * (bits / 8), format, bits);
        mono[i] = float(sum / channels);
    }
    return true;
}

bool write_wav(const std::string &path, const lt_pcm &pcm, double gain) {
    if (pcm.length > UINT32_MAX / 2 - 44) return false;
    std::ofstream file(path, std::ios::binary);
    if (!file) return false;
    const uint32_t data = uint32_t(pcm.length * 2), riff = data + 36, rate = pcm.sample_rate;
    auto w16 = [&](uint16_t x) { file.put(char(x)); file.put(char(x >> 8)); };
    auto w32 = [&](uint32_t x) { w16(uint16_t(x)); w16(uint16_t(x >> 16)); };
    file.write("RIFF", 4); w32(riff);
    file.write("WAVEfmt ", 8); w32(16); w16(1); w16(1); w32(rate); w32(rate * 2); w16(2); w16(16);
    file.write("data", 4); w32(data);
    for (uint64_t i = 0; i < pcm.length; ++i) {
        const double v = std::clamp(double(pcm.samples[i]) * gain, -1.0, 1.0);
        w16(uint16_t(int16_t(std::lrint(v * 32767))));
    }
    return bool(file);
}

} // namespace tainah::cli
