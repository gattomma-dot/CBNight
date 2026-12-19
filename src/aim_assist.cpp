#include "aim_assist.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace cb {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kCommonRadians = 0.0003509487083280618;
constexpr float kDegreesPerCountAtSensOne = 0.07f;

// ABCurves' low32 seed selects a humanization branch, including the initial
// reaction delay. A time-derived seed made that delay random per engagement
// (we measured 17..1425 ms for the same 8-common target), which is
// unacceptable for an aim assist: some engagements appeared to do nothing for
// over a second. Upstream's default seed starts in ~100 ms across the 8, 16
// and 32 ms models and observation cadences from 8 to 33 ms. Keep it fixed;
// the target geometry and the Renderer texture still vary the motion.
constexpr std::uint64_t kPlannerSeed = 7;

// Wait this much longer than the configured latency before trusting a frame
// as describing a camera at rest. The real pipeline can be 100-250 ms deep
// even when the latency setting is 100 ms. ABCurves also renders through a
// 256-report humanization texture whose tail keeps moving after the planner
// position stops, so the window is applied to both the planner position and
// the observed residual before a correction is armed.
constexpr std::int64_t kSettleWindowMarginMs = 150;
// Short planner-motion quiet lookback for re-arm decisions. The full
// settle_window_ms (latency+margin) still gates elapsed time and residual
// maturity; only "planner has stopped moving" uses this shorter window so
// pursuit->tracking re-arms sooner after motion actually quiets.
constexpr std::int64_t kMotionQuietWindowMs = 80;
// The learned planner never becomes bit-exact stationary: its hold state
// micro-moves by a few common counts and the Renderer texture dithers by +-1
// native count forever. Measure "settled" in common angular counts so a zoomed
// crop and a full frame use the same physical tolerance.
constexpr float kSettledMotionCounts = 6.0f;
// Peak-to-peak residual drift over the settle window that still counts as
// static (common angular counts).
constexpr float kResidualStableCounts = 6.0f;
// A frame gap longer than this starts a fresh residual observation window.
constexpr std::int64_t kResidualGapResetMs = 150;
// Once the first committed flick has settled, the next correction removes the
// full measured residual. The settle gate itself prevents mid-flight
// re-targeting and the planner's overshoot from compounding into a swing;
// leaving a fixed fraction unapplied would keep the target outside the
// deadband and cause repeat corrections.
constexpr float kCorrectionGain = 1.0f;


float ClampF(float value, float low, float high) {
    return value < low ? low : (value > high ? high : value);
}

int ClampI(int value, int low, int high) {
    return value < low ? low : (value > high ? high : value);
}

AimAssistTuning Sanitize(AimAssistTuning tuning) {
    // Fixed to 16 ms for this test (no automatic switch to 8/32).
    tuning.model_ms = 16;
    tuning.humanize_ms = ClampI(tuning.humanize_ms, 10, 250);
    tuning.assist_pct = ClampI(tuning.assist_pct, 0, 100);
    tuning.hold_ms = ClampI(tuning.hold_ms, 0, 3000);
    tuning.latency_ms = ClampI(tuning.latency_ms, 0, 300);
    tuning.deadband_px = ClampF(tuning.deadband_px, 0.0f, 200.0f);
    tuning.hysteresis_px = ClampF(tuning.hysteresis_px, tuning.deadband_px, 300.0f);
    tuning.max_step = ClampI(tuning.max_step, 1, 32767);
    tuning.sens = ClampF(tuning.sens, 0.01f, 2.0f);
    return tuning;
}

double NativeRadiansPerCount(float sens) {
    return (kPi / 180.0) * static_cast<double>(kDegreesPerCountAtSensOne) *
           static_cast<double>(sens);
}

// Tangent of the angle subtended by one video pixel, per axis. The upstream
// calibration uses the full game viewport HFOV and the number of game pixels
// covered by the video width; using the crop's linear FOV fraction instead is
// wrong because the projection is nonlinear (a 320 px crop of a 1920 px,
// 103-degree view is ~23.7 degrees wide, not 17.2).
bool PixelScale(const AimObservation& observation, double* scale_x, double* scale_y) {
    if (!scale_x || !scale_y) return false;
    if (observation.frame_w <= 0 || observation.frame_h <= 0) return false;

    if (observation.game_width > 0 && observation.game_hfov_deg > 0.0f) {
        const double cover = observation.cover_width_game_px > 0
                                 ? static_cast<double>(observation.cover_width_game_px)
                                 : static_cast<double>(observation.game_width);
        const double tan_h = std::tan(static_cast<double>(observation.game_hfov_deg) *
                                      kPi / 360.0);
        // Square game pixels: the vertical focal scale equals the horizontal
        // one, so the same tangent-per-video-pixel applies on both axes.
        const double scale = 2.0 * cover * tan_h /
                             (static_cast<double>(observation.frame_w) *
                              static_cast<double>(observation.game_width));
        *scale_x = scale;
        *scale_y = scale;
        return true;
    }

    if (observation.video_hfov_deg > 0.0f) {
        const double hfov = static_cast<double>(observation.video_hfov_deg) * kPi / 180.0;
        const double tan_h = std::tan(hfov * 0.5);
        const double vfov = 2.0 * std::atan(
            (static_cast<double>(observation.frame_h) /
             static_cast<double>(observation.frame_w)) * tan_h);
        *scale_x = (2.0 / static_cast<double>(observation.frame_w)) * tan_h;
        *scale_y = (2.0 / static_cast<double>(observation.frame_h)) * std::tan(vfov * 0.5);
        return true;
    }
    return false;
}

} // namespace

