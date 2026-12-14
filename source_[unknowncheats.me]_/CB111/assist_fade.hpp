#pragma once
#include <cstdint>

namespace cb {

// Five-point Bezier hand-over curve. Weight starts at 1 and reaches 0 at u=1.
// Interior control points are lightly randomized per engagement, but remain
// monotonic so the assist never pulls harder as it fades out.
class AssistFade {
public:
    void Start(std::uint64_t seed);
    void Reset();

    // u is normalized engagement time in [0,1].
    float WeightAt(float u) const;
    std::uint64_t Seed() const { return seed_; }

private:
    float BezierY(float u) const;
    float Random01();

    float cp_y_[5] = { 0.0f, 0.035f, 0.50f, 0.965f, 1.0f };
    std::uint32_t rng_ = 0x2545F491u;
    std::uint64_t seed_ = 7;
};

} // namespace cb
