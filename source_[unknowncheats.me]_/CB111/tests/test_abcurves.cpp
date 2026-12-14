#include "../abcurves_lib.hpp"
#include "../abcurves_session.hpp"

#include <cmath>
#include <cstdio>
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
    CHECK(!session.Active());

    // A relative observation produces a committed 16 ms segment.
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
        for (std::uint32_t i = 1; i < count; ++i)
            CHECK(samples[i].timestamp_us > samples[i - 1].timestamp_us);
    }

    // The embedded Renderer converts common-count samples to native reports.
    int sum_x = 0;
    int sum_y = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        int dx = 0;
        int dy = 0;
        CHECK(session.RenderStep(samples[i].displacement.x, samples[i].displacement.y, 1.0f,
                                 &dx, &dy));
        sum_x += dx;
        sum_y += dy;
    }
    CHECK(sum_x > 0);
    CHECK(sum_y < 0);   // ABCurves Y up: a negative error plans upward motion

    // Later frames arrive while a segment is already committed, so their wall
    // timestamps are behind the controller's virtual clock. They must be
    // re-based to the planner clock instead of being rejected as stale, and
    // consecutive frames in one window must remain ordered.
    CHECK(session.PlannerTimeUs() == metadata.end_timestamp_us);
    const std::int64_t after_first = metadata.end_timestamp_us;
    CHECK(session.Submit(50.0f, 0.0f, 0, 0));
    CHECK(session.Submit(60.0f, 0.0f, 0, 0));
    CHECK(session.NextSegment(&samples, &count, &metadata));
    CHECK(count >= 1);
    CHECK(metadata.start_timestamp_us >= after_first);

    // A wall clock far ahead of the planner must not leave the observation
    // pending for that whole gap. Idle segments advance the planner clock;
    // the next frame then applies to the very next segment.
    CHECK(session.SubmitUnavailable(5000000, 5000000));
    for (int i = 0; i < 4; ++i) {
        CHECK(session.NextSegment(&samples, &count, &metadata));
        CHECK(count == 1);
        CHECK(samples[0].displacement.x == 0.0);
        CHECK(samples[0].displacement.y == 0.0);
    }
    CHECK(session.Submit(50.0f, 0.0f, 5000000, 5000000));
    double moved = 0.0;
    for (int i = 0; i < 4; ++i) {
        CHECK(session.NextSegment(&samples, &count, &metadata));
        for (std::uint32_t s = 0; s < count; ++s)
            moved += std::fabs(samples[s].displacement.x) +
                     std::fabs(samples[s].displacement.y);
    }
    CHECK(moved > 0.0);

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