AimAssist::~AimAssist() {
    Shutdown();
}

bool AimAssist::Init(const std::string& dll_path, const std::string& profile_path, int model_ms,
                     std::string* error) {
    Shutdown();
    tuning_.model_ms = model_ms;
    if (!lib_.Load(dll_path, error)) {
        status_ = lib_.Status();
        return false;
    }
    if (!session_.Init(&lib_, profile_path.c_str(), model_ms, error)) {
        status_ = session_.Status();
        lib_.Unload();
        return false;
    }
    status_ = lib_.Version() + " · " + session_.Status();
    if (error) error->clear();
    return true;
}

void AimAssist::Shutdown() {
    session_.Shutdown();
    lib_.Unload();
    engaged_ = false;
    pursuing_ = false;
    handover_ = false;
    on_target_ = false;
    have_target_ = false;
    planner_has_target_ = false;
    have_pending_target_ = false;
    have_submitted_target_ = false;
    last_radius_px_ = 0.0f;
    last_motion_ms_ = 0;
    pending_reports_ = 0;
    residual_window_.clear();
    last_obs_ms_ = 0;
    has_filtered_error_ = false;
    filtered_error_x_ = 0.0f;
    filtered_error_y_ = 0.0f;
    have_prev_obs_ = false;
    prev_obs_x_ = 0.0f;
    prev_obs_y_ = 0.0f;
    have_plan_y_baseline_ = false;
    plan_y_baseline_ = 0.0f;
    prev_plan_error_x_ = 0.0f;
    diag_jumps_ = 0;
    diag_max_dy_ = 0.0f;
    diag_max_dy_clamped_ = 0.0f;
    diag_replans_ = 0;
    lost_since_ms_ = 0;
    consecutive_lost_frames_ = 0;
    just_reacquired_ = false;
    sent_history_.clear();
    fade_weight_ = 0.0f;
    last_error_x_ = 0.0f;
    last_error_y_ = 0.0f;
    last_target_x_ = 0.0f;
    last_target_y_ = 0.0f;
    status_ = "ABCurves: not loaded";
}

bool AimAssist::EnsureModel(int model_ms, std::string* error) {
    if (engaged_) {
        const std::string text = "ABCurves: model change applies after releasing aim";
        if (error) *error = text;
        return false;
    }
    std::string detail;
    if (!session_.EnsureModel(model_ms, &detail)) {
        status_ = detail;
        if (error) *error = detail;
        return false;
    }
    tuning_.model_ms = session_.ModelMs();
    status_ = lib_.Version() + " · " + session_.Status();
    if (error) error->clear();
    return true;
}

bool AimAssist::StartEngagement(std::int64_t now_ms, const AimAssistTuning& tuning) {
    tuning_ = Sanitize(tuning);
    if (!Ready()) {
        status_ = "ABCurves: not ready";
        return false;
    }
    if (tuning_.assist_pct <= 0) {
        status_ = "ABCurves: assist is 0%";
        return false;
    }
    if (session_.ModelMs() != tuning_.model_ms) {
        std::string detail;
        if (!EnsureModel(tuning_.model_ms, &detail)) {
            status_ = detail;
            return false;
        }
    }

    const std::uint64_t seed = kPlannerSeed;
    // ABCurves' default is 250 ms. The latency slider is live and allows 300 ms,
    // so every observation can be 300 ms old by construction. Size the fixed
    // controller limit for that maximum plus a small scheduling margin; using
    // the current slider value would reject frames as soon as the operator
    // raises it mid-engagement.
    const std::int64_t max_age_us = 350000;
    std::string detail;
    if (!session_.Begin(seed, &detail, max_age_us)) {
        status_ = detail;
        return false;
    }

    fade_.Start(seed);
    session_.SetRadiansPerNativeCount(NativeRadiansPerCount(tuning_.sens));

    engaged_ = true;
    pursuing_ = true;
    handover_ = false;
    on_target_ = false;
    have_target_ = false;
    planner_has_target_ = false;
    have_pending_target_ = false;
    have_submitted_target_ = false;
    last_radius_px_ = 0.0f;
    last_motion_ms_ = 0;
    pending_reports_ = 0;
    residual_window_.clear();
    last_obs_ms_ = 0;
    has_filtered_error_ = false;
    filtered_error_x_ = 0.0f;
    filtered_error_y_ = 0.0f;
    have_prev_obs_ = false;
    prev_obs_x_ = 0.0f;
    prev_obs_y_ = 0.0f;
    have_plan_y_baseline_ = false;
    plan_y_baseline_ = 0.0f;
    prev_plan_error_x_ = 0.0f;
    diag_jumps_ = 0;
    diag_max_dy_ = 0.0f;
    diag_max_dy_clamped_ = 0.0f;
    diag_replans_ = 0;
    lost_since_ms_ = 0;
    consecutive_lost_frames_ = 0;
    just_reacquired_ = false;
    sent_history_.clear();
    fade_weight_ = 1.0f;
    begin_ms_ = now_ms;
    handover_start_ms_ = now_ms;
    last_target_ms_ = now_ms;
    last_submit_ms_ = 0;
    last_error_x_ = 0.0f;
    last_error_y_ = 0.0f;
    last_target_x_ = 0.0f;
    last_target_y_ = 0.0f;
    status_ = "ABCurves: engaged · model " + std::to_string(tuning_.model_ms) + " ms";
    return true;
}

