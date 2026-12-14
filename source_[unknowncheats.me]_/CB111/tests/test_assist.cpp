#include "../aim_assist.hpp"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "test_util.hpp"

namespace {

const char* kDll = "..\\third_party\\abcurves_lib\\abcurves.dll";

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

} // namespace

void RunAssistTests() {
    cb::AimAssist assist;
    std::string error;
    CHECK(assist.Init(kDll, "definitely_missing.profile", 16, &error));
    CHECK(assist.Ready());
    CHECK(assist.ModelMs() == 16);
    CHECK(assist.ProfileIsEmbedded());
    CHECK(!assist.Engaged());

    const std::int64_t t0 = 100000;
    cb::AimAssistTuning tuning = MakeTuning();

    {   // A right-side target produces rightward native reports.
        assist.Observe(MakeObservation(t0, 100.0f, 0.0f), t0, true, tuning);
        CHECK(assist.Engaged());
        CHECK(assist.AssistActive());
        CHECK(assist.LockWanted());
        CHECK(assist.Weight() > 0.99f);

        std::vector<cb::AimPush> pushes;
        for (int i = 0; i < 4; ++i) {
            assist.Pump(t0 + i * 16, 0, tuning, [&](std::int64_t due_ms, int dx, int dy) {
                pushes.push_back(cb::AimPush{ due_ms, dx, dy });
            });
        }
        CHECK(!pushes.empty());
        CHECK(pushes.size() <= 128);
        CHECK(SumX(pushes) > 8);
        for (std::size_t i = 1; i < pushes.size(); ++i)
            CHECK(pushes[i].due_ms >= pushes[i - 1].due_ms);

        assist.Tick(t0 + 50, true, tuning);
        CHECK(assist.Engaged());
        CHECK(!assist.AssistActive());
        CHECK(!assist.LockWanted());

        std::vector<cb::AimPush> late;
        assist.Pump(t0 + 50, 0, tuning, [&](std::int64_t due_ms, int dx, int dy) {
            late.push_back(cb::AimPush{ due_ms, dx, dy });
        });
        CHECK(late.empty());

        // A target that stays visible after the hand-over keeps the engagement
        // alive but must not start a second fade or produce more reports.
        assist.Observe(MakeObservation(t0 + 60, 50.0f, 0.0f), t0 + 60, true, tuning);
        CHECK(assist.Engaged());
        CHECK(!assist.AssistActive());
        CHECK(!assist.LockWanted());
        std::vector<cb::AimPush> after;
        assist.Pump(t0 + 60, 0, tuning, [&](std::int64_t due_ms, int dx, int dy) {
            after.push_back(cb::AimPush{ due_ms, dx, dy });
        });
        CHECK(after.empty());
        assist.Tick(t0 + 120, true, tuning);
        CHECK(assist.Engaged());
        assist.Tick(t0 + 150, true, tuning);
        CHECK(!assist.Engaged());
    }

    {   // A downward target stays downward after the Y-up -> Y-down flip.
        assist.Observe(MakeObservation(t0 + 100, 0.0f, 100.0f), t0 + 100, true, tuning);
        CHECK(assist.Engaged());
        std::vector<cb::AimPush> pushes;
        for (int i = 0; i < 4; ++i) {
            assist.Pump(t0 + 100 + i * 16, 0, tuning, [&](std::int64_t due_ms, int dx, int dy) {
                pushes.push_back(cb::AimPush{ due_ms, dx, dy });
            });
        }
        CHECK(!pushes.empty());
        CHECK(SumY(pushes) > 8);
        assist.End(t0 + 100);
    }

    {   // Deadband suppresses engagement near the crosshair; hysteresis keeps
        // the on-target state until the error leaves the outer radius.
        cb::AimAssistTuning db = MakeTuning();
        db.assist_pct = 50;
        db.humanize_ms = 100;
        db.deadband_px = 2.0f;
        db.hysteresis_px = 6.0f;

        assist.Observe(MakeObservation(t0 + 200, 1.0f, 0.0f), t0 + 200, true, db);
        CHECK(!assist.Engaged());
        CHECK(!assist.DeadbandActive());
        std::vector<cb::AimPush> inside;
        assist.Pump(t0 + 200, 0, db, [&](std::int64_t due_ms, int dx, int dy) {
            inside.push_back(cb::AimPush{ due_ms, dx, dy });
        });
        CHECK(inside.empty());

        assist.Observe(MakeObservation(t0 + 216, 16.0f, 0.0f), t0 + 216, true, db);
        CHECK(assist.Engaged());
        CHECK(!assist.DeadbandActive());
        std::vector<cb::AimPush> outside;
        for (int i = 0; i < 6; ++i) {
            assist.Pump(t0 + 216 + i * 16, 0, db, [&](std::int64_t due_ms, int dx, int dy) {
                outside.push_back(cb::AimPush{ due_ms, dx, dy });
            });
        }
        CHECK(!outside.empty());
        CHECK(SumX(outside) > 0);

        assist.Observe(MakeObservation(t0 + 280, 1.0f, 0.0f), t0 + 280, true, db);
        CHECK(assist.DeadbandActive());
        assist.Observe(MakeObservation(t0 + 290, 3.0f, 0.0f), t0 + 290, true, db);
        CHECK(assist.DeadbandActive());
        assist.Observe(MakeObservation(t0 + 300, 10.0f, 0.0f), t0 + 300, true, db);
        CHECK(!assist.DeadbandActive());
        assist.End(t0 + 300);
    }

    {   // Latency compensation predicts a moving target.
        cb::AimAssistTuning moving = MakeTuning();
        moving.latency_ms = 100;
        moving.assist_pct = 50;
        moving.humanize_ms = 100;
        assist.Observe(MakeObservation(t0 + 300, 0.0f, 0.0f), t0 + 300, true, moving);
        CHECK(assist.Engaged());
        assist.Observe(MakeObservation(t0 + 310, 10.0f, 0.0f), t0 + 310, true, moving);
        CHECK(assist.LastErrorX() > 20.0f);
        assist.End(t0 + 310);
    }

    {   // Camera movement from our own reports must not look like target
        // velocity, or the latency predictor would reverse direction.
        cb::AimAssistTuning cam = MakeTuning();
        cam.latency_ms = 100;
        cam.assist_pct = 100;
        cam.humanize_ms = 250;
        assist.Observe(MakeObservation(t0 + 850, 100.0f, 0.0f), t0 + 850, true, cam);
        CHECK(assist.Engaged());
        std::vector<cb::AimPush> pushes;
        assist.Pump(t0 + 850, 0, cam, [&](std::int64_t due_ms, int dx, int dy) {
            pushes.push_back(cb::AimPush{ due_ms, dx, dy });
        });
        CHECK(!pushes.empty());
        const int moved = SumX(pushes);
        const float degrees_per_pixel = 30.0f / 640.0f;
        const float pixels_per_count = 1.0f / (degrees_per_pixel / (0.07f * 0.40f));
        const float e1 = 100.0f - static_cast<float>(moved) * pixels_per_count;
        assist.Observe(MakeObservation(t0 + 866, e1, 0.0f), t0 + 866, true, cam);
        CHECK(std::fabs(assist.LastErrorX() - e1) < 5.0f);
        assist.End(t0 + 866);
    }

    {   // Assist at 0% never engages or locks.
        cb::AimAssistTuning off = MakeTuning();
        off.assist_pct = 0;
        assist.Observe(MakeObservation(t0 + 400, 100.0f, 0.0f), t0 + 400, true, off);
        CHECK(!assist.Engaged());
        CHECK(!assist.LockWanted());
    }

    {   // Lock can be disabled while the planner still assists.
        cb::AimAssistTuning no_lock = MakeTuning();
        no_lock.lock_mouse = false;
        assist.Observe(MakeObservation(t0 + 500, 100.0f, 0.0f), t0 + 500, true, no_lock);
        CHECK(assist.Engaged());
        CHECK(assist.AssistActive());
        CHECK(!assist.LockWanted());
        assist.End(t0 + 500);
    }

    {   // Target loss keeps the engagement for hold_ms, then releases it.
        assist.Observe(MakeObservation(t0 + 600, 100.0f, 0.0f), t0 + 600, true, tuning);
        CHECK(assist.Engaged());
        cb::AimObservation loss = MakeObservation(t0 + 616, 0.0f, 0.0f);
        loss.found = false;
        assist.Observe(loss, t0 + 616, true, tuning);
        CHECK(assist.Engaged());
        assist.Tick(t0 + 650, true, tuning);
        CHECK(assist.Engaged());
        assist.Tick(t0 + 681, true, tuning);
        CHECK(!assist.Engaged());
    }

    {   // Releasing the bind ends immediately, regardless of the hold timer.
        assist.Observe(MakeObservation(t0 + 700, 100.0f, 0.0f), t0 + 700, true, tuning);
        CHECK(assist.Engaged());
        assist.Tick(t0 + 701, false, tuning);
        CHECK(!assist.Engaged());
    }

    {   // Model changes are deferred while engaged.
        assist.Observe(MakeObservation(t0 + 800, 100.0f, 0.0f), t0 + 800, true, tuning);
        CHECK(assist.Engaged());
        CHECK(!assist.EnsureModel(32, &error));
        CHECK(assist.ModelMs() == 16);
        assist.End(t0 + 800);
        CHECK(assist.EnsureModel(32, &error));
        CHECK(assist.ModelMs() == 32);
        CHECK(assist.EnsureModel(16, &error));
    }

    assist.Shutdown();
    CHECK(!assist.Ready());
}
