#pragma once
#include <functional>
#include <mutex>
#include <shared_mutex>
#include <string>

#include "hsv.hpp"

namespace cb {

// kind: 0 = none, 1 = mouse (key 1..5), 2 = keyboard (key = VK code)
// mode: 0 = hold, 1 = toggle
struct Bind {
    int kind = 0;
    int key = 0;
    int mode = 0;
};

struct ColorPreset {
    bool enabled = false;
    HsvRange range{};
};

struct Config {
    bool enabled = false;
    int mode = 2;                 // 0 trigger, 1 aim, 2 both
    float tolerance = 12.0f;
    int min_pixels = 3;
    int detect_gap = 2;           // px of outline break to bridge before grouping
    ColorPreset colors[3];

    // Trigger
    int trigger_cooldown_ms = 103;
    int hold_ms = 20;
    int hold_rand_ms = 8;
    int click_count = 1;
    int weapon_preset = 0;

    // Aim
    float sens = 0.40f;
    float hfov = 103.0f;
    int game_width = 1920;
    int source_game_width = 0;    // game px covered by the video width; 0 = full game
    int aim_smoothing = 35;
    int aim_max_step = 90;        // legacy fallback clamp; ABCurves reports are 1:1
    int aim_segments = 0;         // legacy, ignored by firmware V4

    // Assisted aim: settle/hand-over window after the target is centered.
    int aim_humanize_ms = 25;     // 10..250 ms settle window (Strong default)
    int aim_assist_pct = 60;      // overall assistance gain, 0..100
    int aim_hold_ms = 120;        // keep the engagement through a short loss
    bool aim_lock_mouse = false;  // optional km.lock_mx/my; off until hardware-verified

    // ABCurves native planner.
    int aim_model_ms = 16;        // embedded model: 8, 16 or 32 ms
    int aim_latency_ms = 100;     // estimated detection-to-execution latency
    float aim_deadband_px = 1.5f; // stop pursuing inside this radius
    float aim_hysteresis_px = 4.0f; // resume only outside this radius

    // Aim FOV box (video pixels)
    int fov_w = 160, fov_h = 160;
    int fov_off_x = 0, fov_off_y = 0;
    int fov_shape = 0;            // 0 square, 1 circle

    // Trigger FOV (video pixels), always centred on the crosshair. Kept
    // separate from the larger aim FOV so the trigger only fires when the
    // target is actually under the centre dot.
    int trigger_fov_w = 32, trigger_fov_h = 32;

    // Video
    std::string bind_ip = "0.0.0.0";
    int port = 1234;
    int decode_scale = 2;         // 0..3 -> 1/8, 1/4, 1/2, 1/1

    // MAKCU
    std::string com_port = "AUTO";
    int baud = 4000000;

    // 0 local screen, 1 UDP video
    int source = 1;

    Bind aim_bind{ 1, 2, 0 };
    Bind trigger_bind{ 1, 1, 0 };
    Bind toggle_bind{ 1, 5, 1 };
};

Config DefaultConfig();
bool ConfigLoad(const char* path, Config& out);        // false when the file cannot be read
bool ConfigSave(const char* path, const Config& in);   // atomic replace through a .tmp file

// Clamps every field to the range the UI exposes. Applied to values loaded from
// disk so a hand-edited CB.ini cannot silently disable detection.
void SanitizeConfig(Config& c);

class ConfigStore {
public:
    explicit ConfigStore(const Config& initial);
    Config Snapshot() const;
    void Update(const Config& next);
    // Applies only the fields that differ between base and next. The UI edits a
    // snapshot and commits it this way, so a concurrent engine edit (for
    // example the master-toggle bind) is not overwritten with stale values.
    void UpdateDelta(const Config& base, const Config& next);
    void Edit(const std::function<void(Config&)>& fn);

private:
    mutable std::shared_mutex mu_;
    Config cfg_;
};

} // namespace cb