void AimAssist::End(std::int64_t now_ms) {
    (void)now_ms;
    session_.End();
    engaged_ = false;
    pursuing_ = false;
    handover_ = false;
    on_target_ = false;
    have_target_ = false;
    planner_has_target_ = false;
    have_pending_target_ = false;
    have_submitted_target_ = false;
    last_radius_px_ = 0.0f;
    last_motion_ms_ = 0;
    pending_reports_ = 0;
    residual_window_.clear();
    last_obs_ms_ = 0;
    has_filtered_error_ = false;
    filtered_error_x_ = 0.0f;
    filtered_error_y_ = 0.0f;
    have_prev_obs_ = false;
    prev_obs_x_ = 0.0f;
    prev_obs_y_ = 0.0f;
    have_plan_y_baseline_ = false;
    plan_y_baseline_ = 0.0f;
    prev_plan_error_x_ = 0.0f;
    diag_jumps_ = 0;
    diag_max_dy_ = 0.0f;
    diag_max_dy_clamped_ = 0.0f;
    diag_replans_ = 0;
    lost_since_ms_ = 0;
    consecutive_lost_frames_ = 0;
    just_reacquired_ = false;
    sent_history_.clear();
    fade_weight_ = 0.0f;
    status_ = "ABCurves: idle";
}

void AimAssist::BeginHandover(std::int64_t now_ms) {
    pursuing_ = false;
    handover_ = true;
    handover_start_ms_ = now_ms;
    have_pending_target_ = false;
    // Keep have_submitted_target_: a hand-over is not a new acquisition. If the
    // target later leaves the band, the next correction must use the damped
    // correction gain, not the preset's first-flick strength again.
    fade_weight_ = 1.0f;
    status_ = "ABCurves: hand-over";
}

