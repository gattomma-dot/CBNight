#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "abcurves.h"

namespace cb {

class AbcurvesLib;

// One native ABCurves planning session plus the shared Renderer. The model and
// Renderer are loaded once; a planner/controller pair is created for each
// engagement so numerical time and relative origins always start at zero.
//
// The session follows the Continuous Planner contract:
//   * the planner carries absolute positions in common angular counts;
//   * the Renderer stays alive and is reset only at the start of a stream;
//   * every returned segment is rendered through abc_segment_render, which
//     differences the absolute samples from the segment start anchor;
//   * returned sample positions are retained so an observation captured
//     before it arrived can be mapped into the planner's absolute frame.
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
    bool Prewarmed() const { return prewarmed_; }

    // Model changes are permitted only while no engagement is active.
    bool EnsureModel(int model_ms, std::string* error);

    // Starts a fresh planner/controller session. The Renderer is reset with the
    // same seed; its profile stays configured. max_age_us is the controller's
    // capture-to-receipt limit (ABCurves default 250000); the engine raises it
    // just enough for the configured latency setting.
    bool Begin(std::uint64_t seed, std::string* error, std::int64_t max_age_us = 250000);
    void End();

    // Relative target error in ABCurves common angular counts, X right Y up.
    // Prefer SubmitAbsolute for delayed captures: a relative receipt is resolved
    // at the receipt-time virtual position, so a frame captured latency_ms ago
    // would otherwise be treated as if the camera had not moved meanwhile.
    bool Submit(float common_x, float common_y, std::int64_t capture_us,
                std::int64_t receipt_us);

    // Absolute target position in the same common-count frame as the planner's
    // returned sample positions. capture_us/receipt_us are real session times
    // on the monotonic clock whose zero is Begin().
    bool SubmitAbsolute(float common_x, float common_y, std::int64_t capture_us,
                        std::int64_t receipt_us);

    bool SubmitUnavailable(std::int64_t capture_us, std::int64_t receipt_us);

    // Latest planner timestamp reached by NextSegment, in microseconds.
    std::int64_t PlannerTimeUs() const { return virtual_us_; }

    // Planner virtual position at a session timestamp. This is the generated
    // trajectory, which the Continuous Planner assumes is executed; it is not
    // Renderer feedback. Before the first sample the initial position (0,0) is
    // returned.
    bool PositionAt(std::int64_t timestamp_us, float* x, float* y) const;

    // Controller counters for the UI/log. Zero when no engagement is active.
    struct Diagnostics {
        bool valid = false;
        std::uint32_t pending = 0;
        std::uint32_t last_rejection = 0;
        std::uint64_t accepted = 0;
        std::uint64_t rejected = 0;
        std::uint64_t stale = 0;
        std::uint64_t out_of_order = 0;
        std::uint64_t duplicates = 0;
        std::int64_t last_age_us = 0;
    };
    Diagnostics GetDiagnostics() const;

    // Pulls one committed 1 ms trajectory. Returns false when no segment could
    // be produced; count is zero for a valid idle/empty result.
    bool NextSegment(const abc_sample** samples, std::uint32_t* count,
                     abc_segment_metadata* metadata);

    // Renders one returned segment through the persistent Renderer using the
    // official start-anchor API. Reports are valid until the next call and are
    // in native counts, X right Y up. The planner trajectory is executed 1:1:
    // no scaling, clamping or angular conversion may be applied afterwards.
    bool RenderSegment(const abc_sample* samples, std::uint32_t count,
                       const abc_segment_metadata& metadata, const abc_report** reports,
                       std::uint32_t* report_count);

    void SetRadiansPerNativeCount(double gain) { radians_per_native_count_ = gain; }
    double RadiansPerNativeCount() const { return radians_per_native_count_; }

    const std::string& Status() const { return status_; }
    const std::string& ProfileStatus() const { return profile_status_; }
    bool ProfileIsEmbedded() const { return profile_embedded_; }

private:
    struct TrajectoryPoint {
        std::int64_t timestamp_us = 0;
        float x = 0.0f;
        float y = 0.0f;
    };

    bool LoadProfile(const char* path);
    bool CreateRenderer(std::string* error);
    bool Prewarm();
    bool SubmitObservation(std::uint32_t kind, bool available, float common_x,
                           float common_y, std::int64_t capture_us,
                           std::int64_t receipt_us);
    void AppendTrajectory(const abc_sample* samples, std::uint32_t count);
    void PruneTrajectory();
    void ClearTransientStatus();
    void DestroySession();
    void DestroyAll();
    void SetError(const char* what, abc_status status);

    AbcurvesLib* lib_ = nullptr;
    abc_model_handle model_ = 0;
    abc_planner_handle planner_ = 0;
    abc_segment_handle controller_ = 0;
    abc_renderer_handle renderer_ = 0;

    int model_ms_ = 0;
    double radians_per_native_count_ = 0.0004886928765656136;   // sens 0.40
    std::array<abc_report, 256> profile_{};
    bool profile_embedded_ = true;
    bool prewarmed_ = false;
    std::string profile_status_ = "profile: none";
    std::string status_ = "ABCurves: idle";

    // Returned samples are kept alive only until the next NextSegment/Render.
    // The capacity is raised to the controller's requested size at Begin.
    std::vector<abc_sample> samples_;
    std::vector<abc_report> reports_;

    // Recently generated absolute positions, used to place a delayed capture
    // in the planner's own frame. Simulation time is relative to Begin().
    std::deque<TrajectoryPoint> trajectory_;
    std::int64_t virtual_us_ = 0;
    std::int64_t last_capture_us_ = -1;
};

} // namespace cb
