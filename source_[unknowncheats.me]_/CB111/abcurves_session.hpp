#pragma once
#include <array>
#include <cstdint>
#include <string>

#include "abcurves.h"

namespace cb {

class AbcurvesLib;

// One native ABCurves planning session plus the shared Renderer. The model and
// Renderer are loaded once; a planner/controller pair is created for each
// engagement so numerical time and relative origins always start at zero.
//
// Not thread-safe: the engine loop owns this object.
class AbcurvesSession {
public:
    AbcurvesSession() = default;
    ~AbcurvesSession();

    AbcurvesSession(const AbcurvesSession&) = delete;
    AbcurvesSession& operator=(const AbcurvesSession&) = delete;

    bool Init(AbcurvesLib* lib, const char* profile_path, int model_ms, std::string* error);
    void Shutdown();

    bool Ready() const { return model_ != 0 && renderer_ != 0; }
    bool Active() const { return planner_ != 0 && controller_ != 0; }
    int ModelMs() const { return model_ms_; }

    // Model changes are permitted only while no engagement is active.
    bool EnsureModel(int model_ms, std::string* error);

    // Starts a fresh planner/controller session. The Renderer is reset with the
    // same seed; its profile stays configured.
    bool Begin(std::uint64_t seed, std::string* error);
    void End();

    // Relative target error in ABCurves common angular counts, X right Y up.
    // The controller advances its own virtual clock when segments are pulled,
    // so observations are re-based onto that clock. Wall timestamps are kept
    // for the host's latency model but cannot be passed through: a frame that
    // arrives while one segment is already committed would be rejected as
    // stale, and a wall time ahead of the planner would leave the observation
    // pending for that whole gap.
    bool Submit(float common_x, float common_y, std::int64_t capture_us,
                std::int64_t receipt_us);
    bool SubmitUnavailable(std::int64_t capture_us, std::int64_t receipt_us);

    // Latest planner timestamp reached by NextSegment, in microseconds.
    std::int64_t PlannerTimeUs() const { return virtual_us_; }

    // Pulls one committed 1 ms trajectory. Returns false when no segment could
    // be produced; count is zero for a valid idle/empty result.
    bool NextSegment(const abc_sample** samples, std::uint32_t* count,
                     abc_segment_metadata* metadata);

    // Converts one 1 ms common-count displacement into native hardware counts,
    // applying the assist weight and the configured Renderer profile. Output is
    // X right Y up. Falls back to deterministic rounding if the Renderer fails.
    bool RenderStep(float common_dx, float common_dy, float weight, int* dx, int* dy);

    void SetRadiansPerNativeCount(double gain) { radians_per_native_count_ = gain; }
    double RadiansPerNativeCount() const { return radians_per_native_count_; }

    const std::string& Status() const { return status_; }
    const std::string& ProfileStatus() const { return profile_status_; }
    bool ProfileIsEmbedded() const { return profile_embedded_; }

private:
    bool LoadProfile(const char* path);
    bool CreateRenderer(std::string* error);
    void DestroySession();
    void DestroyAll();
    void SetError(const char* what, abc_status status);
    std::int64_t ObservationTimeUs();

    AbcurvesLib* lib_ = nullptr;
    abc_model_handle model_ = 0;
    abc_planner_handle planner_ = 0;
    abc_segment_handle controller_ = 0;
    abc_renderer_handle renderer_ = 0;

    int model_ms_ = 0;
    double radians_per_native_count_ = 0.0004886928765656136;   // sens 0.40
    std::array<abc_report, 256> profile_{};
    bool profile_embedded_ = true;
    std::string profile_status_ = "profile: none";
    std::string status_ = "ABCurves: idle";

    // The 1.5.1 embedded models stay in HOLDING forever when the planner is
    // created with an empty history prefix (verified with the release DLL and
    // all three variants). A small zero-net circular prefix supplies the
    // movement context the model expects without biasing the target direction.
    std::array<abc_vec2, 160> prefix_{};

    std::array<abc_sample, 64> samples_{};
    std::int64_t virtual_us_ = 0;          // last segment end generated
    std::int64_t last_observation_us_ = -1000;
    float manual_res_x_ = 0.0f;
    float manual_res_y_ = 0.0f;
};

} // namespace cb
