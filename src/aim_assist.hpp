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
    int latency_ms = 100;         // dual-PC capture-to-receipt estimate
    float deadband_px = 2.0f;     // enter on-target inside this radius
    float hysteresis_px = 6.0f;   // leave on-target outside this radius
    int max_step = 60;            // legacy config value; reports are not clamped
    float sens = 0.40f;           // Valorant sensitivity, for device gain
    bool lock_mouse = false;      // optional km.lock_mx/my; governed by LockPolicy
};

struct AimObservation {
    bool found = false;
    float error_x_px = 0.0f;      // target right of crosshair, video pixels
    float error_y_px = 0.0f;      // target below crosshair, video pixels
    int frame_w = 0;
    int frame_h = 0;
    // Full game viewport and the part of it covered by the video width. The
    // upstream calibration uses the full viewport HFOV, not the crop's linear
    // FOV fraction, because the projection is nonlinear.
    int game_width = 0;
    float game_hfov_deg = 0.0f;
    int cover_width_game_px = 0;  // game px covered by the video width; 0 = full game
    float video_hfov_deg = 0.0f;  // legacy fallback when the full-frame fields are absent
    std::int64_t capture_ms = 0;
    std::int64_t receipt_ms = 0;
    // Cumulative device counts actually sent (screen coords: X right, Y down).
    // Used for spatial latency compensation (capture -> now).
    std::int64_t sent_dx_counts = 0;
    std::int64_t sent_dy_counts = 0;
};

struct AimPush {
    std::int64_t due_ms = 0;
    int dx = 0;
    int dy = 0;
};

using AimPushFn = std::function<void(std::int64_t due_ms, int dx, int dy)>;

// Host policy around the native ABCurves Continuous Planner:
//   * angular deadband with hysteresis;
//   * one committed humanized flick at a time, expressed in the planner's
//     absolute common-count frame at the settled planner position;
//   * preset strength scales the first flick of an acquisition; every later
//     correction applies the full settled residual, so weak presets still
//     center instead of stalling short of the deadband;
//   * a correction is only armed when the planner has been still for the whole
//     possible video pipeline (latency_ms + 150 ms) and the observed residual
//     has not moved either. The real pipeline can be 100-250 ms even when the
//     latency setting is 100 ms, and a stale frame taken mid-flick would
//     otherwise re-plan from an inflated target and orbit;
//   * a five-point Bezier settle/hand-over window once the settled target is
//     on-point; the committed plan then holds inside the hysteresis band, and
//     only leaving that band re-arms a correction;
//   * the planner's committed trajectory is rendered through the official
//     segment API and executed 1:1.
//
// Delayed frames are not corrected by predicting target velocity or by adding
// back our own reports. The planner already carries the generated trajectory;
// the host only maps the measured relative error into that trajectory's frame
// at rest, when the planner's position is the camera's real position.
// Scaling or clamping rendered reports would desynchronise the planner from
// the camera.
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
    bool AssistActive() const { return engaged_ && (pursuing_ || handover_); }
    bool Pursuing() const { return engaged_ && pursuing_; }
    bool Handover() const { return engaged_ && handover_; }
    bool DeadbandActive() const { return on_target_; }
    bool LockWanted() const { return AssistActive() && tuning_.lock_mouse; }
    float Weight() const {
        if (!engaged_) return 0.0f;
        if (pursuing_) return 1.0f;
        return handover_ ? fade_weight_ : 0.0f;
    }
    int ModelMs() const {
        return session_.ModelMs() > 0 ? session_.ModelMs() : tuning_.model_ms;
    }
    bool Prewarmed() const { return session_.Prewarmed(); }
    std::uint64_t Reports() const { return reports_; }
    AbcurvesSession::Diagnostics Diagnostics() const { return session_.GetDiagnostics(); }
    struct DiagCounters {
        int jumps = 0;
        float max_dy = 0.0f;          // raw frame-to-frame Y delta (px)
        float max_dy_clamped = 0.0f;  // Y delta after compensation + ?40px clamp (px)
        int replans = 0;
    };
    DiagCounters TakeDiagCounters();
    std::int64_t PlannerTimeUs() const { return session_.PlannerTimeUs(); }
    float LastErrorX() const { return last_error_x_; }
    float LastErrorY() const { return last_error_y_; }
    float LastTargetX() const { return last_target_x_; }
    float LastTargetY() const { return last_target_y_; }
    // Video pixels per native count from the most recent observation. Used by
    // the Monitor trail; zero until the first calibrated target.
    float LastPixelsPerCount() const { return last_pixels_per_count_; }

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

    // Requests one new committed segment only when the planner's numerical
    // clock is not ahead of real session time, so a fresh observation's
    // capture-time position is still retained in history.
    void Pump(std::int64_t now_ms, int pending_reports, const AimAssistTuning& tuning,
              const AimPushFn& push);

    void End(std::int64_t now_ms);

    // Pixel-to-common conversion. Exposed for regression tests.
    bool PixelToCommon(const AimObservation& observation, float error_x_px,
                       float error_y_px, float* common_x, float* common_y) const;
    float PixelsPerCount(const AimObservation& observation) const;