void AimAssist::Observe(const AimObservation& observation, std::int64_t now_ms, bool aim_held,
                        const AimAssistTuning& tuning) {
    if (!aim_held) {
        End(now_ms);
        return;
    }
    tuning_ = Sanitize(tuning);
    if (!engaged_) {
        if (!observation.found) return;
        // Starting inside the deadband would lock the mouse without needing
        // any correction. Use latency-compensated error (same basis as the
        // active path) so raw frame jitter/transport lag doesn't start an
        // unnecessary engagement.
        if (tuning_.deadband_px > 0.0f) {
            float gate_x = observation.error_x_px;
            float gate_y = observation.error_y_px;
            const float ppc = PixelsPerCount(observation);
            if (ppc > 0.0f && !sent_history_.empty()) {
                const std::int64_t max_lookback_ms = 60;
                std::int64_t lookback_ms = now_ms - observation.capture_ms;
                if (lookback_ms > max_lookback_ms) lookback_ms = max_lookback_ms;
                if (lookback_ms < 0) lookback_ms = 0;
                const std::int64_t comp_from_ms = now_ms - lookback_ms;
                const SentSample* base = &sent_history_.front();
                for (const SentSample& s_sample : sent_history_) {
                    if (s_sample.ms <= comp_from_ms) base = &s_sample;
                    else break;
                }
                float cdx = static_cast<float>(observation.sent_dx_counts - base->dx) * ppc;
                float cdy = static_cast<float>(observation.sent_dy_counts - base->dy) * ppc;
                const float max_comp_px = 20.0f;
                cdx = std::clamp(cdx, -max_comp_px, max_comp_px);
                cdy = std::clamp(cdy, -max_comp_px, max_comp_px);
                gate_x -= cdx;
                gate_y -= cdy;
            }
            const float radius = std::sqrt(gate_x * gate_x + gate_y * gate_y);
            if (radius <= tuning_.deadband_px) return;
        }
        if (!StartEngagement(now_ms, tuning_)) return;
    }

    session_.SetRadiansPerNativeCount(NativeRadiansPerCount(tuning_.sens));

    // Track sent counts for spatial latency compensation (capture -> now).
    sent_history_.push_back(SentSample{ now_ms, observation.sent_dx_counts, observation.sent_dy_counts });
    while (sent_history_.size() > 2 && (now_ms - sent_history_.front().ms) > 1000) {
        sent_history_.pop_front();
    }

    if (!observation.found) {
        // Grace window: ignore brief detection drops (100 ms / 3-4 frames).
        if (consecutive_lost_frames_ == 0) lost_since_ms_ = now_ms;
        ++consecutive_lost_frames_;
        const bool loss_confirmed = (consecutive_lost_frames_ >= 4) ||
                                    ((now_ms - lost_since_ms_) >= 100);
        if (!loss_confirmed) {
            // Keep engagement alive, but discard on-target/handover continuity.
            // Hysteresis applies only while continuously visible; a brief dropout
            // during/after hand-over must not leave an engaged+idle stuck state.
            if (on_target_ || handover_ || !pursuing_) {
                on_target_ = false;
                handover_ = false;
                pursuing_ = true;
                fade_weight_ = 1.0f;
                residual_window_.clear();
            }
            // Next found frame may be a different target; drop stale pursuit state.
            just_reacquired_ = true;
            have_pending_target_ = false;
            last_obs_ms_ = 0;
            return;
        }
        if (have_target_) {
            SubmitLoss(observation);
            have_target_ = false;
        }
        have_pending_target_ = false;
        have_submitted_target_ = false;
        just_reacquired_ = true; // confirmed loss: next target is a fresh pursuit
        have_prev_obs_ = false; // prevent stale raw-jump reference on reacquire
        prev_obs_x_ = 0.0f;
        prev_obs_y_ = 0.0f;
        // plan_y_baseline_/residual_window_ are reset on reacquire (just_reacquired_)
        // so a new target is not clamped/mixed with old-target state.
        consecutive_lost_frames_ = 0;
        lost_since_ms_ = 0;
        // Tick() owns the hold timer and ends the engagement if the target
        // does not come back.
        return;
    }

    // Target visible: clear loss grace.
    const bool was_lost = (consecutive_lost_frames_ > 0) || (lost_since_ms_ != 0);
    consecutive_lost_frames_ = 0;
    lost_since_ms_ = 0;

    last_target_ms_ = now_ms;

    if (!have_target_) {
        have_target_ = true;
        on_target_ = false;
        planner_has_target_ = false;
        // A loss discards the on-target state, so the next valid frame is a
        // fresh acquisition. Hysteresis only applies while the target has been
        // continuously visible; without this, a one-frame loss during the
        // hand-over left engaged_=true with pursuing_=handover_=false and the
        // assist never pulled again until the bind was released.
        if (!pursuing_) {
            pursuing_ = true;
            handover_ = false;
            fade_weight_ = 1.0f;
        }
        just_reacquired_ = true;
    } else if (was_lost) {
        // Found again after a grace/confirmed loss gap: treat as retarget.
        just_reacquired_ = true;
    }

    if (just_reacquired_) {
        // Pursuit retarget/reacquire: do not inherit old target residual/cap
        // baseline or pending plan. Settled gate contract remains unchanged.
        just_reacquired_ = false;
        residual_window_.clear();
        have_pending_target_ = false;
        have_prev_obs_ = false;
        prev_obs_x_ = 0.0f;
        prev_obs_y_ = 0.0f;
        have_plan_y_baseline_ = false;
        plan_y_baseline_ = 0.0f;
        prev_plan_error_x_ = 0.0f;
        last_obs_ms_ = 0;
    }

    // 1-second diag counters: track target jumps and max |dy| between observations.
    // Raw delta is measured before latency compensation/clamping (legacy signal).
    const bool had_plan_y_baseline = have_plan_y_baseline_;
    const float plan_y_baseline = plan_y_baseline_;
    if (have_prev_obs_) {
        const float ddx = observation.error_x_px - prev_obs_x_;
        const float ddy = observation.error_y_px - prev_obs_y_;
        if (std::sqrt(ddx * ddx + ddy * ddy) > 6.0f) ++diag_jumps_;
        const float ady = std::fabs(ddy);
        if (ady > diag_max_dy_) diag_max_dy_ = ady;
    }
    prev_obs_x_ = observation.error_x_px;
    prev_obs_y_ = observation.error_y_px;
    have_prev_obs_ = true;

    // --- Latency spatial compensation (capture -> now) BEFORE deadband/hysteresis ---
    // Use movement actually sent to device as executed/estimated camera motion.
    // Lookback limited to 60 ms max; compensation clamped to +/-20 px.
    float comp_error_x_px = observation.error_x_px;
    float comp_error_y_px = observation.error_y_px;
    float comp_dx = 0.0f;
    float comp_dy = 0.0f;
    const float ppc_for_comp = PixelsPerCount(observation);
    if (ppc_for_comp > 0.0f && !sent_history_.empty()) {
        const std::int64_t capture_ms = observation.capture_ms;
        const std::int64_t max_lookback_ms = 60;
        std::int64_t lookback_ms = now_ms - capture_ms;
        if (lookback_ms > max_lookback_ms) lookback_ms = max_lookback_ms;
        if (lookback_ms < 0) lookback_ms = 0;
        const std::int64_t comp_from_ms = now_ms - lookback_ms;
        const SentSample* base = &sent_history_.front();
        for (const SentSample& s_sample : sent_history_) {
            if (s_sample.ms <= comp_from_ms) base = &s_sample;
            else break;
        }
        const std::int64_t dx_counts = observation.sent_dx_counts - base->dx;
        const std::int64_t dy_counts = observation.sent_dy_counts - base->dy; // screen Y down
        comp_dx = static_cast<float>(dx_counts) * ppc_for_comp;
        comp_dy = static_cast<float>(dy_counts) * ppc_for_comp;
        const float max_comp_px = 20.0f;
        if (comp_dx > max_comp_px) comp_dx = max_comp_px;
        if (comp_dx < -max_comp_px) comp_dx = -max_comp_px;
        if (comp_dy > max_comp_px) comp_dy = max_comp_px;
        if (comp_dy < -max_comp_px) comp_dy = -max_comp_px;
        comp_error_x_px -= comp_dx;
        comp_error_y_px -= comp_dy;
    }

    // Quick diag: one line/sec with ppc and average comp delta.
    {
        static std::int64_t s_last_log_ms = 0;
        static double s_sum_ppc = 0.0;
        static double s_sum_cdx = 0.0;
        static double s_sum_cdy = 0.0;
        static int s_n = 0;
        if (ppc_for_comp > 0.0f) {
            s_sum_ppc += static_cast<double>(ppc_for_comp);
            s_sum_cdx += static_cast<double>(comp_dx);
            s_sum_cdy += static_cast<double>(comp_dy);
            ++s_n;
        }
        if (s_n > 0 && (s_last_log_ms == 0 || (now_ms - s_last_log_ms) >= 1000)) {
            std::FILE* f = std::fopen("CB-aimdiag.log", "a");
            if (f) {
                std::fprintf(f, "t=%lld ppc=%.4f avg_comp_dx=%.2f avg_comp_dy=%.2f n=%d\n",
                             static_cast<long long>(now_ms),
                             s_sum_ppc / s_n, s_sum_cdx / s_n, s_sum_cdy / s_n, s_n);
                std::fclose(f);
            }
            s_last_log_ms = now_ms;
            s_sum_ppc = 0.0; s_sum_cdx = 0.0; s_sum_cdy = 0.0; s_n = 0;
        }
    }

    // Proportional vector cap BEFORE deadband/hysteresis/planning.
    // Limits per-frame target delta while preserving direction (no Y-only cut).
    // High speed cap keeps initial snap fast; baseline survives confirmed loss.
    float plan_error_x_px = comp_error_x_px;
    float plan_error_y_px = comp_error_y_px;
    const std::int64_t dt_ms_cap = (std::max<std::int64_t>)(1, (std::min<std::int64_t>)(100, now_ms - last_obs_ms_));
    if (had_plan_y_baseline) {
        const float dx_px = comp_error_x_px - prev_plan_error_x_;
        const float dy_px = comp_error_y_px - plan_y_baseline;
        const float dist_px = std::sqrt(dx_px * dx_px + dy_px * dy_px);
        // 3.0 px/ms => fast initial acquisition; dt clamped to avoid spikes/stalls.
        const float max_step_px = 3.0f * static_cast<float>(dt_ms_cap);
        if (dist_px > max_step_px && dist_px > 1e-3f) {
            const float scale = max_step_px / dist_px;
            plan_error_x_px = prev_plan_error_x_ + dx_px * scale;
            plan_error_y_px = plan_y_baseline + dy_px * scale;
        }
    }

    // Post-compensation/cap delta (vector magnitude) for diagnostics.
    if (had_plan_y_baseline) {
        const float ady = std::fabs(plan_error_y_px - plan_y_baseline);
        if (ady > diag_max_dy_clamped_) diag_max_dy_clamped_ = ady;
    }
    plan_y_baseline_ = plan_error_y_px;
    prev_plan_error_x_ = plan_error_x_px;
    have_plan_y_baseline_ = true;

    last_error_x_ = plan_error_x_px;
    last_error_y_ = plan_error_y_px;

    // Angular deadband with hysteresis (on compensated + vector-capped error).
    const float deadband = tuning_.deadband_px;
    const float hysteresis = (std::max)(deadband, tuning_.hysteresis_px);
    const float radius = std::sqrt(plan_error_x_px * plan_error_x_px +
                                   plan_error_y_px * plan_error_y_px);
    last_radius_px_ = radius;
    const bool within_deadband = deadband > 0.0f && radius <= deadband;
    const bool effectively_on_target = within_deadband;
    // Corrections below the deadband are handled by the hand-over branch.
    // When no deadband is configured, require at least one video pixel so
    // sub-pixel residual noise does not churn corrections forever.
    const float residual_floor = deadband > 0.0f ? deadband : 1.0f;

    // Convert the observed pixel error into the planner's common-count frame
    // once; the same value is used for settle stability and for the target.
    float error_common_x = 0.0f;
    float error_common_y = 0.0f;
    if (!PixelToCommon(observation, plan_error_x_px, plan_error_y_px,
                       &error_common_x, &error_common_y)) {
        status_ = "ABCurves: invalid pixel calibration";
        return;
    }


    const std::int64_t settle_window_ms =
        static_cast<std::int64_t>(tuning_.latency_ms) + kSettleWindowMarginMs;
    if (now_ms - last_obs_ms_ > kResidualGapResetMs) residual_window_.clear();
    last_obs_ms_ = now_ms;
    residual_window_.push_back(ResidualSample{ now_ms, error_common_x, error_common_y });
    const std::int64_t residual_cutoff_ms = now_ms - settle_window_ms;
    // Keep one sample at or before the cutoff so the window really spans the
    // full settle interval; drop older samples that no longer matter.
    while (residual_window_.size() > 1 &&
           residual_window_[1].ms <= residual_cutoff_ms) {
        residual_window_.pop_front();
    }
    const bool residual_window_mature =
        now_ms - residual_window_.front().ms >= settle_window_ms;
    bool residual_stable = residual_window_mature;
    if (residual_stable) {
        float min_x = residual_window_.front().x;
        float max_x = min_x;
        float min_y = residual_window_.front().y;
        float max_y = min_y;
        for (const ResidualSample& sample : residual_window_) {
            min_x = (std::min)(min_x, sample.x);
            max_x = (std::max)(max_x, sample.x);
            min_y = (std::min)(min_y, sample.y);
            max_y = (std::max)(max_y, sample.y);
        }
        if (max_x - min_x > kResidualStableCounts ||
            max_y - min_y > kResidualStableCounts)
            residual_stable = false;
    }

    // Measure the planned displacement over the settle window in common
    // counts. The planner's own hold micro-motion and the Renderer texture
    // dither stay inside this band; a real flick is far above it.
    const std::int64_t planner_us = session_.PlannerTimeUs();
    const std::int64_t motion_window_ms =
        (std::min<std::int64_t>)(settle_window_ms, kMotionQuietWindowMs);
    float pos_x = 0.0f, pos_y = 0.0f, old_x = 0.0f, old_y = 0.0f;
    session_.PositionAt(planner_us, &pos_x, &pos_y);
    session_.PositionAt(planner_us - settle_window_ms * 1000, &old_x, &old_y);
    const float dx_counts = pos_x - old_x;
    const float dy_counts = pos_y - old_y;
    const float motion_counts = std::sqrt(dx_counts * dx_counts + dy_counts * dy_counts);
    // Short quiet window for pursuit correction re-arm (motion->quiet->motion).
    float recent_old_x = 0.0f, recent_old_y = 0.0f;
    session_.PositionAt(planner_us - motion_window_ms * 1000, &recent_old_x, &recent_old_y);
    const float recent_dx = pos_x - recent_old_x;
    const float recent_dy = pos_y - recent_old_y;
    const float recent_motion_counts = std::sqrt(recent_dx * recent_dx + recent_dy * recent_dy);
    const bool settle_window_elapsed = now_ms - last_submit_ms_ >= settle_window_ms;
    const bool motion_settled = motion_counts <= kSettledMotionCounts;
    const bool motion_settled_recent = recent_motion_counts <= kSettledMotionCounts;
    // Large residuals (clearly outside the hysteresis band): re-arm once the
    // planner has finished the previous flick and we have observed the residual
    // for a full settle window, even if texture/detection jitter keeps residual
    // drift above the micro-stability threshold. Small/band-edge residuals keep
    // the stricter residual-stable gate to avoid micro-hunts.
    const bool large_residual = radius > hysteresis + 6.0f;
    const bool settled = settle_window_elapsed && motion_settled &&
                         (residual_stable || (large_residual && residual_window_mature));
    // Pursuit/tracking reacquire after a prior submission: allow a shorter
    // motion-quiet window when only the long motion-lookback tail is still
    // blocking (planner already quiet recently). Keep full settle_window
    // elapsed + residual stability; small/noisy/oscillating residuals keep
    // the full gate.
    const bool settled_recent =
        settle_window_elapsed && !motion_settled && motion_settled_recent &&
        large_residual && residual_stable &&
        motion_counts <= kSettledMotionCounts * 8.0f;
    const bool correction_armed =
        !have_submitted_target_ || settled ||
        (have_submitted_target_ && !on_target_ && settled_recent);

    if (on_target_) {
        if (radius < hysteresis) {
            // Inside the hysteresis band the committed plan is allowed to
            // hold. Re-planning a small residual restarts ABCurves after every
            // settle, because the native planner itself stops a few pixels
            // short of the requested target. That turns a stationary target
            // into a left/right or diagonal hunt. Only leaving the outer
            // radius may resume pursuit.
            return;
        }
        on_target_ = false;
        handover_ = false;
        pursuing_ = true;
        fade_weight_ = 1.0f;
        // A new pursuit after leaving the hysteresis band must observe its own
        // settled residual before re-planning; in-band history must not arm a
        // correction on the first frame of the excursion.
        residual_window_.clear();
        residual_window_.push_back(
            ResidualSample{ now_ms, error_common_x, error_common_y });
        status_ = "ABCurves: re-acquired · model " +
                  std::to_string(tuning_.model_ms) + " ms";
    } else if (effectively_on_target &&
               (!have_submitted_target_ || settled)) {
        on_target_ = true;
        // The planner already carries a committed flick. Do not tell it the
        // target vanished here: an extra braking plan would chatter against the
        // next re-acquisition. Let the current plan reach its endpoint and
        // hold; a real loss still submits unavailable below.
        BeginHandover(now_ms);
        return;
    }

    if (!pursuing_) return;

    // Inside the effective deadband / quantization floor, keep observing
    // settled state so the hand-over can arm once the planner and residual are
    // truly still. Outside that band, do not submit a new target until the
    // previous flick has settled.
    if (effectively_on_target) return;
    if (!correction_armed) return;

    // At rest the planner's current position is the camera's real position, so
    // the settled residual can be added to it directly. Using the planner's
    // position at the frame's capture time instead mixes the planned-but-not-
    // yet-executed displacement into the target when the real latency is
    // larger than the setting, inflating every re-plan into a swing.
    float anchor_x = 0.0f;
    float anchor_y = 0.0f;
    session_.PositionAt(session_.PlannerTimeUs(), &anchor_x, &anchor_y);

    const float target_x = anchor_x + error_common_x;
    const float target_y = anchor_y + error_common_y;

    last_pixels_per_count_ = PixelsPerCount(observation);
    pending_target_x_ = target_x;
    pending_target_y_ = target_y;
    pending_capture_ms_ = observation.capture_ms;
    have_pending_target_ = true;

    if (!have_submitted_target_ || radius > residual_floor)
        SubmitPendingTarget(now_ms);
}

