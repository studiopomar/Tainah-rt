// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
#pragma once
#include "options.h"

namespace tainah {

// Renders one note: maps the oto.ini region onto the output timeline, applies
// pitch and the spectral/voice settings to the WORLD model, synthesizes and
// post-processes. On success `out` owns a new[] buffer of PCM.
int32_t render(const RenderParams &params, lt_pcm *out, lt_error *error);

} // namespace tainah
