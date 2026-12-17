#include "../detector.hpp"
#include "../hsv.hpp"
#include "test_util.hpp"
#include <vector>

static Frame MakeFrame(int w, int h) {
    Frame f; f.width = w; f.height = h; f.stride = w * 4;
    f.bgra.assign(w * h * 4, 0);
    for (int i = 0; i < w * h; ++i) { f.bgra[i*4+0] = 0; f.bgra[i*4+1] = 0; f.bgra[i*4+2] = 0; f.bgra[i*4+3] = 255; }
    return f;
}

static void Put(Frame& f, int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    const size_t i = (size_t)y * f.stride + (size_t)x * 4;
    f.bgra[i+0] = b; f.bgra[i+1] = g; f.bgra[i+2] = r; f.bgra[i+3] = 255;
}

void RunDetectorTests() {
    cb::HsvRange purple = cb::kPresetPurple;

    {   // no matching pixels
        Frame f = MakeFrame(64, 64);
        Detection d = Detect(f, FovRect(64, 64, 32, 32, 0, 0), &purple, 1, 3, false);
        CHECK(!d.found);
    }
    {   // 3x3 purple blob at (40,20) -> centroid (41,21)
        Frame f = MakeFrame(64, 64);
        for (int y = 20; y <= 22; ++y) for (int x = 40; x <= 42; ++x) Put(f, x, y, 204, 51, 255);
        Detection d = Detect(f, FovRect(64, 64, 63, 63, 0, 0), &purple, 1, 3, false);
        CHECK(d.found && d.pixels >= 9);
        CHECK(d.cx > 40.5f && d.cx < 41.5f && d.cy > 20.5f && d.cy < 21.5f);
    }
    {   // blob outside the ROI is ignored
        Frame f = MakeFrame(64, 64);
        for (int y = 2; y <= 4; ++y) for (int x = 2; x <= 4; ++x) Put(f, x, y, 204, 51, 255);
        Detection d = Detect(f, FovRect(64, 64, 20, 20, 0, 0), &purple, 1, 3, false);
        CHECK(!d.found);
    }
    {   // nearest cluster wins when two colours are present
        Frame f = MakeFrame(64, 64);
        for (int y = 30; y <= 32; ++y) for (int x = 30; x <= 32; ++x) Put(f, x, y, 255, 230, 0); // yellow at center
        for (int y = 2; y <= 4; ++y)  for (int x = 58; x <= 60; ++x) Put(f, x, y, 204, 51, 255); // purple corner
        cb::HsvRange both[2] = { purple, cb::kPresetYellow };
        Detection d = Detect(f, FovRect(64, 64, 63, 63, 0, 0), both, 2, 3, false);
        CHECK(d.found && d.cx > 30.0f && d.cx < 32.0f);
    }
    {   // min_pixels filters single-pixel noise
        Frame f = MakeFrame(64, 64);
        Put(f, 32, 32, 204, 51, 255);
        Detection d = Detect(f, FovRect(64, 64, 32, 32, 0, 0), &purple, 1, 3, false);
        CHECK(!d.found);
    }
    {   // circle ROI clips the box corners
        RectI r = FovRect(64, 64, 20, 20, 0, 0);
        CHECK(r.w == 20 && r.x == 22);
        Frame f = MakeFrame(64, 64);
        for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) Put(f, r.x + x, r.y + y, 204, 51, 255);
        CHECK(!Detect(f, r, &purple, 1, 1, true).found);
        CHECK(Detect(f, r, &purple, 1, 1, false).found);
    }
    {   // full outline: centroid is the ring centre, not the nearest edge
        Frame f = MakeFrame(64, 64);
        for (int x = 20; x <= 39; ++x) Put(f, x, 20, 204, 51, 255);
        for (int x = 20; x <= 39; ++x) Put(f, x, 39, 204, 51, 255);
        for (int y = 21; y < 39; ++y) Put(f, 20, y, 204, 51, 255);
        for (int y = 21; y < 39; ++y) Put(f, 39, y, 204, 51, 255);
        Detection d = Detect(f, FovRect(64, 64, 63, 63, 0, 0), &purple, 1, 3, false);
        CHECK(d.found && d.pixels == 76);
        CHECK(d.cx > 29.0f && d.cx < 30.0f && d.cy > 29.0f && d.cy < 30.0f);
    }
    {   // diagonal pixels are one 8-connected component
        Frame f = MakeFrame(64, 64);
        Put(f, 30, 30, 204, 51, 255);
        Put(f, 31, 31, 204, 51, 255);
        Put(f, 32, 32, 204, 51, 255);
        Detection d = Detect(f, FovRect(64, 64, 63, 63, 0, 0), &purple, 1, 3, false);
        CHECK(d.found && d.pixels == 3);
    }
    {   // tolerance recovers a blended edge that the preset rejects
        Frame f = MakeFrame(64, 64);
        for (int y = 30; y <= 32; ++y) for (int x = 30; x <= 32; ++x) Put(f, x, y, 143, 44, 176);
        CHECK(!Detect(f, FovRect(64, 64, 63, 63, 0, 0), &purple, 1, 3, false).found);
        cb::HsvRange wide = cb::ExpandSv(purple, 20.0f);
        CHECK(Detect(f, FovRect(64, 64, 63, 63, 0, 0), &wide, 1, 3, false).found);
    }
    {   // component selection: small centred blob beats a large corner one
        Frame f = MakeFrame(64, 64);
        for (int y = 30; y <= 32; ++y) for (int x = 30; x <= 32; ++x) Put(f, x, y, 204, 51, 255);
        for (int y = 2; y <= 10; ++y) for (int x = 54; x <= 62; ++x) Put(f, x, y, 204, 51, 255);
        Detection d = Detect(f, FovRect(64, 64, 63, 63, 0, 0), &purple, 1, 3, false);
        CHECK(d.found && d.cx > 30.0f && d.cx < 32.0f && d.cy > 30.0f && d.cy < 32.0f);
    }
    {   // bounding box tracks the full component (for head aiming later)
        Frame f = MakeFrame(64, 64);
        for (int y = 20; y <= 22; ++y) for (int x = 40; x <= 42; ++x) Put(f, x, y, 204, 51, 255);
        Detection d = Detect(f, FovRect(64, 64, 63, 63, 0, 0), &purple, 1, 3, false);
        CHECK(d.found && d.top_y == 20 && d.bottom_y == 22);
    }
    {   // gap bridging joins two fragments but keeps true pixel stats
        Frame f = MakeFrame(64, 64);
        for (int y = 30; y <= 31; ++y) {
            for (int x = 28; x <= 30; ++x) Put(f, x, y, 204, 51, 255);   // 6 px
            for (int x = 34; x <= 36; ++x) Put(f, x, y, 204, 51, 255);   // 6 px, 3 px hole
        }
        // Each fragment is below min_pixels=9, so only the merged component passes.
        CHECK(!Detect(f, FovRect(64, 64, 63, 63, 0, 0), &purple, 1, 9, false, 0).found);
        Detection d = Detect(f, FovRect(64, 64, 63, 63, 0, 0), &purple, 1, 9, false, 2);
        CHECK(d.found && d.pixels == 12);                  // original pixels, not halo
        CHECK(d.cx > 31.0f && d.cx < 33.0f && d.cy > 29.5f && d.cy < 31.5f);
        CHECK(d.top_y == 30 && d.bottom_y == 31);
    }
    {   // a 1 px break is already merged at gap 1
        Frame f = MakeFrame(64, 64);
        for (int x = 20; x <= 30; ++x) Put(f, x, 32, 204, 51, 255);
        for (int x = 32; x <= 42; ++x) Put(f, x, 32, 204, 51, 255);
        CHECK(Detect(f, FovRect(64, 64, 63, 63, 0, 0), &purple, 1, 9, false, 0).pixels == 11);
        Detection d = Detect(f, FovRect(64, 64, 63, 63, 0, 0), &purple, 1, 9, false, 1);
        CHECK(d.found && d.pixels == 22);
    }
    {   // Aim regression: a 7 px neck gap splits the head from the torso. At
        // the config default (2 px) the nearest component is the torso, so the
        // head anchor is chest height. At the 4 px aim floor the head joins the
        // torso and the anchor remains on the head.
        Frame f = MakeFrame(64, 64);
        for (int y = 10; y <= 12; ++y)
            for (int x = 27; x <= 33; ++x) Put(f, x, y, 204, 51, 255);   // head
        for (int y = 20; y <= 40; ++y)
            for (int x = 28; x <= 35; ++x) Put(f, x, y, 204, 51, 255);   // torso

        const RectI roi = FovRect(64, 64, 63, 63, 0, 0);
        const Detection split = Detect(f, roi, &purple, 1, 3, false, 2);
        CHECK(split.found && split.top_y == 20);

        const Detection joined = Detect(f, roi, &purple, 1, 3, false, 4);
        CHECK(joined.found && joined.top_y == 10);
        CHECK(joined.pixels == 21 + 8 * 21);
        CHECK(joined.bottom_y == 40);
    }
    {   // Aim regression: a detached arm sliver under the crosshair must not
        // beat a full silhouette elsewhere in the FOV. Trigger detection keeps
        // the original nearest-component choice; assisted aim (aim_head=true)
        // drops the tiny fragment and anchors on the real silhouette's head.
        Frame f = MakeFrame(64, 64);
        for (int x = 31; x <= 33; ++x) Put(f, x, 31, 204, 51, 255);       // 3 px arm sliver
        for (int y = 8; y <= 10; ++y)
            for (int x = 10; x <= 14; ++x) Put(f, x, y, 204, 51, 255);    // head 15 px
        for (int y = 19; y <= 26; ++y)
            for (int x = 10; x <= 14; ++x) Put(f, x, y, 204, 51, 255);    // torso 40 px

        const RectI roi = FovRect(64, 64, 63, 63, 0, 0);
        const Detection trig = Detect(f, roi, &purple, 1, 3, false, 4, false);
        CHECK(trig.found && trig.pixels == 3 && trig.top_y == 31);

        const Detection aim = Detect(f, roi, &purple, 1, 3, false, 4, true);
        CHECK(aim.found && aim.pixels == 55);
        CHECK(aim.top_y == 8 && aim.bottom_y == 26);
        CHECK(aim.cy >= 8.0f && aim.cy <= 16.0f);
    }
    {   // Aim regression: a head fragment detached from a wider, lower torso is
        // grouped with it for the bounding box, while cx follows the topmost
        // (head) fragment rather than the torso/union centroid.
        Frame f = MakeFrame(64, 64);
        for (int y = 6; y <= 10; ++y)
            for (int x = 20; x <= 24; ++x) Put(f, x, y, 204, 51, 255);    // head centre x=22
        for (int y = 23; y <= 31; ++y)
            for (int x = 27; x <= 33; ++x) Put(f, x, y, 204, 51, 255);    // torso centre x=30

        const RectI roi = FovRect(64, 64, 63, 63, 0, 0);
        const Detection plain = Detect(f, roi, &purple, 1, 3, false, 4, false);
        CHECK(plain.found && plain.top_y == 23);

        const Detection aim = Detect(f, roi, &purple, 1, 3, false, 4, true);
        CHECK(aim.found && aim.pixels == 25 + 63);
        CHECK(aim.top_y == 6 && aim.bottom_y == 31);
        CHECK(aim.cx > 21.5f && aim.cx < 22.5f);

        // Two complete silhouettes farther apart horizontally stay separate:
        // the near one wins on its own bbox instead of averaging both.
        Frame two = MakeFrame(64, 64);
        for (int y = 10; y <= 30; ++y) {
            for (int x = 28; x <= 32; ++x) Put(two, x, y, 204, 51, 255);
            for (int x = 4; x <= 8; ++x) Put(two, x, y, 204, 51, 255);
        }
        const Detection near_aim = Detect(two, roi, &purple, 1, 3, false, 4, true);
        CHECK(near_aim.found && near_aim.cx > 29.0f && near_aim.cx < 31.0f);
        CHECK(near_aim.top_y == 10 && near_aim.bottom_y == 30);
    }
}
