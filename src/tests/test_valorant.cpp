#include "../valorant.hpp"
#include "test_util.hpp"
#include <cmath>
#include <string>

void RunValorantTests() {
    CHECK(cb::kWeaponCount >= 12);
    CHECK(std::string(cb::kWeapons[0].name) == "Vandal" && cb::kWeapons[0].cooldown_ms == 103);
    CHECK(std::string(cb::kWeapons[5].name) == "Operator" && cb::kWeapons[5].cooldown_ms == 1667);

    // 100 px, sens 0.4, hFOV 103, 1920 wide: 100*103/1920 = 5.3646 deg; /0.028 = 191.6 counts
    float c = cb::CountsForPixels(100.0f, 0.4f, 103.0f, 1920);
    CHECK(c > 191.0f && c < 192.5f);
    CHECK(cb::CountsForPixels(50.0f, 0.4f, 103.0f, 1920) < c);
    CHECK(cb::CountsForPixels(10.0f, 0.0f, 103.0f, 1920) == 0.0f);
    CHECK(cb::CountsForPixels(10.0f, 0.4f, 103.0f, 0) == 0.0f);

    CHECK(cb::VideoToGameScale(960, 1920) == 2.0f);
    CHECK(cb::VideoToGameScale(0, 1920) == 1.0f);
}
