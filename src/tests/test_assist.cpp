#include "../aim_assist.hpp"
#include "../assist_presets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

#include "test_util.hpp"

namespace {

const char* kDll = "..\\third_party\\abcurves_lib\\abcurves.dll";

// 640x640 video at 30 deg hFOV, Valorant 0.40 sensitivity.
constexpr float kDegreesPerPixel = 30.0f / 640.0f;
constexpr float kDegreesPerCount = 0.07f * 0.40f;
constexpr float kPixelsPerCount = kDegreesPerCount / kDegreesPerPixel;

cb::AimObservation MakeObservation(int64_t capture_ms, float x_px, float y_px) {
    cb::AimObservation observation;
    observation.found = true;
    observation.error_x_px = x_px;
    observation.error_y_px = y_px;
    observation.frame_w = 640;
    observation.frame_h = 640;
    observation.video_hfov_deg = 30.0f;
    observation.capture_ms = capture_ms;
    observation.receipt_ms = capture_ms;
    return observation;
}

cb::AimAssistTuning MakeTuning() {
    cb::AimAssistTuning tuning;
    tuning.model_ms = 16;
    tuning.humanize_ms = 40;
    tuning.assist_pct = 100;
    tuning.hold_ms = 80;
    tuning.latency_ms = 0;
    tuning.deadband_px = 0.0f;
    tuning.hysteresis_px = 0.0f;
    tuning.max_step = 1000;
    tuning.sens = 0.40f;
    tuning.lock_mouse = true;
    return tuning;
}

int SumX(const std::vector<cb::AimPush>& pushes) {
    int sum = 0;
    for (const auto& push : pushes) sum += push.dx;
    return sum;
}

int SumY(const std::vector<cb::AimPush>& pushes) {
    int sum = 0;
    for (const auto& push : pushes) sum += push.dy;
    return sum;
}

// Simulates the engine's 1 ms Pump cadence. The test does not model the
// AimStream queue here, so pending stays zero; the state-machine tests below
// supply their own queue counts where the hand-over release depends on it.
void PumpEveryMs(cb::AimAssist& assist, std::int64_t from_ms, std::int64_t to_ms,
                 const cb::AimAssistTuning& tuning, std::vector<cb::AimPush>* pushes = nullptr) {
    for (std::int64_t t = from_ms; t <= to_ms; ++t) {
        assist.Pump(t, 0, tuning, [&](std::int64_t due_ms, int dx, int dy) {
            if (pushes) pushes->push_back(cb::AimPush{ due_ms, dx, dy });
        });
    }
}

// Drive a real video cadence (an observation every frame_ms, Pump every 1 ms)
// with a fixed residual and stop as soon as the settled hand-over starts.
std::int64_t DriveUntilHandover(cb::AimAssist& assist, std::int64_t from_ms, float x_px,
                                float y_px, const cb::AimAssistTuning& tuning,
                                int frame_ms = 16, int timeout_ms = 2000) {
    for (std::int64_t t = from_ms; t <= from_ms + timeout_ms; ++t) {
        if ((t - from_ms) % frame_ms == 0)
            assist.Observe(MakeObservation(t, x_px, y_px), t, true, tuning);
        assist.Tick(t, true, tuning);
        assist.Pump(t, 0, tuning, [](std::int64_t due_ms, int dx, int dy) {
            (void)due_ms; (void)dx; (void)dy;
        });
        if (assist.Handover()) return t;
    }
    return 0;
}

struct ClosedLoopResult {
    int on_target_ms = -1;
    int first_move_ms = -1;
    float final_error_px = 0.0f;
    float final_y_px = 0.0f;
    float max_abs_y_px = 0.0f;
    long total_dx = 0;
    long total_dy = 0;
    float camera_path_px = 0.0f;
    int frames = 0;
    int dropped_reports = 0;
};

struct ObservationScale {
    int frame_w = 640;
    int frame_h = 640;
    float video_hfov = 30.0f;
    int game_width = 0;
    float game_hfov = 0.0f;
    int cover_width_game_px = 0;
    float pixels_per_count = kPixelsPerCount;

    cb::AimObservation Make(std::int64_t capture_ms, float x_px, float y_px) const {
        cb::AimObservation observation;
        observation.found = true;
        observation.error_x_px = x_px;
        observation.error_y_px = y_px;
        observation.frame_w = frame_w;
        observation.frame_h = frame_h;
        observation.video_hfov_deg = video_hfov;
        observation.game_width = game_width;
        observation.game_hfov_deg = game_hfov;
        observation.cover_width_game_px = cover_width_game_px;
        observation.capture_ms = capture_ms;
        observation.receipt_ms = capture_ms;
        return observation;
    }
};

// Physical camera scale for a synthetic observation source: video pixels the
// player's view moves per native mouse count at 0.40 sensitivity. Derived from
// the same projection the assist uses, so the closed loop is self-consistent.
float PixelsPerNative(const ObservationScale& s, float sens = 0.40f) {
    constexpr double kPi = 3.14159265358979323846;
    double tan_per_px = 0.0;
    if (s.game_width > 0 && s.game_hfov > 0.0f) {
        const double cover =
            s.cover_width_game_px > 0 ? s.cover_width_game_px : s.game_width;
        const double tan_h = std::tan(static_cast<double>(s.game_hfov) * kPi / 360.0);
        tan_per_px = 2.0 * cover * tan_h /
                     (static_cast<double>(s.frame_w) * static_cast<double>(s.game_width));
    } else {
        const double tan_h = std::tan(static_cast<double>(s.video_hfov) * kPi / 360.0);
        tan_per_px = 2.0 * tan_h / static_cast<double>(s.frame_w);
    }
    const double deg_per_px = std::atan(tan_per_px) * 180.0 / kPi;
    return static_cast<float>(0.07 * static_cast<double>(sens) / deg_per_px);
}

// Drives AimAssist exactly like Engine does: 16 ms observations, a 1 ms
// output clock, and a camera that accumulates the pushed native reports.
ClosedLoopResult RunClosedLoop(float target_x_px, float target_y_px,
                               const cb::AimAssistTuning& tuning, int run_ms,
                               const ObservationScale& scale = ObservationScale{},
                               float target_vx_px_ms = 0.0f,
                               float target_vy_px_ms = 0.0f,
                               int drop_every = 0,
                               std::int64_t start_ms = 1000000,
                               int actual_delay_ms = -1,
                               int frame_ms = 16) {
    cb::AimAssist assist;
    std::string error;
    CHECK(assist.Init(kDll, "definitely_missing.profile", tuning.model_ms, &error));
    if (!assist.Ready()) return {};

    struct Pending {
        std::int64_t due_ms;
        int dx;
        int dy;   // screen/Y-down
    };
    std::deque<Pending> pending;
    std::vector<std::pair<float, float>> camera_history(
        static_cast<size_t>(run_ms) + 1, { 0.0f, 0.0f });
    ClosedLoopResult result;
    float camera_x = 0.0f;
    float camera_y = 0.0f;
    int nonzero_pushes = 0;
    const std::int64_t t0 = start_ms;

    for (int ms = 0; ms < run_ms; ++ms) {
        const std::int64_t now = t0 + ms;
        while (!pending.empty() && pending.front().due_ms <= now) {
            const float step_x = static_cast<float>(pending.front().dx) * scale.pixels_per_count;
            const float step_y = static_cast<float>(pending.front().dy) * scale.pixels_per_count;
            camera_x += step_x;
            camera_y += step_y;
            result.camera_path_px += std::sqrt(step_x * step_x + step_y * step_y);
            if (result.first_move_ms < 0 &&
                (pending.front().dx != 0 || pending.front().dy != 0))
                result.first_move_ms = ms;
            result.total_dx += pending.front().dx;
            result.total_dy += pending.front().dy;
            pending.pop_front();
        }
        result.max_abs_y_px = (std::max)(result.max_abs_y_px, std::fabs(camera_y));
        camera_history[static_cast<size_t>(ms)] = { camera_x, camera_y };

        const float target_now_x = target_x_px + target_vx_px_ms * static_cast<float>(ms);
        const float target_now_y = target_y_px + target_vy_px_ms * static_cast<float>(ms);
        const float error_x = target_now_x - camera_x;
        const float error_y = target_now_y - camera_y;
        const float radius = std::sqrt(error_x * error_x + error_y * error_y);
        if (result.on_target_ms < 0 && radius <= tuning.deadband_px) {
            result.on_target_ms = ms;
        }

        if (frame_ms > 0 && ms % frame_ms == 0) {
            // The real pipeline sees a frame captured before the current
            // camera position. Feed the observation from that older camera so
            // the assist's latency compensation is exercised, not bypassed.
            // actual_delay_ms lets a test model a real transport age that
            // differs from the tuning's latency assumption.
            int delay = actual_delay_ms >= 0 ? actual_delay_ms : tuning.latency_ms;
            delay = (std::min)(run_ms, (std::max)(0, delay));
            const int capture_ms = ms - delay;
            const float capture_x = camera_history[static_cast<size_t>((std::max)(0, capture_ms))].first;
            const float capture_y = camera_history[static_cast<size_t>((std::max)(0, capture_ms))].second;
            const float target_capture_x =
                target_x_px + target_vx_px_ms * static_cast<float>((std::max)(0, capture_ms));
            const float target_capture_y =
                target_y_px + target_vy_px_ms * static_cast<float>((std::max)(0, capture_ms));
            cb::AimObservation observation =
                scale.Make(now - delay, target_capture_x - capture_x,
                           target_capture_y - capture_y);
            observation.receipt_ms = now;
            assist.Observe(observation, now, true, tuning);
            ++result.frames;
        }
        assist.Tick(now, true, tuning);
        assist.Pump(now, static_cast<int>(pending.size()), tuning,
                    [&](std::int64_t due, int dx, int dy) {
                        // Model an AimStream drop: the planner already counted
                        // this report as executed, but the camera never moves.
                        if ((dx != 0 || dy != 0) && drop_every > 0 &&
                            ++nonzero_pushes % drop_every == 0) {
                            ++result.dropped_reports;
                            return;
                        }
                        pending.push_back(Pending{ due, dx, dy });
                    });
    }

    const float target_final_x =
        target_x_px + target_vx_px_ms * static_cast<float>(run_ms);
    const float target_final_y =
        target_y_px + target_vy_px_ms * static_cast<float>(run_ms);
    result.final_error_px =
        std::sqrt((target_final_x - camera_x) * (target_final_x - camera_x) +
                  (target_final_y - camera_y) * (target_final_y - camera_y));
    result.final_y_px = target_final_y - camera_y;
    assist.End(t0 + run_ms);
    assist.Shutdown();
    return result;
}

} // namespace

