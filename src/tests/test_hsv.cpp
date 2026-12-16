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

    {   // tolerance widens S/V only and never touches the hue band
        const cb::HsvRange e = cb::ExpandSv(cb::kPresetPurple, 12.0f);
        CHECK(e.h_low == cb::kPresetPurple.h_low && e.h_high == cb::kPresetPurple.h_high);
        CHECK(e.s_low == 23.0f && e.v_low == 73.0f);
        CHECK(e.s_high == 100.0f && e.v_high == 100.0f);
    }
    {   // the RGB prefilter and the HSV rule agree on real colours
        const int colors[][3] = {
            { 204, 51, 255 }, { 255, 230, 0 }, { 30, 30, 30 }, { 0, 200, 0 },
            { 255, 255, 255 }, { 0, 0, 0 }, { 120, 20, 160 }, { 143, 44, 176 },
            { 20, 200, 220 }, { 128, 128, 128 }
        };
        for (const auto& c : colors) {
            const cb::Hsv hsv = cb::RgbToHsv(c[0], c[1], c[2]);
            CHECK(cb::RgbMatchesAny(c[0], c[1], c[2], set, 2) == cb::HsvMatchesAny(hsv, set, 2));
        }
    }
    {   // a blended purple edge fails the strict preset but passes with tolerance
        const cb::Hsv edge = cb::RgbToHsv(143, 44, 176);
        CHECK(!cb::HsvMatches(edge, cb::kPresetPurple));
        const cb::HsvRange wide = cb::ExpandSv(cb::kPresetPurple, 20.0f);
        CHECK(cb::HsvMatches(edge, wide));
    }
}
