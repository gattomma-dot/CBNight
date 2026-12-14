#include "aim_assist.hpp"

#include <algorithm>
#include <cmath>

namespace cb {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kCommonRadians = 0.0003509487083280618;
constexpr float kDegreesPerCountAtSensOne = 0.07f;
constexpr int kLowWaterReports = 4;

float ClampF(float value, float low, float high) {
    return value < low ? low : (value > high ? high : value);
}

int ClampI(int value, int low, int high) {
    return value < low ? low : (value > high ? high : value);
}

AimAssistTuning Sanitize(AimAssistTuning tuning) {
    if (tuning.model_ms != 8 && tuning.model_ms != 16 && tuning.model_ms != 32)
        tuning.model_ms = 16;
    tuning.humanize_ms = ClampI(tuning.humanize_ms, 1, 2000);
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
    assist_active_ = false;
    on_target_ = false;
    have_target_ = false;
    planner_has_target_ = false;
    fade_weight_ = 0.0f;
    committed_.clear();
    tracker_.Reset();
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

    const std::uint64_t seed = NextSeed(now_ms);
    std::string detail;
    if (!session_.Begin(seed, &detail)) {
        status_ = detail;
        return false;
    }

    fade_.Start(seed);
    session_.SetRadiansPerNativeCount(NativeRadiansPerCount(tuning_.sens));

    engaged_ = true;
    assist_active_ = true;
    on_target_ = false;
    have_target_ = false;
    planner_has_target_ = false;
    fade_weight_ = 1.0f;
    begin_ms_ = now_ms;
    last_target_ms_ = now_ms;
    last_error_x_ = 0.0f;
    last_error_y_ = 0.0f;
    committed_.clear();
    tracker_.Reset();
    status_ = "ABCurves: engaged · model " + std::to_string(tuning_.model_ms) + " ms";
    return true;
}

void AimAssist::End(std::int64_t now_ms) {
    (void)now_ms;
    session_.End();
    engaged_ = false;
    assist_active_ = false;
    on_target_ = false;
    have_target_ = false;
    planner_has_target_ = false;
    fade_weight_ = 0.0f;
    committed_.clear();
    tracker_.Reset();
    status_ = "ABCurves: idle";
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
        // Starting inside the deadband would lock the mouse for a fade window
        // without needing any correction. Wait until the target leaves it.
        if (tuning_.deadband_px > 0.0f) {
            const float radius = std::sqrt(observation.error_x_px * observation.error_x_px +
                                           observation.error_y_px * observation.error_y_px);
            if (radius <= tuning_.deadband_px) return;
        }
        if (!StartEngagement(now_ms, tuning_)) return;
    }

    session_.SetRadiansPerNativeCount(NativeRadiansPerCount(tuning_.sens));
    UpdateFade(now_ms);

    // After the hand-over the engagement stays alive while the target remains
    // in the FOV, but no further observations are submitted. Feeding a session
    // whose planner is no longer being pumped would only fill the pending
    // observation queue; the bind release or a real target loss ends it.
    if (!assist_active_) {
        if (observation.found) last_target_ms_ = now_ms;
        return;
    }

    if (!observation.found) {
        if (have_target_) {
            SubmitLoss(observation);
            have_target_ = false;
        }
        return;
    }

    if (!have_target_) {
        have_target_ = true;
        on_target_ = false;
        planner_has_target_ = false;
        tracker_.Reset();
    }
    last_target_ms_ = now_ms;

    // Target motion is estimated from consecutive detections. Our own assist
    // moves the crosshair between frames, so the tracker receives the committed
    // camera delta and adds it back before differencing; otherwise a stationary
    // target looks like it is running away from the crosshair.
    PruneCommitted(now_ms);
    const float pixels_per_count = PixelsPerCount(observation);
    float camera_dx_px = 0.0f;
    float camera_dy_px = 0.0f;
    if (tracker_.have && pixels_per_count > 0.0f &&
        observation.capture_ms > tracker_.last_ms) {
        float camera_dx = 0.0f;
        float camera_dy = 0.0f;
        for (const CommittedReport& report : committed_) {
            if (report.due_ms > tracker_.last_ms &&
                report.due_ms <= observation.capture_ms) {
                camera_dx += static_cast<float>(report.dx);
                camera_dy += static_cast<float>(report.dy);
            }
        }
        camera_dx_px = camera_dx * pixels_per_count;
        camera_dy_px = camera_dy * pixels_per_count;
    }
    tracker_.Update(observation.capture_ms, observation.error_x_px, observation.error_y_px,
                    camera_dx_px, camera_dy_px);

    const float latency = static_cast<float>(tuning_.latency_ms);
    float predicted_x = observation.error_x_px + tracker_.vx * latency;
    float predicted_y = observation.error_y_px + tracker_.vy * latency;

