#pragma once
#include "config.hpp"

namespace cb {

// One-click assisted-aim profiles. The values are deliberately spread from
// barely-there to maximum pull; the model is still deferred to the end of an
// engagement by the engine.
struct AssistPreset {
    const char* name;
    const char* detail;
    int model_ms;
    int latency_ms;
    int humanize_ms;
    int assist_pct;
    int hold_ms;
    float deadband_px;
    float hysteresis_px;
    bool lock_mouse;
    int max_step;
};

inline constexpr AssistPreset kAssistPresets[] = {
    { "Chill", "12% assist, wide band, slow settle. Almost no pull.",
      16,  0, 160,  12,  40, 6.0f, 12.0f, false,  40 },
    { "Legit", "35% assist. The previous conservative default.",
      16, 100,  40,  35,  80, 2.0f,  6.0f, false,  60 },
    { "Strong", "60% assist, tight band, fast settle. Aggressive but not max.",
      16, 100,  25,  60, 120, 1.5f,  4.0f, false,  90 },
    { "Blatant", "100% assist, 10 ms settle, tight band. Maximum pull.",
      16, 100,  10, 100, 200, 0.5f,  2.0f, false, 200 },
};

inline constexpr int kAssistPresetCount =
    static_cast<int>(sizeof(kAssistPresets) / sizeof(kAssistPresets[0]));

inline bool AssistPresetMatches(const Config& c, const AssistPreset& p) {
    return c.aim_model_ms == p.model_ms && c.aim_latency_ms == p.latency_ms &&
           c.aim_humanize_ms == p.humanize_ms && c.aim_assist_pct == p.assist_pct &&
           c.aim_hold_ms == p.hold_ms && c.aim_deadband_px == p.deadband_px &&
           c.aim_hysteresis_px == p.hysteresis_px && c.aim_lock_mouse == p.lock_mouse &&
           c.aim_max_step == p.max_step;
}

inline void ApplyAssistPreset(Config& c, const AssistPreset& p) {
    c.aim_model_ms = p.model_ms;
    c.aim_latency_ms = p.latency_ms;
    c.aim_humanize_ms = p.humanize_ms;
    c.aim_assist_pct = p.assist_pct;
    c.aim_hold_ms = p.hold_ms;
    c.aim_deadband_px = p.deadband_px;
    c.aim_hysteresis_px = p.hysteresis_px;
    c.aim_lock_mouse = p.lock_mouse;
    c.aim_max_step = p.max_step;
}

} // namespace cb
