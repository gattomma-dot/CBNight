#pragma once
#include <cstdint>

namespace cb {

// Five-point Bezier hand-over curve for the settle/status weight. Weight
// starts at 1 and reaches 0 at u=1. Interior control points are derived from
// the engagement seed and remain monotonic, so the reported settle weight
// never rises. The planner trajectory is not scaled by this curve.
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
