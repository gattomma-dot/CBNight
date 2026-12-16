#include "../abcurves_lib.hpp"
#include "../abcurves_session.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

#include "test_util.hpp"

namespace {

const char* kDll = "..\\third_party\\abcurves_lib\\abcurves.dll";

bool Finite(double value) {
    return std::isfinite(value);
}

void WriteProfile(const char* path, int seed) {
    std::ofstream file(path, std::ios::binary);
    file.write("CBP1", 4);
    const unsigned char header[4] = { 1, 0, 0, 1 };   // version 1, count 256
    file.write(reinterpret_cast<const char*>(header), 4);
    for (int i = 0; i < 256; ++i) {
        const int value = (i % 7 == 0) ? 2 : 1;
        const unsigned char pair[4] = {
            static_cast<unsigned char>((value + seed) & 0xff), 0,
            static_cast<unsigned char>((seed - value) & 0xff), 0
        };
        file.write(reinterpret_cast<const char*>(pair), 4);
    }
}

} // namespace

void RunAbcurvesTests() {
    cb::AbcurvesLib lib;
    std::string error;
    CHECK(lib.Load(kDll, &error));
    CHECK(lib.Ready());
    CHECK(lib.Version().find("ABCurves") != std::string::npos);
    CHECK(lib.Version().find("1.5") != std::string::npos);

    cb::AbcurvesSession session;
    CHECK(session.Init(&lib, "definitely_missing.profile", 16, &error));
    CHECK(session.Ready());
    CHECK(session.ModelMs() == 16);
    CHECK(session.ProfileIsEmbedded());
    CHECK(session.ProfileStatus().find("embedded") != std::string::npos);
    CHECK(session.Prewarmed());
    CHECK(!session.Active());

    // A relative observation starts a real session. The native planner may
    // hold for the first few commitments while it builds target history, so
    // drive the session clock forward and resubmit the residual error exactly
    // as the engine does.
    CHECK(session.Begin(2026, &error));
    CHECK(session.Active());
    CHECK(session.Submit(120.0f, -7.0f, 0, 0));

        const abc_sample* samples = nullptr;
        std::uint32_t count = 0;
        abc_segment_metadata metadata{};
        CHECK(session.NextSegment(&samples, &count, &metadata));
        CHECK(count >= 1 && count <= 32);
        CHECK(samples != nullptr);
        CHECK(metadata.variant_ms == 16 || metadata.variant_ms == 0);
        CHECK(metadata.sample_count == count);
        if (count > 0 && samples) {
            CHECK(samples[0].timestamp_us > 0);
            CHECK(Finite(samples[0].displacement.x));
            CHECK(Finite(samples[0].displacement.y));
            CHECK(Finite(samples[0].position.x));
            CHECK(Finite(samples[0].position.y));
            for (std::uint32_t i = 1; i < count; ++i)
                CHECK(samples[i].timestamp_us > samples[i - 1].timestamp_us);
        }

        float origin_x = -1.0f;
        float origin_y = -1.0f;
        CHECK(session.PositionAt(0, &origin_x, &origin_y));
        CHECK(std::fabs(origin_x) < 1e-9f && std::fabs(origin_y) < 1e-9f);
        float start_x = 0.0f;
        float start_y = 0.0f;
        CHECK(session.PositionAt(metadata.start_timestamp_us, &start_x, &start_y));
        CHECK(std::fabs(start_x - static_cast<float>(metadata.initial_position.x)) < 1e-3f);
        float end_x = 0.0f;
        float end_y = 0.0f;
        CHECK(session.PositionAt(metadata.end_timestamp_us, &end_x, &end_y));
        CHECK(std::fabs(end_x - static_cast<float>(metadata.final_position.x)) < 1e-3f);
        const abc_report* reports = nullptr;
        std::uint32_t report_count = 0;
        CHECK(session.RenderSegment(samples, count, metadata, &reports, &report_count));
        CHECK(reports != nullptr);
        CHECK(report_count == count);
        if (reports)
            CHECK(Finite(static_cast<double>(reports[0].dx) +
                         static_cast<double>(reports[0].dy)));

    // Planner Only conversion and the embedded Renderer must both produce
    // finite movement once the planner starts. Simulate the camera in common
    // counts so the closed loop converges instead of repeating the same error.
    double moved_x = 0.0;
    double moved_y = 0.0;
    int total_native = 0;
    std::int64_t session_us = metadata.end_timestamp_us;
    for (int step = 0; step < 20; ++step) {
        CHECK(session.Submit(static_cast<float>(120.0 - moved_x),
                             static_cast<float>(-7.0 - moved_y), session_us, session_us));
        CHECK(session.NextSegment(&samples, &count, &metadata));
        CHECK(count >= 1);
        // We execute displacement directly. The SDK defines it as the delta
        // from the previous sample (or metadata.initial_position for the first
        // sample), so prove the two representations agree instead of assuming.
        abc_vec2 prior = metadata.initial_position;
        for (std::uint32_t i = 0; i < count; ++i) {
            CHECK(std::fabs(samples[i].displacement.x - (samples[i].position.x - prior.x)) <
                  1e-6);
            CHECK(std::fabs(samples[i].displacement.y - (samples[i].position.y - prior.y)) <
                  1e-6);
            prior = samples[i].position;
            moved_x += samples[i].displacement.x;
            moved_y += samples[i].displacement.y;
        }
        // One official call renders the whole committed segment from its start
        // anchor. Reports must line up one-to-one with the returned samples.
        CHECK(session.RenderSegment(samples, count, metadata, &reports, &report_count));
        CHECK(report_count == count);
        if (reports) {
            for (std::uint32_t i = 0; i < report_count; ++i)
                total_native += std::abs(reports[i].dx) + std::abs(reports[i].dy);
        }
        session_us = metadata.end_timestamp_us;
    }
    CHECK(total_native > 0);
    CHECK(moved_x > 100.0);
    CHECK(moved_y < -4.0);

    // Relative origins: a receipt at the current boundary is accepted, an
    // older receipt before the last returned segment's start is rejected.
    CHECK(session.PlannerTimeUs() == session_us);
    const std::int64_t last_start = metadata.start_timestamp_us;
    CHECK(session.Submit(10.0f, 0.0f, session_us, session_us));
    if (last_start > 0)
        CHECK(!session.Submit(10.0f, 0.0f, last_start - 1000, last_start - 1000));

    // A future receipt is valid and waits for numerical time to reach it.
    CHECK(session.Submit(10.0f, 0.0f, session_us + 40000, session_us + 40000));
    for (int i = 0; i < 4; ++i) CHECK(session.NextSegment(&samples, &count, &metadata));

    // Explicit loss produces idle zero-displacement commitments.
    const std::int64_t lost_us = metadata.end_timestamp_us;
    CHECK(session.SubmitUnavailable(lost_us, lost_us));
    for (int i = 0; i < 4; ++i) {
        CHECK(session.NextSegment(&samples, &count, &metadata));
        CHECK(count >= 1);
        for (std::uint32_t s = 0; s < count; ++s) {
            CHECK(samples[s].displacement.x == 0.0);
            CHECK(samples[s].displacement.y == 0.0);
        }
    }

    // Reacquire after the loss; the session is not reset.
    const std::int64_t reacquired_us = metadata.end_timestamp_us;
    CHECK(session.Submit(20.0f, 0.0f, reacquired_us, reacquired_us));
    CHECK(session.NextSegment(&samples, &count, &metadata));
    CHECK(count >= 1);

    {   // Absolute targets: the planner's own sample positions are the frame the
        // observation must be placed in. This is the path the engine uses for a
        // delayed 2PC capture; a relative receipt would resolve the stale error
        // at the receipt-time position and make a static target run away.
        cb::AbcurvesSession absolute;
        CHECK(absolute.Init(&lib, "definitely_missing.profile", 16, &error));
        CHECK(absolute.Prewarmed());
        CHECK(absolute.Begin(7, &error, 350000));
        CHECK(absolute.SubmitAbsolute(40.0f, 6.0f, 0, 0));
        std::int64_t absolute_us = 0;
        double target_x = 0.0;
        for (int step = 0; step < 16; ++step) {
            const abc_sample* abs_samples = nullptr;
            std::uint32_t abs_count = 0;
            abc_segment_metadata abs_meta{};
            CHECK(absolute.NextSegment(&abs_samples, &abs_count, &abs_meta));
            CHECK(abs_count >= 1);
            CHECK(absolute.RenderSegment(abs_samples, abs_count, abs_meta, &reports,
                                         &report_count));
            CHECK(report_count == abs_count);
            // The absolute target is the position at capture plus the measured
            // error; keep resubmitting the same true target in absolute space.
            CHECK(absolute.SubmitAbsolute(40.0f, 6.0f, abs_meta.end_timestamp_us,
                                          abs_meta.end_timestamp_us));
            absolute_us = abs_meta.end_timestamp_us;
            target_x = abs_meta.final_position.x;
        }
        CHECK(target_x > 8.0);
        float at_end = 0.0f;
        float at_end_y = 0.0f;
        CHECK(absolute.PositionAt(absolute_us, &at_end, &at_end_y));
        CHECK(std::fabs(at_end - static_cast<float>(target_x)) < 1e-3f);
        float at_mid = 0.0f;
        float at_mid_y = 0.0f;
        CHECK(absolute.PositionAt(absolute_us / 2, &at_mid, &at_mid_y));
        CHECK(at_mid >= 0.0f && at_mid <= at_end);
        absolute.End();
        CHECK(!absolute.Active());
        CHECK(absolute.Prewarmed());
        absolute.Shutdown();
        CHECK(!absolute.Prewarmed());
    }

    {   // Frames captured before session zero all clamp to the boundary. They
        // must still be distinct observations, and a later successful submit
        // must clear the sticky rejection text in the status line.
        cb::AbcurvesSession timing;
        CHECK(timing.Init(&lib, "definitely_missing.profile", 16, &error));
        CHECK(timing.Begin(7, &error, 350000));
        CHECK(timing.SubmitAbsolute(10.0f, 0.0f, 0, 0));
        CHECK(timing.SubmitAbsolute(20.0f, 0.0f, 0, 16));
        CHECK(timing.SubmitAbsolute(30.0f, 0.0f, 0, 32));
        cb::AbcurvesSession::Diagnostics accepted = timing.GetDiagnostics();
        CHECK(accepted.accepted == 3);
        CHECK(accepted.rejected == 0);
        CHECK(accepted.duplicates == 0);

        const abc_sample* timing_samples = nullptr;
        std::uint32_t timing_count = 0;
        abc_segment_metadata timing_meta{};
        CHECK(timing.NextSegment(&timing_samples, &timing_count, &timing_meta));
        CHECK(timing_count >= 1);
        CHECK(!timing.SubmitAbsolute(10.0f, 0.0f, 0, 0));   // before committed time
        CHECK(timing.Status().find("rejected") != std::string::npos);
        CHECK(timing.SubmitAbsolute(10.0f, 0.0f, timing_meta.end_timestamp_us,
                                    timing_meta.end_timestamp_us));
        CHECK(timing.Status().find("rejected") == std::string::npos);
        timing.End();
    }

    // A model change is rejected while the controller is attached.
    CHECK(!session.EnsureModel(32, &error));
    session.End();
    CHECK(!session.Active());
    CHECK(session.EnsureModel(32, &error));
    CHECK(session.ModelMs() == 32);
    CHECK(session.EnsureModel(8, &error));
    CHECK(session.ModelMs() == 8);
    CHECK(session.EnsureModel(16, &error));
    CHECK(session.ModelMs() == 16);

    {   // Capture is estimated from receipt minus the latency slider, so it can
        // step backward when that slider changes. Receipt order is the truthful
        // clock; CALLER must accept the older capture instead of rejecting it.
        cb::AbcurvesSession timing;
        CHECK(timing.Init(&lib, "definitely_missing.profile", 16, &error));
        CHECK(timing.Begin(7, &error, 350000));
        CHECK(timing.Submit(10.0f, 0.0f, 100000, 100000));
        CHECK(timing.Submit(9.0f, 0.0f, 50000, 120000));
        CHECK(timing.Submit(10.0f, 0.0f, 0, 300000));   // 300 ms is legal here
        timing.End();

        // The ABCurves default is 250 ms; without the engine's per-tuning
        // raise, a 300 ms observation must be rejected rather than silently
        // mixed with fresh camera movement.
        CHECK(timing.Init(&lib, "definitely_missing.profile", 16, &error));
        CHECK(timing.Begin(7, &error));
        CHECK(!timing.Submit(10.0f, 0.0f, 0, 300000));
        timing.End();
    }

    {   // Valid CBP1 profile is used instead of the embedded sample.
        WriteProfile("test_good.profile", 1);
        cb::AbcurvesSession custom;
        CHECK(custom.Init(&lib, "test_good.profile", 16, &error));
        CHECK(custom.Ready());
        CHECK(!custom.ProfileIsEmbedded());
        CHECK(custom.ProfileStatus().find("test_good.profile") != std::string::npos);
        std::remove("test_good.profile");
    }

    {   // Malformed profile falls back to the embedded 256-report sample.
        std::ofstream bad("test_bad.profile", std::ios::binary);
        bad.write("NOPE", 4);
        bad.close();
        cb::AbcurvesSession fallback;
        CHECK(fallback.Init(&lib, "test_bad.profile", 16, &error));
        CHECK(fallback.Ready());
        CHECK(fallback.ProfileIsEmbedded());
        CHECK(fallback.ProfileStatus().find("embedded") != std::string::npos);
        std::remove("test_bad.profile");
    }

    {   // Missing DLL must fail with a readable error, not crash.
        cb::AbcurvesLib missing;
        CHECK(!missing.Load("definitely_missing_abcurves.dll", &error));
        CHECK(!missing.Ready());
        CHECK(!error.empty());
    }

    session.Shutdown();
    lib.Unload();
}