void RunAssistTests() {
    cb::AimAssist assist;
    std::string error;
    CHECK(assist.Init(kDll, "definitely_missing.profile", 16, &error));
    CHECK(assist.Ready());
    CHECK(assist.ModelMs() == 16);
    CHECK(assist.ProfileIsEmbedded());
    CHECK(!assist.Engaged());

    {   // Full-viewport calibration for a centered 320 px crop of a 1920 px,
        // 103-degree view. The crop is ~23.7 degrees wide; the old linear
        // video_hfov approximation would claim 17.2 and underestimate the
        // angular error by ~1.39x.
        cb::AimObservation crop;
        crop.frame_w = 320;
        crop.frame_h = 320;
        crop.game_width = 1920;
        crop.game_hfov_deg = 103.0f;
        crop.cover_width_game_px = 320;

        constexpr double kPi = 3.14159265358979323846;
        constexpr double kCommon = 0.0003509487083280618;
        const double half = 103.0 * kPi / 360.0;
        const double expected = std::atan((320.0 / 1920.0) * std::tan(half)) / kCommon;

        float common_x = 0.0f;
        float common_y = 0.0f;
        CHECK(assist.PixelToCommon(crop, 160.0f, 0.0f, &common_x, &common_y));
        CHECK(std::fabs(static_cast<double>(common_x) - expected) < 1.0);
        CHECK(std::fabs(common_y) < 0.01f);

        const float pixels_per_count = assist.PixelsPerCount(crop);
        CHECK(pixels_per_count > 0.36f && pixels_per_count < 0.39f);
        float one_x = 0.0f;
        float one_y = 0.0f;
        CHECK(assist.PixelToCommon(crop, pixels_per_count, 0.0f, &one_x, &one_y));
        const double native_to_common =
            ((0.07 * 0.40) * kPi / 180.0) / kCommon;
        CHECK(std::fabs(static_cast<double>(one_x) - native_to_common) < 0.01);

        cb::AimObservation legacy = crop;
        legacy.game_width = 0;
        legacy.game_hfov_deg = 0.0f;
        legacy.cover_width_game_px = 0;
        legacy.video_hfov_deg = 103.0f * 320.0f / 1920.0f;
        float legacy_x = 0.0f;
        CHECK(assist.PixelToCommon(legacy, 160.0f, 0.0f, &legacy_x, &common_y));
        CHECK(common_x > legacy_x * 1.3f);
    }

    const std::int64_t t0 = 100000;
    cb::AimAssistTuning tuning = MakeTuning();

    {   // A right-side target produces rightward native reports.
        assist.Observe(MakeObservation(t0, 100.0f, 0.0f), t0, true, tuning);
        CHECK(assist.Engaged());
        CHECK(assist.Pursuing());
        CHECK(assist.AssistActive());
        CHECK(assist.LockWanted());
        CHECK(assist.Weight() > 0.99f);

        std::vector<cb::AimPush> pushes;
        PumpEveryMs(assist, t0, t0 + 240, tuning, &pushes);
        CHECK(!pushes.empty());
        CHECK(SumX(pushes) > 8);
        for (std::size_t i = 1; i < pushes.size(); ++i)
            CHECK(pushes[i].due_ms >= pushes[i - 1].due_ms);

        assist.End(t0 + 240);
    }

    {   // Assistance is continuous: the old 40 ms fade-out must not end the
        // engagement while the target is still outside the deadband.
        cb::AimAssistTuning slow = MakeTuning();
        slow.assist_pct = 35;
        slow.humanize_ms = 40;
        slow.deadband_px = 2.0f;
        slow.hysteresis_px = 6.0f;
        slow.hold_ms = 2000;

        assist.Observe(MakeObservation(t0 + 200, 100.0f, 0.0f), t0 + 200, true, slow);
        CHECK(assist.Engaged());

        std::vector<cb::AimPush> late;
        PumpEveryMs(assist, t0 + 200, t0 + 700, slow, &late);
        assist.Tick(t0 + 700, true, slow);
        CHECK(assist.Engaged());
        CHECK(assist.Pursuing());
        CHECK(assist.AssistActive());
        CHECK(assist.LockWanted());
        CHECK(assist.Weight() > 0.99f);
        CHECK(!late.empty());
        CHECK(SumX(late) > 0);
        assist.End(t0 + 750);
    }

    {   // A downward target stays downward after the Y-up -> Y-down flip.
        assist.Observe(MakeObservation(t0 + 1000, 0.0f, 100.0f), t0 + 1000, true, tuning);
        CHECK(assist.Engaged());
        std::vector<cb::AimPush> pushes;
        PumpEveryMs(assist, t0 + 1000, t0 + 1240, tuning, &pushes);
        CHECK(!pushes.empty());
        CHECK(SumY(pushes) > 8);
        assist.End(t0 + 1240);
    }

    {   // Deadband enters a hand-over window, keeps the axes locked until the
        // queued output has drained, then releases the engagement to manual.
        // The hand-over is only armed once the committed plan has been still
        // and the residual stable for the whole settle window.
        cb::AimAssistTuning db = MakeTuning();
        db.assist_pct = 50;
        db.humanize_ms = 100;
        db.deadband_px = 2.0f;
        db.hysteresis_px = 6.0f;
        db.hold_ms = 2000;
        const cb::AimPushFn sink = [](std::int64_t, int, int) {};

        const std::int64_t db0 = t0 + 2000;
        assist.Observe(MakeObservation(db0, 100.0f, 0.0f), db0, true, db);
        CHECK(assist.Engaged());
        CHECK(assist.Pursuing());

        std::vector<cb::AimPush> outside;
        PumpEveryMs(assist, db0, db0 + 1400, db, &outside);
        CHECK(!outside.empty());

        // Real 16 ms video cadence at 1 px residual. The first 100 ms is less
        // than the 150 ms settle window, so the hand-over must stay disarmed.
        const std::int64_t on_ms = db0 + 1400;
        const std::int64_t early_end = on_ms + 100;
        for (std::int64_t t = on_ms; t <= early_end; ++t) {
            if ((t - on_ms) % 16 == 0)
                assist.Observe(MakeObservation(t, 1.0f, 0.0f), t, true, db);
            assist.Tick(t, true, db);
            assist.Pump(t, 0, db, sink);
        }
        CHECK(assist.Pursuing());
        CHECK(!assist.DeadbandActive());
        CHECK(!assist.Handover());

        // Keep the residual still until the settle window has elapsed.
        std::int64_t hand_ms = 0;
        for (std::int64_t t = early_end + 1; t <= db0 + 3000; ++t) {
            if ((t - on_ms) % 16 == 0)
                assist.Observe(MakeObservation(t, 1.0f, 0.0f), t, true, db);
            assist.Tick(t, true, db);
            assist.Pump(t, 0, db, sink);
            if (assist.Handover()) {
                hand_ms = t;
                break;
            }
        }
        CHECK(hand_ms > 0);
        CHECK(assist.Engaged());
        CHECK(assist.DeadbandActive());
        CHECK(!assist.Pursuing());
        CHECK(assist.Handover());
        CHECK(assist.AssistActive());
        CHECK(assist.LockWanted());
        CHECK(assist.Weight() > 0.9f);

        // The window expired, but queued reports still keep it locked.
        assist.Pump(hand_ms + 150, 3, db, sink);
        CHECK(assist.Handover());
        CHECK(assist.LockWanted());

        // Queue drained: release the engagement to manual.
        assist.Pump(hand_ms + 160, 0, db, sink);
        CHECK(!assist.Handover());
        CHECK(!assist.AssistActive());
        CHECK(!assist.LockWanted());
        CHECK(assist.Engaged());
        CHECK(assist.DeadbandActive());
        CHECK(assist.Weight() < 0.01f);

        // The engagement stays alive while the target remains visible. Any
        // residual output is sub-count renderer dither, never a new flick.
        const float idle_target_x = assist.LastTargetX();
        std::vector<cb::AimPush> idle;
        assist.Observe(MakeObservation(hand_ms + 200, 1.0f, 0.0f), hand_ms + 200, true, db);
        CHECK(assist.Engaged());
        CHECK(!assist.AssistActive());
        for (std::int64_t t = hand_ms + 210; t <= hand_ms + 225; ++t) {
            assist.Tick(t, true, db);
            assist.Pump(t, 0, db, [&](std::int64_t due_ms, int dx, int dy) {
                idle.push_back(cb::AimPush{ due_ms, dx, dy });
            });
        }
        for (const cb::AimPush& p : idle)
            CHECK(std::abs(p.dx) <= 1 && std::abs(p.dy) <= 1);
        CHECK(std::fabs(assist.LastTargetX() - idle_target_x) < 1e-3f);

        // Leaving the hysteresis band resumes pursuit, but the new residual
        // must settle before the next correction is sent.
        const std::int64_t leave = hand_ms + 250;
        const float before_x = assist.LastTargetX();
        std::vector<cb::AimPush> again;
        std::int64_t moved_ms = 0;
        for (std::int64_t t = leave; t <= leave + 600; ++t) {
            if ((t - leave) % 16 == 0)
                assist.Observe(MakeObservation(t, 10.0f, 0.0f), t, true, db);
            assist.Tick(t, true, db);
            assist.Pump(t, 0, db, [&](std::int64_t due_ms, int dx, int dy) {
                again.push_back(cb::AimPush{ due_ms, dx, dy });
            });
            if (moved_ms == 0 &&
                std::fabs(assist.LastTargetX() - before_x) > 1e-3f)
                moved_ms = t;
        }
        CHECK(assist.Engaged());
        CHECK(assist.Pursuing());
        CHECK(assist.AssistActive());
        CHECK(assist.LockWanted());
        CHECK(moved_ms > 0);
        CHECK(moved_ms >= leave + 150);
        CHECK(!again.empty());
        CHECK(SumX(again) > 0);

        assist.End(leave + 600);
    }

    {   // Once centered, a small residual inside the hysteresis band must hold.
        // Re-planning a 2-4 px error made the crosshair hunt left/right around a
        // stationary target: every settle re-armed ABCurves and generated a new
        // correction. Only leaving the hysteresis radius may resume pursuit,
        // and that new correction waits for its own settled residual.
        cb::AimAssistTuning hold = MakeTuning();
        hold.assist_pct = 60;
        hold.humanize_ms = 25;
        hold.deadband_px = 1.5f;
        hold.hysteresis_px = 4.0f;
        hold.hold_ms = 2000;
        const cb::AimPushFn sink = [](std::int64_t, int, int) {};

        const std::int64_t h0 = t0 + 6000;
        assist.Observe(MakeObservation(h0, 100.0f, 0.0f), h0, true, hold);
        CHECK(assist.Engaged());
        CHECK(assist.Pursuing());
        std::vector<cb::AimPush> acquire;
        PumpEveryMs(assist, h0, h0 + 1400, hold, &acquire);
        CHECK(!acquire.empty());

        const std::int64_t on_ms = h0 + 1400;
        const std::int64_t hand_ms =
            DriveUntilHandover(assist, on_ms, 1.0f, 0.0f, hold, 16, 1000);
        CHECK(hand_ms > 0);
        CHECK(assist.DeadbandActive());
        CHECK(!assist.Pursuing());
        CHECK(assist.Handover());

        // Let the short hand-over fade finish while the target stays centered.
        for (std::int64_t t = hand_ms + 1; t <= hand_ms + 120; ++t) {
            if ((t - on_ms) % 16 == 0)
                assist.Observe(MakeObservation(t, 1.0f, 0.0f), t, true, hold);
            assist.Tick(t, true, hold);
            assist.Pump(t, 0, hold, sink);
        }
        CHECK(!assist.Handover());
        CHECK(assist.DeadbandActive());
        CHECK(!assist.Pursuing());
        CHECK(!assist.AssistActive());

        // A 3 px residual stays inside the 4 px hysteresis band even through a
        // full settle window: the committed target must remain untouched.
        const float held_target_x = assist.LastTargetX();
        const std::int64_t inside_ms = hand_ms + 130;
        for (std::int64_t t = inside_ms; t <= inside_ms + 400; ++t) {
            if ((t - inside_ms) % 16 == 0)
                assist.Observe(MakeObservation(t, 3.0f, 0.0f), t, true, hold);
            assist.Tick(t, true, hold);
            assist.Pump(t, 0, hold, sink);
        }
        CHECK(std::fabs(assist.LastTargetX() - held_target_x) < 1e-3f);
        CHECK(assist.DeadbandActive());
        CHECK(!assist.Pursuing());

        // Leaving the band (6 px > 4 px) resumes pursuit, waits for the new
        // residual to settle, then submits a correction.
        const std::int64_t leave = inside_ms + 500;
        std::vector<cb::AimPush> moved;
        std::int64_t moved_ms = 0;
        for (std::int64_t t = leave; t <= leave + 600; ++t) {
            if ((t - leave) % 16 == 0)
                assist.Observe(MakeObservation(t, 6.0f, 0.0f), t, true, hold);
            assist.Tick(t, true, hold);
            assist.Pump(t, 0, hold, [&](std::int64_t due_ms, int dx, int dy) {
                moved.push_back(cb::AimPush{ due_ms, dx, dy });
            });
            if (moved_ms == 0 &&
                std::fabs(assist.LastTargetX() - held_target_x) > 1e-3f)
                moved_ms = t;
        }
        CHECK(assist.Pursuing());
        CHECK(moved_ms > 0);
        CHECK(moved_ms >= leave + 150);
        CHECK(!moved.empty());
        CHECK(SumX(moved) > 0);

        assist.End(leave + 600);
    }

    {   // A single lost frame during the hand-over window must not leave the
        // engagement alive but idle. Reacquiring at 4 px resets on_target_, but
        // the old state machine left pursuing_ and handover_ false, so every
        // later frame returned early until the bind was released. This is the
        // real "it only pulled once" path.
        cb::AimAssistTuning reacquire = MakeTuning();
        reacquire.assist_pct = 50;
        reacquire.humanize_ms = 100;
        reacquire.deadband_px = 2.0f;
        reacquire.hysteresis_px = 6.0f;
        reacquire.hold_ms = 2000;

        const std::int64_t r0 = t0 + 3000;
        assist.Observe(MakeObservation(r0, 100.0f, 0.0f), r0, true, reacquire);
        CHECK(assist.Pursuing());
        PumpEveryMs(assist, r0, r0 + 1400, reacquire);

        const std::int64_t r0_hand =
            DriveUntilHandover(assist, r0 + 1400, 1.0f, 0.0f, reacquire, 16, 1000);
        CHECK(r0_hand > 0);
        CHECK(assist.DeadbandActive());
        CHECK(assist.Handover());

        cb::AimObservation lost = MakeObservation(r0_hand + 16, 0.0f, 0.0f);
        lost.found = false;
        assist.Observe(lost, r0_hand + 16, true, reacquire);
        CHECK(assist.Engaged());

        assist.Observe(MakeObservation(r0_hand + 32, 4.0f, 0.0f), r0_hand + 32, true, reacquire);
        CHECK(assist.Engaged());
        CHECK(assist.Pursuing());
        CHECK(assist.AssistActive());

        std::vector<cb::AimPush> resumed;
        PumpEveryMs(assist, r0_hand + 32, r0_hand + 300, reacquire, &resumed);
        CHECK(assist.Pursuing());
        CHECK(assist.AssistActive());
        CHECK(!resumed.empty());

        assist.End(r0_hand + 300);
    }

    {   // Same hole after the hand-over has already expired: the engagement is
        // resting on-target (pursuing_=handover_=false, on_target_=true), then
        // loses the target for one frame and reacquires outside the deadband.
        // A fresh acquisition must pursue again.
        cb::AimAssistTuning reacquire = MakeTuning();
        reacquire.assist_pct = 50;
        reacquire.humanize_ms = 25;
        reacquire.deadband_px = 2.0f;
        reacquire.hysteresis_px = 6.0f;
        reacquire.hold_ms = 2000;

        const std::int64_t r1 = t0 + 4000;
        const cb::AimPushFn sink = [](std::int64_t, int, int) {};
        assist.Observe(MakeObservation(r1, 100.0f, 0.0f), r1, true, reacquire);
        CHECK(assist.Pursuing());
        PumpEveryMs(assist, r1, r1 + 1400, reacquire);
        const std::int64_t on_ms = r1 + 1400;
        const std::int64_t r1_hand =
            DriveUntilHandover(assist, on_ms, 1.0f, 0.0f, reacquire, 16, 1000);
        CHECK(r1_hand > 0);
        CHECK(assist.Handover());
        for (std::int64_t t = r1_hand + 1; t <= r1_hand + 120; ++t) {
            if ((t - on_ms) % 16 == 0)
                assist.Observe(MakeObservation(t, 1.0f, 0.0f), t, true, reacquire);
            assist.Tick(t, true, reacquire);
            assist.Pump(t, 0, reacquire, sink);
        }
        CHECK(assist.Engaged());
        CHECK(assist.DeadbandActive());
        CHECK(!assist.AssistActive());

        const std::int64_t lost_ms = r1_hand + 130;
        cb::AimObservation lost = MakeObservation(lost_ms, 0.0f, 0.0f);
        lost.found = false;
        assist.Observe(lost, lost_ms, true, reacquire);
        CHECK(assist.Engaged());

        assist.Observe(MakeObservation(lost_ms + 16, 4.0f, 0.0f), lost_ms + 16, true,
                       reacquire);
        CHECK(assist.Pursuing());
        CHECK(assist.AssistActive());

        std::vector<cb::AimPush> resumed;
        PumpEveryMs(assist, lost_ms + 16, lost_ms + 300, reacquire, &resumed);
        CHECK(!resumed.empty());

        assist.End(lost_ms + 300);
    }

    {   // Confirmed loss then reacquire on a different target while pursuing:
        // stale residual/cap baseline from the old target must not clamp the
        // first observation of the new target.
        cb::AimAssistTuning retarget = MakeTuning();
        retarget.assist_pct = 60;
        retarget.humanize_ms = 25;
        retarget.deadband_px = 1.5f;
        retarget.hysteresis_px = 4.0f;
        retarget.hold_ms = 2000;

        const std::int64_t p0 = t0 + 5000;
        assist.Observe(MakeObservation(p0, 100.0f, 0.0f), p0, true, retarget);
        CHECK(assist.Engaged());
        CHECK(assist.Pursuing());
        PumpEveryMs(assist, p0, p0 + 32, retarget);
        // Keep observing the old target so baseline/last_obs_ms are fresh.
        for (std::int64_t t = p0 + 16; t <= p0 + 128; t += 16) {
            assist.Observe(MakeObservation(t, 100.0f, 0.0f), t, true, retarget);
            assist.Tick(t, true, retarget);
            assist.Pump(t, 0, retarget, [](std::int64_t, int, int) {});
        }
        CHECK(assist.Pursuing());

        // Confirmed loss (>=4 frames) while pursuing.
        for (int i = 1; i <= 4; ++i) {
            cb::AimObservation lost = MakeObservation(p0 + 128 + i, 0.0f, 0.0f);
            lost.found = false;
            assist.Observe(lost, p0 + 128 + i, true, retarget);
        }
        CHECK(assist.Engaged());

        // Reacquire on a different target/direction shortly after loss.
        const std::int64_t reacq = p0 + 144;
        assist.Observe(MakeObservation(reacq, -80.0f, 0.0f), reacq, true, retarget);
        CHECK(assist.Engaged());
        CHECK(assist.Pursuing());
        CHECK(std::fabs(assist.LastErrorX() - (-80.0f)) < 1.0f);
        CHECK(std::fabs(assist.LastErrorY() - 0.0f) < 1.0f);

        assist.End(reacq + 10);
    }

    {   // Short motion-quiet window: after a committed correction goes
        // quiet, a stable large residual must re-arm without waiting for the
        // full settle_window_ms planner-motion lookback tail. Full settle gate
        // (elapsed + residual maturity/stability) remains required.
        cb::AimAssistTuning t = MakeTuning();
        t.latency_ms = 100;      // settle_window_ms = latency+margin = 250
        t.assist_pct = 60;
        t.humanize_ms = 25;
        t.deadband_px = 1.5f;
        t.hysteresis_px = 4.0f;
        t.hold_ms = 2000;

        const std::int64_t q0 = t0 + 8000;
        assist.Observe(MakeObservation(q0, 30.0f, 0.0f), q0, true, t);
        CHECK(assist.Engaged());
        CHECK(assist.Pursuing());
        PumpEveryMs(assist, q0, q0 + 16, t);
        const float first_target = assist.LastTargetX();
        CHECK(first_target > 1.0f);

        // Stable residual outside hysteresis+large-residual threshold.
        // settle_window_elapsed at q0+250, residual matures at q0+266.
        // Planner motion from the 30px correction quiets recently before the
        // full 250ms lookback tail expires; short motion window should re-arm.
        std::int64_t rearmed_ms = 0;
        for (std::int64_t tm = q0 + 16; tm <= q0 + 700; tm += 16) {
            assist.Observe(MakeObservation(tm, 15.0f, 0.0f), tm, true, t);
            assist.Tick(tm, true, t);
            assist.Pump(tm, 0, t, [](std::int64_t, int, int) {});
            if (rearmed_ms == 0 && std::fabs(assist.LastTargetX() - first_target) > 1e-3f) {
                rearmed_ms = tm;
                break;
            }
        }
        std::printf("motion-quiet rearm: first_target=%.2f rearmed=%lld delta=%lld\n",
                    static_cast<double>(first_target),
                    static_cast<long long>(rearmed_ms),
                    static_cast<long long>(rearmed_ms - q0));
        CHECK(rearmed_ms > 0);
        // Armed on/near first settled opportunity (not waiting for full motion tail).
        CHECK(rearmed_ms <= q0 + 352);

        assist.End(rearmed_ms + 10);
    }

    {   // Capture/planner delta compensation: when planner commit is ahead of
        // wall-clock session time, receipt is clamped to planner time; capture
        // must shift by the same delta so ABCurves observation age is not
        // inflated by mixed timelines (and capture_us==0 stays a sentinel).
        cb::AimAssist a;
        std::string err2;
        CHECK(a.Init(kDll, "definitely_missing.profile", 16, &err2));
        cb::AimAssistTuning t = MakeTuning();
        t.latency_ms = 0;
        t.assist_pct = 100;
        t.humanize_ms = 25;
        t.deadband_px = 0.0f;
        t.hysteresis_px = 0.0f;
        t.hold_ms = 5000;

        const std::int64_t b = t0 + 20000;
        a.Observe(MakeObservation(b, 100.0f, 0.0f), b, true, t);
        CHECK(a.Engaged());
        // Advance planner to a committed block end (planner timeline can run
        // ahead of wall-clock session time by block commit).
        a.Pump(b, 0, t, [](std::int64_t, int, int) {});
        const std::int64_t planner_us = a.PlannerTimeUs();
        CHECK(planner_us > (std::int64_t)15000);

        // Confirmed loss so next acquisition submits immediately (no settle gate).
        for (int i = 1; i <= 4; ++i) {
            cb::AimObservation lost = MakeObservation(b + i, 0.0f, 0.0f);
            lost.found = false;
            a.Observe(lost, b + i, true, t);
        }
        CHECK(a.Engaged());

        // Reacquire at wall clock b+5 (session_us=5000us) while planner is ahead.
        // Real capture age is 0ms; without compensation age inflates by
        // (planner_us - session_us).
        const std::int64_t reacq = b + 5;
        cb::AimObservation obs = MakeObservation(reacq, 80.0f, 0.0f);
        obs.capture_ms = reacq;
        obs.receipt_ms = reacq;
        a.Observe(obs, reacq, true, t);
        CHECK(a.Engaged());
        CHECK(a.Pursuing());

        const auto d = a.Diagnostics();
        CHECK(d.last_age_us >= 0);
        CHECK(d.last_age_us < 15000);
        CHECK(d.rejected == 0);
        CHECK(d.stale == 0);

        a.End(reacq);
        a.Shutdown();
    }

    {   // A delayed frame is placed at the planner's capture-time virtual
        // position. The receipt-time camera has already moved, so resolving the
        // stale relative error there would make a stationary target run away.
        // No velocity prediction or report compensation is involved.
        cb::AimAssistTuning delayed = MakeTuning();
        delayed.latency_ms = 100;
        delayed.assist_pct = 100;
        delayed.humanize_ms = 100;

        assist.Observe(MakeObservation(t0 + 1300, 100.0f, 0.0f), t0 + 1300, true, delayed);
        CHECK(assist.Engaged());
        CHECK(std::fabs(assist.LastErrorX() - 100.0f) < 1e-4f);
        const float target0 = assist.LastTargetX();
        PumpEveryMs(assist, t0 + 1300, t0 + 1400, delayed);

        cb::AimObservation stale = MakeObservation(t0 + 1250, 100.0f, 0.0f);
        stale.receipt_ms = t0 + 1416;
        assist.Observe(stale, t0 + 1416, true, delayed);
        CHECK(std::fabs(assist.LastErrorX() - 100.0f) < 1e-4f);
        CHECK(std::fabs(assist.LastTargetX() - target0) < 5.0f);
        assist.End(t0 + 1416);
    }

    {   // Strength scales the absolute target, never the rendered reports. A
        // 35% pull must still move, and must not stall short of the deadband.
        cb::AimAssistTuning weak = MakeTuning();
        weak.assist_pct = 35;
        weak.deadband_px = 0.0f;
        weak.hysteresis_px = 0.0f;
        weak.humanize_ms = 100;
        assist.Observe(MakeObservation(t0 + 1500, 100.0f, 0.0f), t0 + 1500, true, weak);
        CHECK(assist.Engaged());
        std::vector<cb::AimPush> pushes;
        PumpEveryMs(assist, t0 + 1500, t0 + 1700, weak, &pushes);
        CHECK(!pushes.empty());
        CHECK(SumX(pushes) > 10);
        assist.End(t0 + 1700);
    }

    {   // Assist at 0% never engages or locks.
        cb::AimAssistTuning off = MakeTuning();
        off.assist_pct = 0;
        assist.Observe(MakeObservation(t0 + 1600, 100.0f, 0.0f), t0 + 1600, true, off);
        CHECK(!assist.Engaged());
        CHECK(!assist.LockWanted());
    }

    {   // Lock can be disabled while the planner still assists.
        cb::AimAssistTuning no_lock = MakeTuning();
        no_lock.lock_mouse = false;
        assist.Observe(MakeObservation(t0 + 1700, 100.0f, 0.0f), t0 + 1700, true, no_lock);
        CHECK(assist.Engaged());
        CHECK(assist.AssistActive());
        CHECK(!assist.LockWanted());
        assist.End(t0 + 1700);
    }

    {   // Target loss keeps the engagement for hold_ms, then releases it.
        assist.Observe(MakeObservation(t0 + 1800, 100.0f, 0.0f), t0 + 1800, true, tuning);
        CHECK(assist.Engaged());
        cb::AimObservation loss = MakeObservation(t0 + 1816, 0.0f, 0.0f);
        loss.found = false;
        assist.Observe(loss, t0 + 1816, true, tuning);
        CHECK(assist.Engaged());
        assist.Tick(t0 + 1850, true, tuning);
        CHECK(assist.Engaged());
        assist.Tick(t0 + 1881, true, tuning);
        CHECK(!assist.Engaged());
    }

    {   // Releasing the bind ends immediately, regardless of the hold timer.
        assist.Observe(MakeObservation(t0 + 1900, 100.0f, 0.0f), t0 + 1900, true, tuning);
        CHECK(assist.Engaged());
        assist.Tick(t0 + 1901, false, tuning);
        CHECK(!assist.Engaged());
    }

    {   // Model changes are deferred while engaged.
        assist.Observe(MakeObservation(t0 + 2000, 100.0f, 0.0f), t0 + 2000, true, tuning);
        CHECK(assist.Engaged());
        CHECK(!assist.EnsureModel(32, &error));
        CHECK(assist.ModelMs() == 16);
        assist.End(t0 + 2000);
        CHECK(assist.EnsureModel(32, &error));
        CHECK(assist.ModelMs() == 32);
        CHECK(assist.EnsureModel(16, &error));
    }

    assist.Shutdown();
    CHECK(!assist.Ready());

    {   // Closed loop: 30 px at 35% must converge into the hold ring, not stall
        // at the deadband edge. The accepted final error is the hysteresis band;
        // re-planning inside it was the post-arrival hunt.
        cb::AimAssistTuning loop = MakeTuning();
        loop.assist_pct = 35;
        loop.deadband_px = 2.0f;
        loop.hysteresis_px = 6.0f;
        loop.humanize_ms = 40;
        loop.lock_mouse = true;

        const ClosedLoopResult r30 = RunClosedLoop(30.0f, 0.0f, loop, 1200);
        CHECK(r30.on_target_ms >= 0);
        CHECK(r30.on_target_ms < 600);
        CHECK(r30.first_move_ms >= 0);
        CHECK(r30.first_move_ms < 250);
        CHECK(r30.final_error_px < loop.hysteresis_px);
        CHECK(r30.frames > 0);
    }

    {   // Closed loop: a large acquisition at 35% converges, not a 2 px nudge.
        cb::AimAssistTuning loop = MakeTuning();
        loop.assist_pct = 35;
        loop.deadband_px = 2.0f;
        loop.hysteresis_px = 6.0f;
        loop.humanize_ms = 40;

        const ClosedLoopResult r100 = RunClosedLoop(100.0f, 0.0f, loop, 2200);
        std::printf("closed-loop 35%% 100px: on=%d final=%.2f path=%.0f\n",
                    r100.on_target_ms, static_cast<double>(r100.final_error_px),
                    static_cast<double>(r100.camera_path_px));
        CHECK(r100.on_target_ms >= 0);
        CHECK(r100.on_target_ms < 1800);
        CHECK(r100.first_move_ms >= 0);
        CHECK(r100.first_move_ms < 250);
        CHECK(r100.final_error_px < 5.0f);
        CHECK(r100.total_dx > 100);
    }

    {   // Field case: the OBS frame is really ~30 ms old, but every shipped
        // preset assumes 100 ms. Re-targeting at video rate fed that mismatch
        // back into the planner and produced a multi-turn orbit. The host must
        // still converge and must not circle the target.
        cb::AimAssistTuning loop = MakeTuning();
        loop.latency_ms = 100;
        loop.assist_pct = 60;
        loop.humanize_ms = 40;
        loop.deadband_px = 2.0f;
        loop.hysteresis_px = 6.0f;
        loop.hold_ms = 500;

        const ClosedLoopResult over =
            RunClosedLoop(100.0f, 0.0f, loop, 3000, ObservationScale{},
                          0.0f, 0.0f, 0, 1000000, 30);
        std::printf("latency mismatch real30/assumed100: on=%d final=%.2f path=%.0f\n",
                    over.on_target_ms, static_cast<double>(over.final_error_px),
                    static_cast<double>(over.camera_path_px));
        CHECK(over.on_target_ms >= 0);
        CHECK(over.final_error_px < 5.0f);
        CHECK(over.camera_path_px < 600.0f);

        // The opposite mismatch: Chill assumes no transport delay while the
        // frame is really 100 ms old. Corrections at rest are still exact.
        loop.latency_ms = 0;
        loop.assist_pct = 12;
        loop.hold_ms = 500;

        const ClosedLoopResult under =
            RunClosedLoop(100.0f, 0.0f, loop, 3000, ObservationScale{},
                          0.0f, 0.0f, 0, 1000000, 100);
        std::printf("latency mismatch real100/assumed0:  on=%d final=%.2f path=%.0f\n",
                    under.on_target_ms, static_cast<double>(under.final_error_px),
                    static_cast<double>(under.camera_path_px));
        CHECK(under.on_target_ms >= 0);
        CHECK(under.final_error_px < 5.0f);
        CHECK(under.camera_path_px < 900.0f);
    }

    {   // Field cadence: 30 fps video and the shipped Strong/Blatant tuning,
        // with a real frame age of 30 ms against the preset's 100 ms estimate.
        // The target is static; any camera oscillation is the host policy.
        cb::AimAssistTuning strong = MakeTuning();
        strong.model_ms = 16;
        strong.latency_ms = 100;
        strong.humanize_ms = 25;
        strong.assist_pct = 60;
        strong.hold_ms = 120;
        strong.deadband_px = 1.5f;
        strong.hysteresis_px = 4.0f;
        strong.max_step = 90;
        strong.lock_mouse = false;

        for (float target : { 20.0f, 30.0f, 45.0f, 60.0f, 100.0f }) {
            const ClosedLoopResult r =
                RunClosedLoop(target, 0.0f, strong, 3000, ObservationScale{},
                              0.0f, 0.0f, 0, 1000000, 30, 33);
            std::printf("field strong 30fps target=%.0f on=%d final=%.2f path=%.0f\n",
                        static_cast<double>(target), r.on_target_ms,
                        static_cast<double>(r.final_error_px),
                        static_cast<double>(r.camera_path_px));
        }

        // Real 2PC geometry: a 320 px game crop scaled to 640x640 video.
        ObservationScale crop;
        crop.frame_w = 640;
        crop.frame_h = 640;
        crop.video_hfov = 0.0f;
        crop.game_width = 1920;
        crop.game_hfov = 103.0f;
        crop.cover_width_game_px = 320;
        crop.pixels_per_count = PixelsPerNative(crop);

        for (int frame : { 16, 33 }) {
            for (int delay : { 16, 30, 50, 70, 100, 130, 160, 200, 250 }) {
                const ClosedLoopResult r =
                    RunClosedLoop(60.0f, 0.0f, strong, 3000, crop,
                                  0.0f, 0.0f, 0, 1000000, delay, frame);
                std::printf("field crop frame=%2d delay=%3d on=%4d final=%5.2f path=%5.0f\n",
                            frame, delay, r.on_target_ms,
                            static_cast<double>(r.final_error_px),
                            static_cast<double>(r.camera_path_px));
            }
        }

        cb::AimAssistTuning blatant = strong;
        blatant.humanize_ms = 10;
        blatant.assist_pct = 100;
        blatant.hold_ms = 200;
        blatant.deadband_px = 0.5f;
        blatant.hysteresis_px = 2.0f;
        blatant.max_step = 200;

        for (float target : { 20.0f, 30.0f, 45.0f, 60.0f, 100.0f }) {
            const ClosedLoopResult r =
                RunClosedLoop(target, 0.0f, blatant, 3000, ObservationScale{},
                              0.0f, 0.0f, 0, 1000000, 30, 33);
            std::printf("field blatant 30fps target=%.0f on=%d final=%.2f path=%.0f\n",
                        static_cast<double>(target), r.on_target_ms,
                        static_cast<double>(r.final_error_px),
                        static_cast<double>(r.camera_path_px));
        }
    }

    {   // Closed loop: diagonal targets must not cause a Y runaway.
        cb::AimAssistTuning loop = MakeTuning();
        loop.assist_pct = 35;
        loop.deadband_px = 2.0f;
        loop.hysteresis_px = 6.0f;
        loop.humanize_ms = 40;

        const ClosedLoopResult diag = RunClosedLoop(100.0f, 60.0f, loop, 1800);
        CHECK(diag.on_target_ms >= 0);
        CHECK(diag.on_target_ms < 1400);
        CHECK(diag.first_move_ms >= 0);
        CHECK(diag.first_move_ms < 250);
        CHECK(diag.final_error_px < 5.0f);
        CHECK(diag.total_dy > 60);   // moved toward the lower target, not away
        CHECK(diag.max_abs_y_px < 120.0f);
    }

    {   // Every shipped preset converges on the same large target. A 100 px
        // error keeps even the 12% Chill preset above the planner's near-target
        // hold band; the removed host-side floor is not needed at this scale.
        for (int i = 0; i < cb::kAssistPresetCount; ++i) {
            cb::Config c = cb::DefaultConfig();
            cb::ApplyAssistPreset(c, cb::kAssistPresets[i]);

            cb::AimAssistTuning preset = MakeTuning();
            preset.model_ms = c.aim_model_ms;
            preset.latency_ms = c.aim_latency_ms;
            preset.humanize_ms = c.aim_humanize_ms;
            preset.assist_pct = c.aim_assist_pct;
            preset.hold_ms = c.aim_hold_ms;
            preset.deadband_px = c.aim_deadband_px;
            preset.hysteresis_px = c.aim_hysteresis_px;
            preset.max_step = c.aim_max_step;
            preset.lock_mouse = c.aim_lock_mouse;

            const ClosedLoopResult r = RunClosedLoop(100.0f, 0.0f, preset, 2500);
            std::printf("preset %-8s on=%4d first=%3d final=%6.2f fy=%6.2f maxy=%6.2f\n",
                        cb::kAssistPresets[i].name, r.on_target_ms, r.first_move_ms,
                        static_cast<double>(r.final_error_px),
                        static_cast<double>(r.final_y_px),
                        static_cast<double>(r.max_abs_y_px));
            CHECK(r.on_target_ms >= 0 || r.final_error_px <= 1.0f);
            CHECK(r.first_move_ms >= 0);
            CHECK(r.final_error_px < 8.0f);
        }
    }

    {   // The actual default: 320x320 video covering the full 1920 px, 103 deg
        // view. A 30 px error is ~9.7 deg (~482 common), not the ~1.4 deg of
        // the cropped harness above; this exercises the real planner scale.
        ObservationScale full;
        full.frame_w = 320;
        full.frame_h = 320;
        full.video_hfov = 0.0f;
        full.game_width = 1920;
        full.game_hfov = 103.0f;
        full.cover_width_game_px = 1920;
        full.pixels_per_count = PixelsPerNative(full);

        for (int i = 0; i < cb::kAssistPresetCount; ++i) {
            cb::Config c = cb::DefaultConfig();
            cb::ApplyAssistPreset(c, cb::kAssistPresets[i]);

            cb::AimAssistTuning preset = MakeTuning();
            preset.model_ms = c.aim_model_ms;
            preset.latency_ms = c.aim_latency_ms;
            preset.humanize_ms = c.aim_humanize_ms;
            preset.assist_pct = c.aim_assist_pct;
            preset.hold_ms = c.aim_hold_ms;
            preset.deadband_px = c.aim_deadband_px;
            preset.hysteresis_px = c.aim_hysteresis_px;
            preset.max_step = c.aim_max_step;
            preset.lock_mouse = c.aim_lock_mouse;

            const ClosedLoopResult r = RunClosedLoop(30.0f, 0.0f, preset, 2000, full);
            std::printf("full-frame preset %-8s on=%4d first=%3d final=%6.2f\n",
                        cb::kAssistPresets[i].name, r.on_target_ms, r.first_move_ms,
                        static_cast<double>(r.final_error_px));
            CHECK(r.on_target_ms >= 0);
            CHECK(r.first_move_ms >= 0);
            CHECK(r.first_move_ms < 250);
            CHECK(r.final_error_px < 8.0f);
        }

        cb::Config strong_cfg = cb::DefaultConfig();
        cb::ApplyAssistPreset(strong_cfg, cb::kAssistPresets[2]);
        cb::AimAssistTuning strong = MakeTuning();
        strong.model_ms = strong_cfg.aim_model_ms;
        strong.latency_ms = strong_cfg.aim_latency_ms;
        strong.humanize_ms = strong_cfg.aim_humanize_ms;
        strong.assist_pct = strong_cfg.aim_assist_pct;
        strong.hold_ms = strong_cfg.aim_hold_ms;
        strong.deadband_px = strong_cfg.aim_deadband_px;
        strong.hysteresis_px = strong_cfg.aim_hysteresis_px;
        strong.max_step = strong_cfg.aim_max_step;
        strong.lock_mouse = strong_cfg.aim_lock_mouse;

        {   // The operator's real cadence: 60 Hz frames over a 100 ms transport,
        // 1280x720 full-frame 103 degree view, Blatant preset. Absolute target
        // placement must converge without prediction or report compensation.
        ObservationScale real;
        real.frame_w = 1280;
        real.frame_h = 720;
        real.video_hfov = 0.0f;
        real.game_width = 1920;
        real.game_hfov = 103.0f;
        real.cover_width_game_px = 1920;
        real.pixels_per_count = PixelsPerNative(real);

        cb::Config blatant_cfg = cb::DefaultConfig();
        cb::ApplyAssistPreset(blatant_cfg, cb::kAssistPresets[3]);
        cb::AimAssistTuning blatant = MakeTuning();
        blatant.model_ms = blatant_cfg.aim_model_ms;
        blatant.latency_ms = blatant_cfg.aim_latency_ms;
        blatant.humanize_ms = blatant_cfg.aim_humanize_ms;
        blatant.assist_pct = blatant_cfg.aim_assist_pct;
        blatant.hold_ms = blatant_cfg.aim_hold_ms;
        blatant.deadband_px = blatant_cfg.aim_deadband_px;
        blatant.hysteresis_px = blatant_cfg.aim_hysteresis_px;
        blatant.max_step = blatant_cfg.aim_max_step;
        blatant.lock_mouse = blatant_cfg.aim_lock_mouse;

        for (float target : { 30.0f, 60.0f, 100.0f }) {
            const ClosedLoopResult r = RunClosedLoop(target, 0.0f, blatant, 2500, real);
            std::printf("60Hz/100ms blatant %.0fpx: on=%d first=%d final=%.2f fy=%.2f dx=%ld\n",
                        static_cast<double>(target), r.on_target_ms, r.first_move_ms,
                        static_cast<double>(r.final_error_px),
                        static_cast<double>(r.final_y_px), r.total_dx);
            CHECK(r.first_move_ms >= 0);
            CHECK(r.first_move_ms < 250);
            CHECK(r.on_target_ms >= 0);
            CHECK(r.final_error_px < 1.5f);
            CHECK(r.total_dx > target * 0.8f);
        }

        for (float target : { 30.0f, 100.0f }) {
            const ClosedLoopResult r = RunClosedLoop(target, 0.0f, strong, 2500, real);
            std::printf("60Hz/100ms strong %.0fpx: on=%d first=%d final=%.2f fy=%.2f dx=%ld\n",
                        static_cast<double>(target), r.on_target_ms, r.first_move_ms,
                        static_cast<double>(r.final_error_px),
                        static_cast<double>(r.final_y_px), r.total_dx);
            CHECK(r.first_move_ms >= 0);
            CHECK(r.first_move_ms < 250);
            CHECK(r.on_target_ms >= 0);
            CHECK(r.final_error_px < 4.0f);
            CHECK(r.total_dx > target * 0.8f);
        }
        }

        {   // Production starts the session on the first frame, while the
            // estimated capture time is already latency_ms before that. The
            // negative session time must not prevent the first segment.
            const ClosedLoopResult cold =
                RunClosedLoop(30.0f, 0.0f, strong, 2500, full, 0.0f, 0.0f, 0, 0);
            std::printf("cold start strong: on=%d final=%.2f dx=%ld\n",
                        cold.on_target_ms, static_cast<double>(cold.final_error_px),
                        cold.total_dx);
            CHECK(cold.on_target_ms >= 0);
            CHECK(cold.final_error_px < 8.0f);
            CHECK(cold.total_dx > 100);

            cb::AimAssistTuning cold_slow = strong;
            cold_slow.latency_ms = 300;
            const ClosedLoopResult cold300 =
                RunClosedLoop(30.0f, 0.0f, cold_slow, 2500, full, 0.0f, 0.0f, 0, 0);
            std::printf("cold start latency 300: on=%d final=%.2f dx=%ld\n",
                        cold300.on_target_ms, static_cast<double>(cold300.final_error_px),
                        cold300.total_dx);
            CHECK(cold300.on_target_ms >= 0);
            CHECK(cold300.final_error_px < 8.0f);
        }

        const float targets[][2] = { { 60.0f, 0.0f }, { 75.0f, 0.0f },
                                     { 60.0f, 45.0f } };
        for (int i = 0; i < 3; ++i) {
            const ClosedLoopResult r =
                RunClosedLoop(targets[i][0], targets[i][1], strong, 2500, full);
            std::printf("full-frame strong target %.0f,%.0f: on=%d final=%.2f dx=%ld dy=%ld\n",
                        static_cast<double>(targets[i][0]),
                        static_cast<double>(targets[i][1]), r.on_target_ms,
                        static_cast<double>(r.final_error_px), r.total_dx, r.total_dy);
        }

        // A target strafing across the FOV, the common in-game case.
        const float velocities[] = { 0.02f, 0.05f };
        for (float vx : velocities) {
            const ClosedLoopResult r =
                RunClosedLoop(10.0f, 0.0f, strong, 1500, full, vx, 0.0f);
            std::printf("full-frame strong moving vx=%.2f: on=%d final=%.2f dx=%ld\n",
                        static_cast<double>(vx), r.on_target_ms,
                        static_cast<double>(r.final_error_px), r.total_dx);
        }

        {   // The UI allows 300 ms; the host and the planner staleness window
            // must both accept it.
            cb::AimAssistTuning slow = strong;
            slow.latency_ms = 300;
            const ClosedLoopResult r = RunClosedLoop(30.0f, 0.0f, slow, 2500, full);
            std::printf("latency 300: on=%d final=%.2f\n", r.on_target_ms,
                        static_cast<double>(r.final_error_px));
            CHECK(r.on_target_ms >= 0);
            CHECK(r.final_error_px < 8.0f);
        }

        {   // max_step is a legacy config value: rendered reports are executed
            // 1:1. A value of 1 must not turn a 75 px acquisition into a crawl.
            cb::AimAssistTuning no_clamp = strong;
            no_clamp.max_step = 1;
            const ClosedLoopResult r = RunClosedLoop(75.0f, 0.0f, no_clamp, 2500, full);
            std::printf("max_step=1 legacy: on=%d final=%.2f dx=%ld\n", r.on_target_ms,
                        static_cast<double>(r.final_error_px), r.total_dx);
            CHECK(r.on_target_ms >= 0);
            CHECK(r.final_error_px < 8.0f);
            CHECK(r.total_dx > 100);
        }

        for (int drop_every : { 20, 10, 5 }) {
            const ClosedLoopResult rd =
                RunClosedLoop(75.0f, 0.0f, strong, 2500, full, 0.0f, 0.0f, drop_every);
            std::printf("drop 1/%d: on=%d final=%.2f dx=%ld dropped=%d\n", drop_every,
                        rd.on_target_ms, static_cast<double>(rd.final_error_px),
                        rd.total_dx, rd.dropped_reports);
        }
    }

    {   // Operator sensitivity 0.30 with real 2PC crop geometry: the old
        // host re-targeted in flight and swung left/right around the target.
        // The settled, damped correction policy must converge and hold with
        // bounded camera travel at real transport delays up to 250 ms.
        ObservationScale crop;
        crop.frame_w = 640;
        crop.frame_h = 640;
        crop.video_hfov = 0.0f;
        crop.game_width = 1920;
        crop.game_hfov = 103.0f;
        crop.cover_width_game_px = 320;
        crop.pixels_per_count = PixelsPerNative(crop, 0.30f);

        cb::AimAssistTuning s03 = MakeTuning();
        s03.model_ms = 16;
        s03.latency_ms = 100;
        s03.humanize_ms = 25;
        s03.assist_pct = 60;
        s03.hold_ms = 500;
        s03.deadband_px = 1.5f;
        s03.hysteresis_px = 4.0f;
        s03.max_step = 90;
        s03.sens = 0.30f;
        s03.lock_mouse = false;

        for (int delay : { 100, 200, 250 }) {
            const int run_ms = delay >= 200 ? 5000 : 3000;
            const ClosedLoopResult r = RunClosedLoop(
                60.0f, 0.0f, s03, run_ms, crop, 0.0f, 0.0f, 0, 1000000, delay, 33);
            std::printf("sens0.30 strong 30fps delay=%3d: on=%4d final=%5.2f path=%5.0f\n",
                        delay, r.on_target_ms, static_cast<double>(r.final_error_px),
                        static_cast<double>(r.camera_path_px));
            CHECK(r.first_move_ms >= 0);
            CHECK(r.on_target_ms >= 0);
            CHECK(r.final_error_px < 4.0f);
            CHECK(r.camera_path_px < 350.0f);
        }
        const ClosedLoopResult big = RunClosedLoop(
            100.0f, 0.0f, s03, 5000, crop, 0.0f, 0.0f, 0, 1000000, 200, 33);
        std::printf("sens0.30 strong 30fps delay=200 target=100: on=%4d final=%5.2f path=%5.0f\n",
                    big.on_target_ms, static_cast<double>(big.final_error_px),
                    static_cast<double>(big.camera_path_px));
        CHECK(big.first_move_ms >= 0);
        CHECK(big.on_target_ms >= 0);
        CHECK(big.final_error_px < 4.0f);
        CHECK(big.camera_path_px < 400.0f);
    }

    {   // Latency widens the settle window: with latency 100 the residual must
        // stay fixed for latency+margin (100+150=250 ms) before hand-over can arm.
        cb::AimAssist lat_assist;
        std::string lat_error;
        CHECK(lat_assist.Init(kDll, "definitely_missing.profile", 16, &lat_error));
        cb::AimAssistTuning lat = MakeTuning();
        lat.latency_ms = 100;
        lat.assist_pct = 60;
        lat.humanize_ms = 25;
        lat.deadband_px = 1.5f;
        lat.hysteresis_px = 4.0f;
        lat.hold_ms = 2000;
        const cb::AimPushFn sink = [](std::int64_t, int, int) {};

        const std::int64_t l0 = t0 + 12000;
        const std::int64_t on_ms = l0 + 1400;
        lat_assist.Observe(MakeObservation(l0, 100.0f, 0.0f), l0, true, lat);
        PumpEveryMs(lat_assist, l0, on_ms, lat);

        std::int64_t hand_ms = 0;
        for (std::int64_t t = on_ms; t <= on_ms + 1000; ++t) {
            if ((t - on_ms) % 16 == 0)
                lat_assist.Observe(MakeObservation(t, 1.0f, 0.0f), t, true, lat);
            lat_assist.Tick(t, true, lat);
            lat_assist.Pump(t, 0, lat, sink);
            if (lat_assist.Handover()) {
                hand_ms = t;
                break;
            }
        }
        std::printf("latency settle window: hand=%lld after_on=%lld\n",
                    static_cast<long long>(hand_ms), static_cast<long long>(hand_ms - on_ms));
        CHECK(hand_ms > 0);
        CHECK(hand_ms - on_ms >= 250);
        CHECK(lat_assist.DeadbandActive());
        CHECK(!lat_assist.Pursuing());

        lat_assist.End(on_ms + 1000);
        lat_assist.Shutdown();
    }

    {   // Hand-over does not reset the controller to preset first-flick gain.
        // After settling on the 50% preset endpoint, an 8 px residual must be
        // corrected with the full settled correction, not the first-flick gain.
        cb::AimAssist gain_assist;
        std::string gain_error;
        CHECK(gain_assist.Init(kDll, "definitely_missing.profile", 16, &gain_error));
        cb::AimAssistTuning g = MakeTuning();
        g.assist_pct = 50;
        g.humanize_ms = 25;
        g.deadband_px = 1.5f;
        g.hysteresis_px = 4.0f;
        g.hold_ms = 2000;
        const cb::AimPushFn sink = [](std::int64_t, int, int) {};

        const std::int64_t g0 = t0 + 14000;
        const std::int64_t on_ms = g0 + 1400;
        gain_assist.Observe(MakeObservation(g0, 100.0f, 0.0f), g0, true, g);
        const float first_x = gain_assist.LastTargetX();
        CHECK(first_x > 0.0f);
        PumpEveryMs(gain_assist, g0, on_ms, g);

        const std::int64_t hand_ms =
            DriveUntilHandover(gain_assist, on_ms, 1.0f, 0.0f, g, 16, 1000);
        CHECK(hand_ms > 0);
        for (std::int64_t t = hand_ms + 1; t <= hand_ms + 120; ++t) {
            if ((t - on_ms) % 16 == 0)
                gain_assist.Observe(MakeObservation(t, 1.0f, 0.0f), t, true, g);
            gain_assist.Tick(t, true, g);
            gain_assist.Pump(t, 0, g, sink);
        }
        CHECK(!gain_assist.Handover());
        CHECK(gain_assist.DeadbandActive());

        const std::int64_t leave = hand_ms + 130;
        float moved_target = first_x;
        std::int64_t moved_ms = 0;
        for (std::int64_t t = leave; t <= leave + 600; ++t) {
            if ((t - leave) % 16 == 0)
                gain_assist.Observe(MakeObservation(t, 8.0f, 0.0f), t, true, g);
            gain_assist.Tick(t, true, g);
            gain_assist.Pump(t, 0, g, sink);
            if (moved_ms == 0 && std::fabs(gain_assist.LastTargetX() - first_x) > 1e-3f) {
                moved_ms = t;
                moved_target = gain_assist.LastTargetX();
            }
        }
        float err_x = 0.0f;
        float err_y = 0.0f;
        CHECK(gain_assist.PixelToCommon(MakeObservation(0, 8.0f, 0.0f), 8.0f, 0.0f,
                                        &err_x, &err_y));
        const float expected_full = first_x + err_x;
        const float wrong_50 = first_x + 0.50f * err_x;
        std::printf("handover gain: first=%.2f new=%.2f expected=%.2f wrong50=%.2f\n",
                    static_cast<double>(first_x), static_cast<double>(moved_target),
                    static_cast<double>(expected_full), static_cast<double>(wrong_50));
        CHECK(moved_ms > 0);
        // Full correction gain: delta should be ~err_x (100%), not ~0.5*err_x.
        // Allow small anchor drift from planner hold micro-motion.
        const float delta = moved_target - first_x;
        CHECK(std::fabs(delta - err_x) < 2.0f);
        CHECK(std::fabs(delta - 0.50f * err_x) > 5.0f);

        gain_assist.End(leave + 600);
        gain_assist.Shutdown();
    }
}