    // ABCurves plans from its virtual position, which already contains the
    // reports queued since this frame was captured. Subtract that future
    // movement so the observation is not counted twice.
    if (pixels_per_count > 0.0f) {
        float committed_x = 0.0f;
        float committed_y = 0.0f;
        for (const CommittedReport& report : committed_) {
            if (report.due_ms > observation.capture_ms) {
                committed_x += static_cast<float>(report.dx);
                committed_y += static_cast<float>(report.dy);
            }
        }
        predicted_x -= committed_x * pixels_per_count;
        predicted_y -= committed_y * pixels_per_count;
    }

    const float limit = static_cast<float>((std::max)(observation.frame_w, observation.frame_h));
    if (limit > 0.0f) {
        predicted_x = ClampF(predicted_x, -limit, limit);
        predicted_y = ClampF(predicted_y, -limit, limit);
    }
    last_error_x_ = predicted_x;
    last_error_y_ = predicted_y;

    // Angular deadband with hysteresis. Entering the inner circle stops
    // pursuit explicitly; leaving the outer circle resumes it.
    const float deadband = tuning_.deadband_px;
    const float hysteresis = (std::max)(deadband, tuning_.hysteresis_px);
    const float radius = std::sqrt(predicted_x * predicted_x + predicted_y * predicted_y);
    if (deadband > 0.0f) {
        if (!on_target_ && radius <= deadband) {
            on_target_ = true;
            SubmitLoss(observation);
        } else if (on_target_ && radius >= hysteresis) {
            on_target_ = false;
        }
    } else {
        on_target_ = false;
    }
    if (on_target_) return;

    SubmitObservation(observation, predicted_x, predicted_y, now_ms);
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
    const float duration = static_cast<float>((std::max)(1, tuning_.humanize_ms));
    const float u = static_cast<float>(now_ms - begin_ms_) / duration;
    fade_weight_ = fade_.WeightAt(u);
    if (u >= 1.0f) {
        fade_weight_ = 0.0f;
        if (assist_active_) {
            assist_active_ = false;
            status_ = "ABCurves: hand-over complete";
        }
    }
}

void AimAssist::SubmitObservation(const AimObservation& observation, float error_x_px,
                                  float error_y_px, std::int64_t now_ms) {
    (void)now_ms;
    float common_x = 0.0f;
    float common_y = 0.0f;
    if (!PixelToCommon(observation, error_x_px, error_y_px, &common_x, &common_y)) {
        status_ = "ABCurves: invalid pixel calibration";
        return;
    }
    const std::int64_t capture_us = SessionCaptureUs(observation.capture_ms);
    const std::int64_t receipt_us = SessionReceiptUs(observation.receipt_ms);
    if (session_.Submit(common_x, common_y, capture_us, receipt_us)) {
        planner_has_target_ = true;
    } else {
        status_ = session_.Status();
    }
}

void AimAssist::SubmitLoss(const AimObservation& observation) {
    if (!planner_has_target_) return;
    const std::int64_t capture_us = SessionCaptureUs(observation.capture_ms);
    const std::int64_t receipt_us = SessionReceiptUs(observation.receipt_ms);
    if (session_.SubmitUnavailable(capture_us, receipt_us)) {
        planner_has_target_ = false;
    } else {
        status_ = session_.Status();
    }
}

void AimAssist::Pump(std::int64_t now_ms, int pending_reports, const AimAssistTuning& tuning,
                     const AimPushFn& push) {
    if (!engaged_ || !assist_active_ || !session_.Active()) return;
    tuning_ = Sanitize(tuning);
    if (pending_reports > kLowWaterReports) return;
    if (tuning_.assist_pct <= 0) return;

    PruneCommitted(now_ms);
    session_.SetRadiansPerNativeCount(NativeRadiansPerCount(tuning_.sens));

    const abc_sample* samples = nullptr;
    std::uint32_t count = 0;
    abc_segment_metadata metadata{};
    if (!session_.NextSegment(&samples, &count, &metadata)) {
        status_ = session_.Status();
        return;
    }
    if (!samples || count == 0) return;

    const float duration = static_cast<float>((std::max)(1, tuning_.humanize_ms));
    const float assist_gain = static_cast<float>(tuning_.assist_pct) / 100.0f;

    for (std::uint32_t i = 0; i < count; ++i) {
        const abc_sample& sample = samples[i];
        const std::int64_t sample_ms = begin_ms_ + sample.timestamp_us / 1000;
        const float u = static_cast<float>(sample_ms - begin_ms_) / duration;
        const float weight = fade_.WeightAt(u) * assist_gain;
        if (weight <= 0.0005f) break;

        int dx = 0;
        int dy = 0;
        if (!session_.RenderStep(static_cast<float>(sample.displacement.x),
                                 static_cast<float>(sample.displacement.y), weight, &dx, &dy)) {
            status_ = session_.Status();
            break;
        }

        // The Renderer and ABCurves use X right/Y up. MAKCU screen counts use
        // Y down, so the device report is the only place that flips the axis.
        dy = -dy;
        if (tuning_.max_step > 0) {
            dx = ClampI(dx, -tuning_.max_step, tuning_.max_step);
            dy = ClampI(dy, -tuning_.max_step, tuning_.max_step);
        }

        std::int64_t due_ms = sample_ms;
        if (due_ms < now_ms) due_ms = now_ms;
        if (push) push(due_ms, dx, dy);
        if (dx != 0 || dy != 0) {
            Commit(due_ms, dx, dy);
            ++reports_;
        }
    }
}

