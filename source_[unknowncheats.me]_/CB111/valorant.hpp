#pragma once
#include <cmath>

namespace cb {

struct WeaponPreset {
    const char* name;
    int cooldown_ms;
    int hold_ms;
};

inline constexpr WeaponPreset kWeapons[] = {
    { "Vandal",   103,  20 },
    { "Phantom",   91,  18 },
    { "Spectre",   75,  16 },
    { "Guardian", 190,  20 },
    { "Sheriff",  256,  22 },
    { "Operator",1667,  25 },
    { "Marshal",  667,  24 },
    { "Classic",  148,  18 },
    { "Ghost",    148,  18 },
    { "Bulldog",  150,  19 },
    { "Odin",      83,  15 },
    { "Ares",      77,  15 },
    { "Custom",   100,  20 },
};
inline constexpr int kWeaponCount = static_cast<int>(sizeof(kWeapons) / sizeof(kWeapons[0]));

struct AimPreset {
    const char* name;
    int width;
    int height;
    float hfov;
};

inline constexpr AimPreset kAimPresets[] = {
    { "1920x1080 (16:9)",           1920, 1080, 103.0f },
    { "1440x1080 (4:3 stretched)",  1440, 1080,  77.3f },
    { "1280x960 (4:3 stretched)",   1280,  960,  77.3f },
    { "1024x768 (4:3 stretched)",   1024,  768,  77.3f },
};
inline constexpr int kAimPresetCount = static_cast<int>(sizeof(kAimPresets) / sizeof(kAimPresets[0]));

// Valorant turns 0.07 * sens degrees per mouse count.
inline float CountsForPixels(float pixels, float sens, float hfov_deg, int game_width_px) {
    if (sens <= 0.0f || game_width_px <= 0 || hfov_deg <= 0.0f) return 0.0f;
    const float deg = pixels * hfov_deg / static_cast<float>(game_width_px);
    return deg / (0.07f * sens);
}

inline float VideoToGameScale(int video_width, int game_width) {
    if (video_width <= 0) return 1.0f;
    return static_cast<float>(game_width) / static_cast<float>(video_width);
}

} // namespace cb
