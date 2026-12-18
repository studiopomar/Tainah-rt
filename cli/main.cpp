// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// Classic UTAU resampler front end:
//   Tainah in.wav out.wav note velocity flags offset length consonant cutoff volume modulation !tempo [pitchbend]
#include "tainah.h"
#include "utau_args.h"
#include "wav.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace tainah::cli;

namespace {

double parse_tempo(std::string arg) {
    if (!arg.empty() && arg.front() == '!') arg.erase(0, 1);
    size_t end = 0;
    const double tempo = std::stod(arg, &end);
    if (end != arg.size() || !std::isfinite(tempo) || tempo <= 0) throw std::invalid_argument("andamento inválido");
    return tempo;
}

// High-frequency cutoff flag (0..99) mapped logarithmically from Nyquist down to 1 kHz.
double high_frequency_cutoff(const std::string &flags, uint32_t rate) {
    // OpenUtau reserves H for lowpass; Q is the collision-free Tainah alias.
    const double high = std::clamp(std::max(flag_value(flags, 'H'), flag_value(flags, 'Q')), 0.0, 99.0);
    const double nyquist = rate / 2.0;
    return high <= 0.0 || nyquist <= 1000.0 ? 0.0 : nyquist * std::pow(1000.0 / nyquist, high / 99.0);
}

void apply_vowel_flags(const std::string &flags, lt_render_options &o) {
    const double nasality = has_flag(flags, 'N') ? std::clamp(flag_value(flags, 'N') / 100.0, 0.0, 1.0) : 0.0;
    const double singers = has_flag(flags, 'S') ? std::clamp(flag_value(flags, 'S') / 100.0, -1.0, 1.0) : 0.0;
    const double rhotic = has_flag(flags, 'R') ? std::clamp(flag_value(flags, 'R') / 100.0, 0.0, 1.0) : 0.0;
    const double openness = has_flag(flags, 'V') ? std::clamp(flag_value(flags, 'V'), -100.0, 100.0) : 0.0;
    const double frontness = has_flag(flags, 'D') ? std::clamp(flag_value(flags, 'D'), -100.0, 100.0) : 0.0;
    o.f1_ratio = o.f2_ratio = o.f3_ratio = 1.0;
    o.nasality = o.singers_formant = 0.0;
    o.has_vowel_formant = nasality > 1e-6 || std::abs(singers) > 1e-6 || rhotic > 1e-6 ||
        std::abs(openness) > 1e-6 || std::abs(frontness) > 1e-6;
    if (!o.has_vowel_formant) return;
    o.f1_ratio = std::pow(2.0, openness * 0.5 / 100.0);
    o.f2_ratio = std::pow(2.0, frontness * 0.5 / 100.0);
    o.f3_ratio = rhotic > 1e-6 ? std::clamp(1.0 - 0.45 * rhotic, 0.5, 1.0) : 1.0;
    o.nasality = nasality;
    o.singers_formant = singers;
}

void apply_flags(const std::string &flags, double modulation, lt_render_options &o) {
    o.gender = flag_value(flags, 'g');
    o.pitch_cents = flag_value(flags, 't') * 10.0;
    o.breathiness = flag_value(flags, 'B');
    // OpenUtau reserves P for normalize. Its Tainah manifest uses F; retain P for UTAU.
    const double formant_shift = has_flag(flags, 'F') ? flag_value(flags, 'F') : flag_value(flags, 'P');
    o.formant_shift = std::clamp(formant_shift, -100.0, 100.0);
    o.consonant_adjustment = std::clamp(flag_value(flags, 'C'), -100.0, 100.0);
    o.high_frequency_cutoff = high_frequency_cutoff(flags, o.sample_rate);
    o.f0_method = flag_value(flags, 'd') >= 1.0 ? 2 : 1;

    o.tension = std::clamp(flag_value(flags, 'T'), -100.0, 100.0);
    o.airiness = std::clamp(flag_value(flags, 'A'), 0.0, 100.0);
    o.warmth = std::clamp(flag_value(flags, 'W'), -100.0, 100.0);
    o.attack_edge = std::clamp(flag_value(flags, 'E'), -100.0, 100.0);
    const double depth = has_flag(flags, 'M') ? flag_value(flags, 'M', modulation) : modulation;
    o.modulation_depth = std::clamp(depth, 0.0, 100.0);
    o.deesser = std::clamp(flag_value(flags, 's'), 0.0, 100.0);
    o.growl = std::clamp(flag_value(flags, 'G'), 0.0, 100.0);
    o.saturation = std::clamp(flag_value(flags, 'U'), -100.0, 100.0);
    o.humanize = std::clamp(flag_value(flags, 'J'), 0.0, 100.0);
    o.adaptive_larynx = std::clamp(flag_value(flags, 'K'), -100.0, 100.0);
    apply_vowel_flags(flags, o);
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 13) {
        std::cerr << "Uso: Tainah entrada.wav saida.wav nota velocidade flags offset duracao consoante cutoff volume modulacao !tempo [curva]\n";
        return 2;
    }
    try {
        std::vector<float> input;
        uint32_t rate = 0;
        if (!read_wav(argv[1], input, rate)) { std::cerr << "Não foi possível ler o WAV de entrada (PCM ou IEEE float).\n"; return 3; }
        const int note = note_number(argv[3]);
        if (note < 0) { std::cerr << "Nota inválida: " << argv[3] << "\n"; return 2; }
        const double velocity = std::stod(argv[4]), offset = std::stod(argv[6]), duration = std::stod(argv[7]);
        const double consonant = std::stod(argv[8]), cutoff = std::stod(argv[9]);
        const double volume = std::stod(argv[10]), modulation = std::stod(argv[11]);
        const double tempo = parse_tempo(argv[12]);
        if (!std::isfinite(velocity) || !std::isfinite(modulation) || !std::isfinite(volume))
            throw std::invalid_argument("volume, velocidade ou modulação inválida");

        lt_render_options o{};
        o.struct_size = sizeof(o);
        o.sample_rate = rate;
        o.input = input.data();
        o.input_length = input.size();
        o.duration_ms = duration;
        o.offset_ms = offset;
        o.consonant_ms = consonant;
        o.cutoff_ms = cutoff;
        // Velocity 100 keeps the consonant length; each +100 halves it.
        o.has_target_consonant = 1;
        o.target_consonant_ms = std::max(0.0, consonant) * std::pow(2.0, 1.0 - std::clamp(velocity, -100.0, 200.0) / 100.0);
        o.pitch_hz = 440 * std::pow(2.0, (note - 69) / 12.0);
        o.frame_period_ms = 5;
        o.f0_floor = 55;
        o.f0_ceiling = 1760;
        apply_flags(argv[5], modulation, o);

        // UTAU pitch-bend points are five ticks (480 per beat) apart.
        std::vector<lt_pitch_point> points;
        if (argc > 13) {
            const auto curve = decode_pitch(argv[13]);
            for (size_t i = 0; i < curve.size(); ++i)
                points.push_back({double(i) * 60000.0 * 5.0 / (tempo * 480.0), curve[i], 1});
            o.pitch_points = points.data();
            o.pitch_point_count = uint32_t(points.size());
        }

        lt_pcm pcm{};
        pcm.struct_size = sizeof(pcm);
        lt_error error{};
        error.struct_size = sizeof(error);
        if (const int status = lt_render(&o, &pcm, &error)) { std::cerr << "Falha ao renderizar: " << error.message << "\n"; return status; }
        const bool ok = write_wav(argv[2], pcm, std::clamp(volume / 100.0, 0.0, 4.0));
        lt_pcm_free(&pcm);
        if (!ok) { std::cerr << "Não foi possível gravar o WAV de saída.\n"; return 4; }
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "Parâmetro inválido: " << e.what() << "\n";
        return 2;
    }
}