void AimAssist::Tick(std::int64_t now_ms, bool aim_held, const AimAssistTuning& tuning) {
    if (!aim_held) {
        End(now_ms);
        return;
    }
    if (!engaged_) return;
    tuning_ = Sanitize(tuning);
    UpdateFade(now_ms);

    if (last_target_ms_ > 0 && tuning_.hold_ms >= 0 &&
        now_ms - last_target_ms_ > tuning_.hold_ms) {
        End(now_ms);
    }
}

void AimAssist::UpdateFade(std::int64_t now_ms) {
    if (!engaged_) return;
    if (pursuing_) {
        fade_weight_ = 1.0f;
        return;
    }
    if (!handover_) {
        fade_weight_ = 0.0f;
        return;
    }
    const float duration = static_cast<float>((std::max)(10, tuning_.humanize_ms));
    const float u = static_cast<float>(now_ms - handover_start_ms_) / duration;
    fade_weight_ = fade_.WeightAt(u);
    if (u >= 1.0f) fade_weight_ = 0.0f;
}

void AimAssist::SubmitPendingTarget(std::int64_t now_ms, float gain_override) {
    if (!have_pending_target_) return;
    std::int64_t capture_us = SessionTimeUs(pending_capture_ms_);
    // A deferred target is only handed to the planner when we submit it; using
    // its old frame receipt would place it behind already committed output.
    std::int64_t receipt_us = SessionTimeUs(now_ms);
    // Pump advances the controller to the end of the committed 32 ms block,
    // which can be a few ms ahead of the wall clock. ABCurves rejects or holds
    // back receipts older than already committed output; place the submission
    // at the next uncommitted planner time instead of behind its clock.
    const std::int64_t committed_us = session_.PlannerTimeUs();
    if (receipt_us < committed_us) {
        const std::int64_t delta_us = committed_us - receipt_us;
        receipt_us = committed_us;
        // Preserve real capture->receipt age when receipt is clamped to planner
        // time (planner commit can run ahead of wall-clock session time).
        // Keep capture_us==0 sentinel (session start / unknown) untouched.
        if (capture_us > 0) {
            capture_us += delta_us;
            if (capture_us > receipt_us) capture_us = receipt_us;
        }
    }
    if (receipt_us < capture_us) receipt_us = capture_us;

    // Strength is a proportional target in the absolute frame. Anchor on the
    // planner's current virtual position, because that is where the next
    // committed plan starts. Scaling rendered reports instead would
    // desynchronise the planner from the camera.
    float anchor_x = 0.0f;
    float anchor_y = 0.0f;
    session_.PositionAt(session_.PlannerTimeUs(), &anchor_x, &anchor_y);
    // The preset strength shapes the first flick of an acquisition. Once that
    // flick has been committed, later corrections remove kCorrectionGain of
    // the settled residual so every preset centers without the planner's own
    // overshoot growing into a swing. For a final 1-2 native-count micro
    // residual, keep the full configured gain so the planner receives a whole
    // count to emit instead of an attenuated sub-count that rounds to no move.
    const float configured = static_cast<float>(tuning_.assist_pct) / 100.0f;
    const float ppc = last_pixels_per_count_ > 0.0f ? last_pixels_per_count_ : 0.0f;
    const float rem_native = ppc > 0.0f ? (last_radius_px_ / ppc) : (last_radius_px_ > 0.0f ? 1000.0f : 0.0f);
    float gain = have_submitted_target_
        ? ((rem_native > 2.0f) ? kCorrectionGain : configured)
        : configured;
    if (gain_override >= 0.0f) gain = gain_override;
    float aim_x = anchor_x + gain * (pending_target_x_ - anchor_x);
    float aim_y = anchor_y + gain * (pending_target_y_ - anchor_y);


    if (!session_.SubmitAbsolute(aim_x, aim_y, capture_us, receipt_us)) {
        status_ = session_.Status();
        return;
    }
    planner_has_target_ = true;
    have_submitted_target_ = true;
    submitted_target_x_ = pending_target_x_;
    submitted_target_y_ = pending_target_y_;
    last_submit_ms_ = now_ms;
    last_target_x_ = aim_x;
    last_target_y_ = aim_y;
    ++diag_replans_;
    NoteSessionSuccess();
}