void AimAssist::PruneCommitted(std::int64_t now_ms) {
    while (!committed_.empty() && committed_.front().due_ms < now_ms - 1000) {
        committed_.pop_front();
    }
}

void AimAssist::Commit(std::int64_t due_ms, int dx, int dy) {
    committed_.push_back(CommittedReport{ due_ms, dx, dy });
}

bool AimAssist::PixelToCommon(const AimObservation& observation, float error_x_px,
                              float error_y_px, float* common_x, float* common_y) const {
    if (!common_x || !common_y) return false;
    if (observation.frame_w <= 0 || observation.frame_h <= 0 ||
        observation.video_hfov_deg <= 0.0f) {
        return false;
    }

    const double hfov = static_cast<double>(observation.video_hfov_deg) * kPi / 180.0;
    const double tan_h = std::tan(hfov * 0.5);
    const double vfov = 2.0 * std::atan(
        (static_cast<double>(observation.frame_h) / static_cast<double>(observation.frame_w)) *
        tan_h);
    const double tan_v = std::tan(vfov * 0.5);

    // Relative error from the image centre; Y is up in ABCurves coordinates.
    const double x = (2.0 * static_cast<double>(error_x_px) /
                      static_cast<double>(observation.frame_w)) * tan_h;
    const double y = (2.0 * -static_cast<double>(error_y_px) /
                      static_cast<double>(observation.frame_h)) * tan_v;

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
    if (observation.frame_w <= 0 || observation.video_hfov_deg <= 0.0f || tuning_.sens <= 0.0f)
        return 0.0f;
    const float degrees_per_pixel =
        observation.video_hfov_deg / static_cast<float>(observation.frame_w);
    const float counts_per_pixel =
        degrees_per_pixel / (kDegreesPerCountAtSensOne * tuning_.sens);
    if (!(counts_per_pixel > 1e-6f)) return 0.0f;
    return 1.0f / counts_per_pixel;
}

std::int64_t AimAssist::SessionCaptureUs(std::int64_t capture_ms) const {
    if (capture_ms <= begin_ms_) return 0;
    return (capture_ms - begin_ms_) * 1000;
}

std::int64_t AimAssist::SessionReceiptUs(std::int64_t receipt_ms) const {
    if (receipt_ms <= begin_ms_) return 0;
    return (receipt_ms - begin_ms_) * 1000;
}

std::uint64_t AimAssist::NextSeed(std::int64_t now_ms) {
    ++engagement_counter_;
    std::uint64_t x = static_cast<std::uint64_t>(now_ms) * 0x9E3779B97F4A7C15ull;
    x ^= engagement_counter_ * 0xBF58476D1CE4E5B9ull;
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBull;
    x ^= x >> 31;
    return x;
}

void AimAssist::TargetTracker::Reset() {
    vx = 0.0f;
    vy = 0.0f;
    last_ms = 0;
    last_x = 0.0f;
    last_y = 0.0f;
    have = false;
}

void AimAssist::TargetTracker::Update(std::int64_t capture_ms, float x_px, float y_px,
                                      float camera_dx_px, float camera_dy_px) {
    if (have && capture_ms > last_ms) {
        const float dt = static_cast<float>(capture_ms - last_ms);
        if (dt <= 100.0f) {
            const float world_x = x_px + camera_dx_px;
            const float world_y = y_px + camera_dy_px;
            const float nvx = ClampF((world_x - last_x) / dt, -3.0f, 3.0f);
            const float nvy = ClampF((world_y - last_y) / dt, -3.0f, 3.0f);
            vx = 0.70f * vx + 0.30f * nvx;
            vy = 0.70f * vy + 0.30f * nvy;
        } else {
            vx = 0.0f;
            vy = 0.0f;
        }
    } else if (!have) {
        vx = 0.0f;
        vy = 0.0f;
    }
    last_ms = capture_ms;
    last_x = x_px;
    last_y = y_px;
    have = true;
}

} // namespace cb
