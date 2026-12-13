#include "../hsv.hpp"
#include "test_util.hpp"

static bool Near(float a, float b, float eps = 0.5f) { return (a > b - eps) && (a < b + eps); }

void RunHsvTests() {
    auto red = cb::RgbToHsv(255, 0, 0);
    CHECK(Near(red.h, 0.0f) && Near(red.s, 100.0f) && Near(red.v, 100.0f));

    auto grey = cb::RgbToHsv(128, 128, 128);
    CHECK(Near(grey.s, 0.0f) && Near(grey.h, 0.0f));

    auto purple = cb::RgbToHsv(204, 51, 255);   // H = 285
    CHECK(Near(purple.h, 285.0f, 1.5f));

    auto yellow = cb::RgbToHsv(255, 230, 0);    // H ~ 54
    CHECK(Near(yellow.h, 54.0f, 1.5f));

    CHECK(cb::HsvMatches(purple, cb::kPresetPurple));
    CHECK(!cb::HsvMatches(yellow, cb::kPresetPurple));
    CHECK(cb::HsvMatches(yellow, cb::kPresetYellow));

    auto around = cb::RangeAround(cb::RgbToHsv(255, 0, 0), 10.0f, 20.0f);
    CHECK(around.h_low == 0.0f && around.h_high == 10.0f);
    CHECK(around.s_low == 80.0f && around.v_low == 80.0f);

    cb::HsvRange set[2] = { cb::kPresetPurple, cb::kPresetYellow };
    CHECK(cb::HsvMatchesAny(yellow, set, 2));
    CHECK(!cb::HsvMatchesAny(cb::RgbToHsv(0, 200, 0), set, 2));
}