void AimAssist::SubmitLoss(const AimObservation& observation) {
    if (!planner_has_target_) return;
    std::int64_t capture_us = SessionTimeUs(observation.capture_ms);
    std::int64_t receipt_us = SessionTimeUs(observation.receipt_ms);
    const std::int64_t committed_us = session_.PlannerTimeUs();
    if (receipt_us < committed_us) {
        const std::int64_t delta_us = committed_us - receipt_us;
        receipt_us = committed_us;
        if (capture_us > 0) {
            capture_us += delta_us;
            if (capture_us > receipt_us) capture_us = receipt_us;
        }
    }
    if (receipt_us < capture_us) receipt_us = capture_us;
    if (session_.SubmitUnavailable(capture_us, receipt_us)) {
        planner_has_target_ = false;
        NoteSessionSuccess();
    } else {
        status_ = session_.Status();
    }
}

// A rejected frame is transient: the controller keeps running and the next
// accepted frame recovers. Do not leave the old error text in the UI/log.
AimAssist::DiagCounters AimAssist::TakeDiagCounters() {
    DiagCounters c;
    c.jumps = diag_jumps_;
    c.max_dy = diag_max_dy_;
    c.max_dy_clamped = diag_max_dy_clamped_;
    c.replans = diag_replans_;
    diag_jumps_ = 0;
    diag_max_dy_ = 0.0f;
    diag_max_dy_clamped_ = 0.0f;
    diag_replans_ = 0;
    return c;
}

