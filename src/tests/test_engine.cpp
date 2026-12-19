#include "../engine.hpp"

#include <cmath>

#include "test_util.hpp"

static Detection Det(float cx, float cy) {
    Detection d;
    d.found = true;
    d.cx = cx;
    d.cy = cy;
    d.pixels = 40;
    return d;
}

static Detection DetBox(float cx, float cy, int top_y, int bottom_y) {
    Detection d = Det(cx, cy);
    d.top_y = top_y;
    d.bottom_y = bottom_y;
    return d;
}

// Detector provides a top-fixed head anchor in cy (engine uses det.cy directly).
static Detection DetTopFixed(float cx, int top_y, int bottom_y) {
    Detection d = Det(cx, 0.0f);
    d.top_y = top_y;
    d.bottom_y = bottom_y;
    const int h = bottom_y > top_y ? (bottom_y - top_y) : 0;
    const float head_off = 5.0f < (static_cast<float>(h) * 0.20f) ? 5.0f
                                                                   : (static_cast<float>(h) * 0.20f);
    d.cy = static_cast<float>(top_y) + head_off;
    return d;
}

void RunEngineTests() {
    {   // The aim observation timestamp is the estimated camera pose behind
        // the pixels, not the decode time. It must carry the same latency the
        // host compensates; a genuinely older frame still wins.
        CHECK(AimCaptureMs(100000, 100, 99998) == 99900);
        CHECK(AimCaptureMs(100000, 0, 99998) == 99998);
        CHECK(AimCaptureMs(100000, 100, 99800) == 99800);
        CHECK(AimCaptureMs(100000, 300, 100050) == 99700);
        CHECK(AimCaptureMs(100000, 100, 0) == 99900);
    }

    {   // Aim bridging never drops below 4 px, even when the operator lowers
        // the shared "Join gaps" slider. The trigger keeps that value.
        CHECK(AimDetectGap(0) == 4);
        CHECK(AimDetectGap(2) == 4);
        CHECK(AimDetectGap(3) == 4);
        CHECK(AimDetectGap(4) == 4);
        CHECK(AimDetectGap(9) == 9);
    }

    cb::Config cfg = cb::DefaultConfig();
    cfg.mode = 2;
    cfg.enabled = true;
    cfg.aim_max_step = 1000;
    cfg.aim_smoothing = 35;
    const Detection none;

    {   // no target -> nothing
        EngineState st; BindState b{true, true};
        EngineOut o = Decide(cfg, none, none, b, 1920, 1080, st, 16);
        CHECK(!o.fire && !o.has_move);
    }
    {   // trigger held, crosshair target found, cooldown free -> fires
        EngineState st; BindState b{false, true};
        EngineOut o = Decide(cfg, none, Det(960, 540), b, 1920, 1080, st, 16);
        CHECK(o.fire);
        CHECK(st.cooldown_left_ms >= cfg.trigger_cooldown_ms - cfg.hold_rand_ms / 2);
        CHECK(st.cooldown_left_ms <= cfg.trigger_cooldown_ms + cfg.hold_rand_ms / 2);
    }
    {   // cooldown blocks the second shot
        EngineState st; BindState b{false, true};
        Decide(cfg, none, Det(960, 540), b, 1920, 1080, st, 16);
        EngineOut o = Decide(cfg, none, Det(960, 540), b, 1920, 1080, st, 16);
        CHECK(!o.fire);
    }
    {   // target only in the wide aim FOV: no fire, but aim moves
        EngineState st; BindState b{true, false};
        EngineOut o = Decide(cfg, Det(1060, 540), none, b, 1920, 1080, st, 16);
        CHECK(!o.fire && o.has_move && o.move_dx > 0);
    }
    {   // trigger target under the crosshair fires even if the aim target is far
        EngineState st; BindState b{true, true};
        Detection aim = Det(1900, 100);
        EngineOut o = Decide(cfg, aim, Det(960, 540), b, 1920, 1080, st, 16);
        CHECK(o.fire && o.has_move && o.move_dx > 0);
    }
    {   // aim not held -> no movement
        EngineState st; BindState b{false, true};
        EngineOut o = Decide(cfg, Det(1060, 540), Det(960, 540), b, 1920, 1080, st, 16);
        CHECK(!o.has_move);
    }
    {   // max step clamps the converted movement (counts)
        cb::Config c = cfg; c.aim_max_step = 5;
        EngineState st; BindState b{true, false};
        EngineOut o = Decide(c, Det(1500, 540), none, b, 1920, 1080, st, 16);
        CHECK(o.has_move && o.move_dx <= 5 && o.move_dx >= 1);
    }
    {   // sens scaling: lower sens -> larger counts for the same pixel delta
        cb::Config slow = cfg; slow.sens = 0.2f;
        EngineState a, b2; BindState b{true, false};
        int fast = Decide(cfg, Det(1100, 540), none, b, 1920, 1080, a, 16).move_dx;
        int slowdx = Decide(slow, Det(1100, 540), none, b, 1920, 1080, b2, 16).move_dx;
        CHECK(slowdx > fast);
    }
    {   // video smaller than the game: delta must be scaled up
        EngineState st; BindState b{true, false};
        int at1080 = Decide(cfg, Det(1100, 540), none, b, 1920, 1080, st, 16).move_dx;
        EngineState st2;
        int at720 = Decide(cfg, Det(1100, 340), none, b, 1280, 720, st2, 16).move_dx;
        CHECK(at720 > at1080);
    }
    {   // cropped OBS source: 128 game px across the video, not the full 1920
        cb::Config full = cfg; full.source_game_width = 0;
        cb::Config crop = cfg; crop.source_game_width = 128;
        EngineState a, b2; BindState b{true, false};
        int full_dx = Decide(full, Det(70, 64), none, b, 128, 128, a, 16).move_dx;
        int crop_dx = Decide(crop, Det(70, 64), none, b, 128, 128, b2, 16).move_dx;
        CHECK(full_dx > crop_dx * 10);
    }
    {   // humanizer input: raw counts, independent of the smoothing slider
        EngineState st; BindState b{true, false};
        cb::Config c = cfg; c.aim_smoothing = 100;
        EngineOut o = Decide(c, Det(1060, 540), none, b, 1920, 1080, st, 16, false);
        CHECK(o.aim_found);
        CHECK(o.aim_error_x > 0.0f && std::fabs(o.aim_error_y) < 1e-4f);
        CHECK(!o.has_move && !o.fire);
        CHECK(st.residual_x == 0.0f && st.residual_y == 0.0f);

        EngineState st2;
        cb::Config c2 = cfg; c2.aim_smoothing = 0;
        EngineOut o2 = Decide(c2, Det(1060, 540), none, b, 1920, 1080, st2, 16, false);
        CHECK(std::fabs(o.aim_error_x - o2.aim_error_x) < 1e-4f);
    }
    {   // humanizer input keeps the vertical sign
        EngineState st; BindState b{true, false};
        EngineOut up = Decide(cfg, Det(960, 500), none, b, 1920, 1080, st, 16, false);
        EngineState st2;
        EngineOut down = Decide(cfg, Det(960, 580), none, b, 1920, 1080, st2, 16, false);
        CHECK(up.aim_error_y < 0.0f);
        CHECK(down.aim_error_y > 0.0f);
    }
    {   // Head anchor: detector emits a top-fixed head anchor in cy.
        // Engine must use det.cy directly (not recompute from bottom_y).
        EngineState st; BindState b{true, false};
        EngineOut o = Decide(cfg, DetTopFixed(960, 480, 620), none, b, 1920, 1080,
                             st, 16, false);
        CHECK(o.aim_error_px_y < 0.0f);
        CHECK(o.aim_error_px_y > -60.0f);
    }
    {   // Lower-body outline can detach from torso (more than detector bridge).
        // Top-fixed detector anchor (same min_y) must keep aim stable despite
        // bottom/centroid changes.
        EngineState a, b2; BindState b{true, false};
        const EngineOut full = Decide(cfg, DetTopFixed(960, 480, 620), none, b,
                                      1920, 1080, a, 16, false);
        const EngineOut torso = Decide(cfg, DetTopFixed(960, 480, 587), none, b,
                                       1920, 1080, b2, 16, false);
        CHECK(full.aim_error_px_y < 0.0f);
        CHECK(torso.aim_error_px_y < 0.0f);
        CHECK(std::fabs(full.aim_error_px_y - torso.aim_error_px_y) <= 1e-3f);
    }
    {   // disabled config never fires or moves
        cb::Config off = cfg; off.enabled = false;
        EngineState st; BindState b{true, true};
        EngineOut o = Decide(off, Det(1100, 540), Det(960, 540), b, 1920, 1080, st, 16);
        CHECK(!o.fire && !o.has_move);
    }
    {   // trigger-only mode ignores aim, aim-only ignores trigger
        cb::Config trig = cfg; trig.mode = 0;
        EngineState s1; BindState b{true, true};
        EngineOut o1 = Decide(trig, none, Det(960, 540), b, 1920, 1080, s1, 16);
        CHECK(o1.fire && !o1.has_move);

        cb::Config aim = cfg; aim.mode = 1;
        EngineState s2;
        EngineOut o2 = Decide(aim, Det(1100, 540), none, b, 1920, 1080, s2, 16);
        CHECK(!o2.fire && o2.has_move);
    }
}
