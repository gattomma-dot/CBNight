#pragma once
#include <algorithm>
#include <cmath>

namespace cb {

// Standard HSV: H 0-360, S/V 0-100.
struct Hsv {
    float h = 0.0f;
    float s = 0.0f;
    float v = 0.0f;
};

inline Hsv RgbToHsv(int r, int g, int b) {
    const float rf = static_cast<float>(r) / 255.0f;
    const float gf = static_cast<float>(g) / 255.0f;
    const float bf = static_cast<float>(b) / 255.0f;

    const float maxc = (std::max)({ rf, gf, bf });
    const float minc = (std::min)({ rf, gf, bf });
    const float delta = maxc - minc;

    Hsv out;
    out.v = maxc * 100.0f;
    if (maxc < 0.00001f) return out;

    out.s = (delta / maxc) * 100.0f;
    if (delta < 0.00001f) return out;

    if (maxc == rf)      out.h = 60.0f * std::fmod((gf - bf) / delta, 6.0f);
    else if (maxc == gf) out.h = 60.0f * (((bf - rf) / delta) + 2.0f);
    else                 out.h = 60.0f * (((rf - gf) / delta) + 4.0f);

    if (out.h < 0.0f) out.h += 360.0f;
    return out;
}

struct HsvRange {
    float h_low = 0.0f, h_high = 0.0f;
    float s_low = 0.0f, s_high = 0.0f;
    float v_low = 0.0f, v_high = 0.0f;
};

// Valorant enemy-highlight presets.
inline constexpr HsvRange kPresetPurple{ 275.0f, 320.0f, 35.0f, 100.0f, 85.0f, 100.0f };
inline constexpr HsvRange kPresetYellow{ 48.0f, 62.0f, 55.0f, 100.0f, 80.0f, 100.0f };
inline constexpr HsvRange kPresetYellow2{ 40.0f, 52.0f, 60.0f, 100.0f, 90.0f, 100.0f };

inline bool HsvMatches(const Hsv& c, const HsvRange& range) {
    return c.h >= range.h_low && c.h <= range.h_high &&
           c.s >= range.s_low && c.s <= range.s_high &&
           c.v >= range.v_low && c.v <= range.v_high;
}

inline bool HsvMatchesAny(const Hsv& c, const HsvRange* ranges, int count) {
    for (int i = 0; i < count; ++i)
        if (HsvMatches(c, ranges[i])) return true;
    return false;
}

// Widen only the saturation/value bounds. Hue bands stay as configured so a
// wider tolerance cannot silently sweep in unrelated colors.
inline HsvRange ExpandSv(const HsvRange& r, float amount) {
    if (!(amount > 0.0f)) return r;
    HsvRange out = r;
    out.s_low = (std::max)(0.0f, r.s_low - amount);
    out.s_high = (std::min)(100.0f, r.s_high + amount);
    out.v_low = (std::max)(0.0f, r.v_low - amount);
    out.v_high = (std::min)(100.0f, r.v_high + amount);
    return out;
}

// Cheap RGB prefilter: computes V and S once, skips the hue conversion for the
// dark/desaturated majority of a frame. The final decision is still made by
// HsvMatchesAny, so the result is identical to converting every pixel.
inline bool RgbMatchesAny(int r, int g, int b, const HsvRange* ranges, int count) {
    if (!ranges || count <= 0) return false;
    const int maxc = (std::max)({ r, g, b });
    if (maxc <= 0) return false;
    const int minc = (std::min)({ r, g, b });
    const float v = static_cast<float>(maxc) * (100.0f / 255.0f);
    const float s = static_cast<float>(maxc - minc) * 100.0f / static_cast<float>(maxc);

    bool sv_ok = false;
    for (int i = 0; i < count && !sv_ok; ++i) {
        const HsvRange& q = ranges[i];
        // Epsilon covers float rounding differences with RgbToHsv's order.
        if (v >= q.v_low - 0.01f && v <= q.v_high + 0.01f &&
            s >= q.s_low - 0.01f && s <= q.s_high + 0.01f)
            sv_ok = true;
    }
    if (!sv_ok) return false;
    return HsvMatchesAny(RgbToHsv(r, g, b), ranges, count);
}

// No hue wraparound: a colour near H=0 or H=360 gets a clipped band.
inline HsvRange RangeAround(const Hsv& c, float hue_half_width, float sv_tolerance) {
    HsvRange r;
    r.h_low = (std::max)(0.0f, c.h - hue_half_width);
    r.h_high = (std::min)(360.0f, c.h + hue_half_width);
    r.s_low = (std::max)(0.0f, c.s - sv_tolerance);
    r.s_high = (std::min)(100.0f, c.s + sv_tolerance);
    r.v_low = (std::max)(0.0f, c.v - sv_tolerance);
    r.v_high = (std::min)(100.0f, c.v + sv_tolerance);
    return r;
}

} // namespace cb