private:
    bool StartEngagement(std::int64_t now_ms, const AimAssistTuning& tuning);
    void BeginHandover(std::int64_t now_ms);
    void SubmitPendingTarget(std::int64_t now_ms, float gain_override = -1.0f);
    void SubmitLoss(const AimObservation& observation);
    void NoteSessionSuccess();
    void UpdateFade(std::int64_t now_ms);
    std::int64_t SessionTimeUs(std::int64_t ms) const;
    void SetStatus(const std::string& status) { status_ = status; }

    AbcurvesLib lib_;
    AbcurvesSession session_;
    AssistFade fade_;
    AimAssistTuning tuning_{};

    bool engaged_ = false;
    bool pursuing_ = false;
    bool handover_ = false;
    bool on_target_ = false;
    bool have_target_ = false;
    bool planner_has_target_ = false;
    // Targets are committed at a bounded rate. Re-targeting on every video
    // frame turns the planner into a delayed feedback loop and makes it orbit
    // under a latency mismatch; the retained absolute target is submitted at
    // most once per kRetargetMinIntervalMs.
    bool have_pending_target_ = false;
    bool have_submitted_target_ = false;
    float pending_target_x_ = 0.0f;
    float pending_target_y_ = 0.0f;
    float submitted_target_x_ = 0.0f;
    float submitted_target_y_ = 0.0f;
    float last_radius_px_ = 0.0f;
    std::int64_t pending_capture_ms_ = 0;
    std::int64_t last_submit_ms_ = 0;
    std::int64_t last_motion_ms_ = 0;
    int pending_reports_ = 0;
    // Observed residual history over the current settle window, in common
    // angular counts. The Renderer's +/-1 native-count texture makes any
    // single reference sample flip the "stable" timer on sub-pixel dither.
    struct ResidualSample {
        std::int64_t ms = 0;
        float x = 0.0f;
        float y = 0.0f;
    };
    std::deque<ResidualSample> residual_window_;
    std::int64_t last_obs_ms_ = 0;
    bool has_filtered_error_ = false;
    float filtered_error_x_ = 0.0f;
    float filtered_error_y_ = 0.0f;
    float fade_weight_ = 0.0f;
    std::int64_t begin_ms_ = 0;
    std::int64_t handover_start_ms_ = 0;
    std::int64_t last_target_ms_ = 0;
    float last_error_x_ = 0.0f;
    float last_error_y_ = 0.0f;
    float last_target_x_ = 0.0f;
    float last_target_y_ = 0.0f;
    float last_pixels_per_count_ = 0.0f;

    // 1-second diagnostic counters (read/reset by Engine diag logger).
    bool have_prev_obs_ = false;
    float prev_obs_x_ = 0.0f;
    float prev_obs_y_ = 0.0f;
    // Clamp baseline (post-compensation planned Y). Preserved across confirmed
    // target loss so the first reacquired frame can still be clamped.
    bool have_plan_y_baseline_ = false;
    float plan_y_baseline_ = 0.0f;
    float prev_plan_error_x_ = 0.0f;
    int diag_jumps_ = 0;
    float diag_max_dy_ = 0.0f;
    float diag_max_dy_clamped_ = 0.0f;
    int diag_replans_ = 0;

    // Grace window for transient target loss (avoid immediate reacquire/reset).
    std::int64_t lost_since_ms_ = 0;
    int consecutive_lost_frames_ = 0;
    // Reacquire/retarget marker (pursuit): next found frame must discard stale
    // residual/cap baseline from a previous target.
    bool just_reacquired_ = false;

    // Sent-count history for spatial latency compensation (capture -> now).
    struct SentSample {
        std::int64_t ms = 0;
        std::int64_t dx = 0;
        std::int64_t dy = 0;
    };
    std::deque<SentSample> sent_history_;

    std::uint64_t reports_ = 0;
    std::string status_ = "ABCurves: idle";
};

} // namespace cb
