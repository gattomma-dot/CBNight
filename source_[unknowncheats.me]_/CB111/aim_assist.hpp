#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <string>

#include "abcurves_lib.hpp"
#include "abcurves_session.hpp"
#include "assist_fade.hpp"

namespace cb {

struct AimAssistTuning {
    int model_ms = 16;
    int humanize_ms = 40;         // 10..250 ms hand-over
    int assist_pct = 35;          // overall gain, 0..100
    int hold_ms = 80;             // keep engagement through a short loss
    int latency_ms = 100;         // dual-PC capture-to-execution estimate
    float deadband_px = 2.0f;     // enter on-target inside this radius
    float hysteresis_px = 6.0f;   // leave on-target outside this radius
    int max_step = 60;            // hard cap per 1 ms report, per axis
    float sens = 0.40f;           // Valorant sensitivity, for device gain
    bool lock_mouse = true;       // km.lock_mx/my while assistance is active
};

struct AimObservation {
    bool found = false;
    float error_x_px = 0.0f;      // target right of crosshair, video pixels
    float error_y_px = 0.0f;      // target below crosshair, video pixels
    int frame_w = 0;
    int frame_h = 0;
    float video_hfov_deg = 0.0f;  // horizontal FOV actually covered by the video
    std::int64_t capture_ms = 0;
    std::int64_t receipt_ms = 0;
};

struct AimPush {
    std::int64_t due_ms = 0;
    int dx = 0;
    int dy = 0;
};

using AimPushFn = std::function<void(std::int64_t due_ms, int dx, int dy)>;

// Host-side policy around the native ABCurves planner:
//   * target-motion prediction and camera-movement compensation;
//   * angular deadband with hysteresis, submitted as explicit target loss;
//   * five-point Bezier hand-over from assisted lock to free input;
//   * one committed segment at a time, rendered into 1 ms reports.
//
// Not thread-safe: the engine loop owns this object.
class AimAssist {
public:
    AimAssist() = default;
    ~AimAssist();

    AimAssist(const AimAssist&) = delete;
    AimAssist& operator=(const AimAssist&) = delete;

    bool Init(const std::string& dll_path, const std::string& profile_path, int model_ms,
              std::string* error);
    void Shutdown();

    bool Ready() const { return lib_.Ready() && session_.Ready(); }
    bool Engaged() const { return engaged_; }
    bool AssistActive() const { return engaged_ && assist_active_ && fade_weight_ > 0.0f; }
    bool DeadbandActive() const { return on_target_; }
    bool LockWanted() const { return AssistActive() && tuning_.lock_mouse; }
    float Weight() const { return fade_weight_; }
    int ModelMs() const {
        return session_.ModelMs() > 0 ? session_.ModelMs() : tuning_.model_ms;
    }
    std::uint64_t Reports() const { return reports_; }
    float LastErrorX() const { return last_error_x_; }
    float LastErrorY() const { return last_error_y_; }

    const std::string& Status() const { return status_; }
    const std::string& Version() const { return lib_.Version(); }
    const std::string& ProfileStatus() const { return session_.ProfileStatus(); }
    bool ProfileIsEmbedded() const { return session_.ProfileIsEmbedded(); }

    // Model changes are applied only between engagements.
    bool EnsureModel(int model_ms, std::string* error);

    // A new frame/detection. aim_held is the effective assist bind after mode
    // and master-enable checks. Target loss is submitted explicitly.
    void Observe(const AimObservation& observation, std::int64_t now_ms, bool aim_held,
                 const AimAssistTuning& tuning);

    // Fade/hold maintenance. Call every engine iteration.
    void Tick(std::int64_t now_ms, bool aim_held, const AimAssistTuning& tuning);

    // Requests at most one new committed segment when the output queue is low.
    void Pump(std::int64_t now_ms, int pending_reports, const AimAssistTuning& tuning,
              const AimPushFn& push);

    void End(std::int64_t now_ms);

private:
    struct CommittedReport {
        std::int64_t due_ms = 0;
        int dx = 0;
        int dy = 0;
    };

    struct TargetTracker {
        void Reset();
        // camera_dx/y_px is the crosshair movement applied between the
        // previous capture and this one, in screen pixels. Adding it to the
        // new relative error keeps the estimated velocity in the world frame
        // instead of mistaking our own assist for target motion.
        void Update(std::int64_t capture_ms, float x_px, float y_px,
                    float camera_dx_px, float camera_dy_px);
        float vx = 0.0f;            // pixels per millisecond
        float vy = 0.0f;
        std::int64_t last_ms = 0;
        float last_x = 0.0f;
        float last_y = 0.0f;
        bool have = false;
    };

    bool StartEngagement(std::int64_t now_ms, const AimAssistTuning& tuning);
    void SubmitObservation(const AimObservation& observation, float error_x_px,
                           float error_y_px, std::int64_t now_ms);
    void SubmitLoss(const AimObservation& observation);
    void UpdateFade(std::int64_t now_ms);
    std::uint64_t NextSeed(std::int64_t now_ms);
    std::int64_t SessionCaptureUs(std::int64_t capture_ms) const;
    std::int64_t SessionReceiptUs(std::int64_t receipt_ms) const;
    void PruneCommitted(std::int64_t now_ms);
    void Commit(int64_t due_ms, int dx, int dy);
    bool PixelToCommon(const AimObservation& observation, float error_x_px,
                       float error_y_px, float* common_x, float* common_y) const;
    float PixelsPerCount(const AimObservation& observation) const;
    void SetStatus(const std::string& status) { status_ = status; }

    AbcurvesLib lib_;
    AbcurvesSession session_;
    AssistFade fade_;
    AimAssistTuning tuning_{};

    bool engaged_ = false;
    bool assist_active_ = false;
    bool on_target_ = false;
    bool have_target_ = false;
    bool planner_has_target_ = false;
    float fade_weight_ = 0.0f;
    std::int64_t begin_ms_ = 0;
    std::int64_t last_target_ms_ = 0;
    float last_error_x_ = 0.0f;
    float last_error_y_ = 0.0f;
    std::uint64_t reports_ = 0;
    std::uint64_t engagement_counter_ = 0;
    std::string status_ = "ABCurves: idle";

    TargetTracker tracker_;
    std::deque<CommittedReport> committed_;
};

} // namespace cb