void AimAssist::NoteSessionSuccess() {
    if (status_.find("rejected") == std::string::npos &&
        status_.find("failed") == std::string::npos &&
        status_.find("exceeded") == std::string::npos &&
        status_.find("partial") == std::string::npos &&
        status_.find("without a controller") == std::string::npos)
        return;
    status_ = "ABCurves: engaged · model " + std::to_string(tuning_.model_ms) + " ms";
}

void AimAssist::Pump(std::int64_t now_ms, int pending_reports, const AimAssistTuning& tuning,
                     const AimPushFn& push) {
    if (!engaged_) return;
    pending_reports_ = pending_reports;
    tuning_ = Sanitize(tuning);
    if (pursuing_ && tuning_.assist_pct <= 0) return;

    // The hand-over window is a settle period: the planner has been told the
    // target is unavailable and queued reports are allowed to finish. Release
    // once the window has elapsed and the output queue is empty.
    if (handover_) {
        const bool expired = now_ms - handover_start_ms_ >= tuning_.humanize_ms;
        if (expired && pending_reports == 0) {
            handover_ = false;
            fade_weight_ = 0.0f;
            status_ = "ABCurves: on target";
        }
    }

    // Generate just in time. The planner's numerical clock must not run ahead
    // of real session time: a fresh observation's capture must still fall in
    // the retained trajectory history.
    if (session_.PlannerTimeUs() > SessionTimeUs(now_ms)) return;

    session_.SetRadiansPerNativeCount(NativeRadiansPerCount(tuning_.sens));

    const abc_sample* samples = nullptr;
    std::uint32_t count = 0;
    abc_segment_metadata metadata{};
    if (!session_.NextSegment(&samples, &count, &metadata)) {
        status_ = session_.Status();
        return;
    }
    if (!samples || count == 0) return;

    const abc_report* reports = nullptr;
    std::uint32_t report_count = 0;
    if (!session_.RenderSegment(samples, count, metadata, &reports, &report_count)) {
        status_ = session_.Status();
        return;
    }
    if (!reports || report_count != count) {
        status_ = "ABCurves: renderer/sample count mismatch";
        return;
    }
    NoteSessionSuccess();

    for (std::uint32_t i = 0; i < count; ++i) {
        const abc_sample& sample = samples[i];
        // The Renderer and ABCurves use X right/Y up. MAKCU screen counts use
        // Y down, so the device report is the only place that flips the axis.
        // The rendered trajectory is executed 1:1: no scaling or clamping.
        int dx = reports[i].dx;
        int dy = -reports[i].dy;

        std::int64_t due_ms = begin_ms_ + sample.timestamp_us / 1000;
        if (due_ms < now_ms) due_ms = now_ms;

        // While pursuing, keep every 1 ms slot so the Renderer texture keeps
        // its timing. While waiting on target, only forward real movement;
        // zero samples still advanced the planner/Renderer clocks above.
        const bool moving = dx != 0 || dy != 0;
        if (!pursuing_ && !moving) continue;

        // Never drop moving samples after NextSegment/RenderSegment consumed them:
        // that desyncs planner state from actual mouse motion and causes bursts.
        if (push) push(due_ms, dx, dy);
        if (moving) {
            ++reports_;
            last_motion_ms_ = now_ms;
        }
    }
}

