#include "assist_fade.hpp"

#include <algorithm>
#include <cmath>

namespace cb {
namespace {

float ClampF(float value, float low, float high) {
    return value < low ? low : (value > high ? high : value);
}

} // namespace

void AssistFade::Reset() {
    cp_y_[0] = 0.0f;
    cp_y_[1] = 0.035f;
    cp_y_[2] = 0.50f;
    cp_y_[3] = 0.965f;
    cp_y_[4] = 1.0f;
    seed_ = 7;
}

void AssistFade::Start(std::uint64_t seed) {
    seed_ = seed;
    rng_ = static_cast<std::uint32_t>(seed ^ (seed >> 32));
    if (rng_ == 0) rng_ = 0x2545F491u;
    (void)Random01();   // decorrelate the first control point from the seed value

    cp_y_[0] = 0.0f;
    cp_y_[4] = 1.0f;
    cp_y_[1] = 0.015f + 0.045f * Random01();
    cp_y_[2] = 0.43f + 0.14f * Random01();
    cp_y_[3] = 0.94f + 0.05f * Random01();
    cp_y_[2] = ClampF(cp_y_[2], cp_y_[1] + 0.05f, 0.65f);
    cp_y_[3] = ClampF(cp_y_[3], cp_y_[2] + 0.05f, 0.995f);
}

float AssistFade::WeightAt(float u) const {
    if (!(u > 0.0f)) return 1.0f;
    if (u >= 1.0f) return 0.0f;
    return ClampF(1.0f - BezierY(u), 0.0f, 1.0f);
}

float AssistFade::BezierY(float u) const {
    const float b = 1.0f - u;
    // Degree-4 Bernstein basis with evenly spaced X control points, so the
    // curve can be evaluated directly at normalized time u.
    return 4.0f * b * b * b * u * cp_y_[1] +
           6.0f * b * b * u * u * cp_y_[2] +
           4.0f * b * u * u * u * cp_y_[3] +
           u * u * u * u * cp_y_[4];
}

float AssistFade::Random01() {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return static_cast<float>(rng_ >> 8) * (1.0f / 16777216.0f);
}

} // namespace cb
