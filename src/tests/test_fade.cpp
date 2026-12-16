#include "../assist_fade.hpp"

#include <cmath>

#include "test_util.hpp"

void RunFadeTests() {
    cb::AssistFade fade;
    fade.Start(12345);
    CHECK(std::fabs(fade.WeightAt(0.0f) - 1.0f) < 1e-5f);
    CHECK(std::fabs(fade.WeightAt(1.0f)) < 1e-5f);
    CHECK(fade.WeightAt(-1.0f) == 1.0f);
    CHECK(fade.WeightAt(2.0f) == 0.0f);

    float previous = fade.WeightAt(0.0f);
    for (int i = 1; i <= 200; ++i) {
        const float weight = fade.WeightAt(static_cast<float>(i) / 200.0f);
        CHECK(weight <= previous + 1e-5f);
        CHECK(weight >= -1e-5f && weight <= 1.0f + 1e-5f);
        previous = weight;
    }

    // Different engagements get different interior control points, but the
    // endpoints and monotonic hand-over stay the same.
    cb::AssistFade a;
    cb::AssistFade b;
    a.Start(1);
    b.Start(2);
    bool differs = false;
    for (int i = 1; i < 100; ++i) {
        const float u = static_cast<float>(i) / 100.0f;
        if (std::fabs(a.WeightAt(u) - b.WeightAt(u)) > 1e-4f) differs = true;
    }
    CHECK(differs);
    CHECK(std::fabs(a.WeightAt(0.0f) - 1.0f) < 1e-5f);
    CHECK(std::fabs(b.WeightAt(0.0f) - 1.0f) < 1e-5f);
    CHECK(std::fabs(a.WeightAt(1.0f)) < 1e-5f);
    CHECK(std::fabs(b.WeightAt(1.0f)) < 1e-5f);
}