bool AimAssist::PixelToCommon(const AimObservation& observation, float error_x_px,
                              float error_y_px, float* common_x, float* common_y) const {
    if (!common_x || !common_y) return false;

    double scale_x = 0.0;
    double scale_y = 0.0;
    if (!PixelScale(observation, &scale_x, &scale_y)) return false;

    // Relative error from the image centre; Y is up in ABCurves coordinates.
    const double x = static_cast<double>(error_x_px) * scale_x;
    const double y = -static_cast<double>(error_y_px) * scale_y;

    // Yaw-first camera decomposition. This is the calibration guide's
    // recommendation for diagonal targets; near the centre it reduces to the
    // independent small-angle components.
    const double yaw = std::atan(x);
    const double pitch = std::atan2(y, std::sqrt(1.0 + x * x));

    *common_x = static_cast<float>(yaw / kCommonRadians);
    *common_y = static_cast<float>(pitch / kCommonRadians);
    return true;
}

float AimAssist::PixelsPerCount(const AimObservation& observation) const {
    if (tuning_.sens <= 0.0f) return 0.0f;
    double scale_x = 0.0;
    double scale_y = 0.0;
    if (!PixelScale(observation, &scale_x, &scale_y)) return 0.0f;
    const double degrees_per_pixel = std::atan(scale_x) * 180.0 / kPi;
    const double counts_per_pixel =
        degrees_per_pixel / (static_cast<double>(kDegreesPerCountAtSensOne) *
                             static_cast<double>(tuning_.sens));
    if (!(counts_per_pixel > 1e-9)) return 0.0f;
    return static_cast<float>(1.0 / counts_per_pixel);
}

std::int64_t AimAssist::SessionTimeUs(std::int64_t ms) const {
    if (ms <= begin_ms_) return 0;
    return (ms - begin_ms_) * 1000;
}

} // namespace cb
