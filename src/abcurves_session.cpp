#include "abcurves_session.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <string>

#include "abcurves_lib.hpp"
#include "abcurves_profile.hpp"

namespace cb {
namespace {

double ClampGain(double gain) {
    if (!(gain > 1e-12) || !std::isfinite(gain)) return 0.0004886928765656136;
    return gain;
}

// The planner retains several hundred milliseconds of history. Two seconds
// covers the UI's 300 ms latency plus scheduling jitter and keeps the lookup
// cheap (about 2k points per engagement).
constexpr std::int64_t kTrajectoryRetentionUs = 2000000;

// Prewarm plans the first ~128 ms before the live clock starts. That covers the
// model's initial reaction delay, so the first engagement executes only native
// inference that has already run once.
constexpr int kPrewarmSegments = 8;

} // namespace

AbcurvesSession::~AbcurvesSession() {
    Shutdown();
}

bool AbcurvesSession::Init(AbcurvesLib* lib, const char* profile_path, int model_ms,
                           std::string* error) {
    Shutdown();
    lib_ = lib;
    if (!lib_ || !lib_->Ready()) {
        status_ = "ABCurves: library not loaded";
        if (error) *error = status_;
        return false;
    }

    LoadProfile(profile_path);
    if (!EnsureModel(model_ms, error)) return false;

    if (!CreateRenderer(error)) {
        Shutdown();
        return false;
    }

    Prewarm();
    status_ = "ABCurves: ready · " + profile_status_;
    if (error) error->clear();
    return true;
}

void AbcurvesSession::Shutdown() {
    DestroyAll();
    lib_ = nullptr;
    prewarmed_ = false;
    status_ = "ABCurves: idle";
    profile_status_ = "profile: none";
    profile_embedded_ = true;
}

bool AbcurvesSession::EnsureModel(int model_ms, std::string* error) {
    if (!lib_ || !lib_->Ready()) {
        status_ = "ABCurves: library not loaded";
        if (error) *error = status_;
        return false;
    }
    if (model_ms != 8 && model_ms != 16 && model_ms != 32) model_ms = 16;
    if (model_ && model_ms_ == model_ms) return true;
    if (Active()) {
        status_ = "ABCurves: cannot change model during an engagement";
        if (error) *error = status_;
        return false;
    }

    if (model_) {
        lib_->api().model_release(model_);
        model_ = 0;
    }

    const abc_status loaded =
        lib_->api().model_load_embedded(static_cast<std::uint32_t>(model_ms), &model_);
    if (loaded != ABC_OK) {
        model_ = 0;
        SetError("model load failed", loaded);
        if (error) *error = status_;
        return false;
    }

    abc_model_info info{};
    info.struct_size = sizeof(info);
    const abc_status queried = lib_->api().model_get_info(model_, &info);
    if (queried != ABC_OK || info.commitment_ms != static_cast<std::uint32_t>(model_ms)) {
        SetError("model query failed", queried);
        lib_->api().model_release(model_);
        model_ = 0;
        if (error) *error = status_;
        return false;
    }

    model_ms_ = model_ms;
    // A new model has fresh inference workspaces. Warm them now, while no live
    // stream depends on the numerical clock.
    if (renderer_) Prewarm();
    status_ = "ABCurves: model " + std::to_string(model_ms_) + " ms ready";
    if (error) error->clear();
    return true;
}

bool AbcurvesSession::Begin(std::uint64_t seed, std::string* error,
                            std::int64_t max_age_us) {
    if (!Ready()) {
        status_ = "ABCurves: cannot begin without model and renderer";
        if (error) *error = status_;
        return false;
    }
    DestroySession();

    abc_planner_options planner_options{};
    planner_options.struct_size = sizeof(planner_options);
    abc_status status =
        lib_->api().planner_options_init(&planner_options, sizeof(planner_options));
    if (status != ABC_OK) {
        SetError("planner options failed", status);
        if (error) *error = status_;
        return false;
    }
    planner_options.seed = seed;
    planner_options.initial_position = abc_vec2{ 0.0, 0.0 };
    // Upstream default: no external initialization prefix. The planner starts
    // from rest and derives its own history from the observations.
    planner_options.history = nullptr;
    planner_options.history_count = 0;

    status = lib_->api().planner_create(model_, &planner_options, &planner_);
    if (status != ABC_OK) {
        SetError("planner create failed", status);
        DestroySession();
        if (error) *error = status_;
        return false;
    }

    abc_segment_options segment_options{};
    segment_options.struct_size = sizeof(segment_options);
    status = lib_->api().segment_options_init(&segment_options, sizeof(segment_options));
    if (status != ABC_OK) {
        SetError("segment options failed", status);
        DestroySession();
        if (error) *error = status_;
        return false;
    }
    // Receipts are the only truthful clock: the OBS transport carries no
    // capture timestamp, so capture is estimated from receipt minus latency and
    // can step backward when the operator moves that slider. Relative
    // observations are resolved at the receipt-time virtual position; the
    // absolute path in AimAssist uses capture only to look up planner history.
    segment_options.ordering = ABC_ORDER_CALLER;
    if (max_age_us < -1) max_age_us = -1;
    if (max_age_us > 2000000) max_age_us = 2000000;
    segment_options.max_age_us = max_age_us;

    status = lib_->api().segment_create(planner_, &segment_options, &controller_);
    if (status != ABC_OK) {
        SetError("segment controller failed", status);
        DestroySession();
        if (error) *error = status_;
        return false;
    }

    std::uint64_t required = 0;
    if (lib_->api().segment_required_capacity(controller_, &required) == ABC_OK) {
        if (required > samples_.size()) samples_.resize(static_cast<std::size_t>(required));
    }
    if (samples_.size() < 64) samples_.resize(64);
    reports_.resize(samples_.size());

    status = lib_->api().renderer_reset(renderer_, seed);
    if (status != ABC_OK) {
        SetError("renderer reset failed", status);
        DestroySession();
        if (error) *error = status_;
        return false;
    }

    virtual_us_ = 0;
    last_capture_us_ = -1;
    trajectory_.clear();
    status_ = "ABCurves: engaged";
    if (error) error->clear();
    return true;
}

void AbcurvesSession::End() {
    DestroySession();
    status_ = "ABCurves: idle";
}

bool AbcurvesSession::Submit(float common_x, float common_y, std::int64_t capture_us,
                             std::int64_t receipt_us) {
    return SubmitObservation(ABC_TARGET_RELATIVE, true, common_x, common_y, capture_us,
                             receipt_us);
}

bool AbcurvesSession::SubmitAbsolute(float common_x, float common_y,
                                     std::int64_t capture_us, std::int64_t receipt_us) {
    return SubmitObservation(ABC_TARGET_ABSOLUTE, true, common_x, common_y, capture_us,
                             receipt_us);
}

bool AbcurvesSession::SubmitUnavailable(std::int64_t capture_us, std::int64_t receipt_us) {
    return SubmitObservation(ABC_TARGET_RELATIVE, false, 0.0f, 0.0f, capture_us,
                             receipt_us);
}

bool AbcurvesSession::SubmitObservation(std::uint32_t kind, bool available, float common_x,
                                        float common_y, std::int64_t capture_us,
                                        std::int64_t receipt_us) {
    if (!controller_) {
        status_ = "ABCurves: observation without a controller";
        return false;
    }
    if (capture_us < 0) capture_us = 0;
    // At engagement start the estimated capture is still before session zero,
    // so several consecutive frames collapse to timestamp 0. The controller
    // treats equal capture fingerprints as duplicates and the UI then reports
    // rejections even though the session is healthy. The planner has no
    // position history before zero, so ordering those frames on the boundary
    // is equivalent and keeps every observation distinct. Genuinely older
    // timestamps are left alone: the controller must still reject stale or
    // out-of-order input instead of silently re-dating it.
    if (capture_us == 0 && last_capture_us_ >= 0)
        capture_us = last_capture_us_ + 1;
    else if (capture_us == last_capture_us_)
        capture_us = last_capture_us_ + 1;
    if (receipt_us < capture_us) receipt_us = capture_us;

    abc_target_observation observation{};
    observation.struct_size = sizeof(observation);
    observation.kind = kind;
    observation.availability = available ? ABC_TARGET_AVAILABLE : ABC_TARGET_UNAVAILABLE;
    observation.capture_time_us = capture_us;
    observation.receipt_time_us = receipt_us;
    observation.value = abc_vec2{ common_x, common_y };

    const abc_status status =
        lib_->api().segment_submit_observation(controller_, &observation);
    if (status != ABC_OK) {
        SetError("observation rejected", status);
        return false;
    }
    last_capture_us_ = capture_us;
    ClearTransientStatus();
    return true;
}

void AbcurvesSession::ClearTransientStatus() {
    if (status_.find("rejected") != std::string::npos ||
        status_.find("failed") != std::string::npos ||
        status_.find("exceeded") != std::string::npos ||
        status_.find("partial") != std::string::npos)
        status_ = "ABCurves: engaged";
}

AbcurvesSession::Diagnostics AbcurvesSession::GetDiagnostics() const {
    Diagnostics out;
    if (!controller_ || !lib_ || !lib_->Ready()) return out;

    abc_segment_diagnostics raw{};
    raw.struct_size = sizeof(raw);
    const abc_status status = lib_->api().segment_get_diagnostics(controller_, &raw);
    if (status != ABC_OK) return out;

    out.valid = true;
    out.pending = raw.pending_observations;
    out.last_rejection = raw.last_rejection;
    out.accepted = raw.accepted_observations;
    out.rejected = raw.rejected_observations;
    out.stale = raw.stale_observations;
    out.out_of_order = raw.out_of_order_observations;
    out.duplicates = raw.duplicate_observations;
    out.last_age_us = raw.last_observation_age_us;
    return out;
}

bool AbcurvesSession::NextSegment(const abc_sample** samples, std::uint32_t* count,
                                  abc_segment_metadata* metadata) {
    if (samples) *samples = nullptr;
    if (count) *count = 0;
    if (!controller_ || !metadata) return false;
    if (samples_.size() < 64) samples_.resize(64);

    metadata->struct_size = sizeof(*metadata);
    std::uint64_t written = 0;
    const abc_status status =
        lib_->api().segment_next(controller_, samples_.data(), samples_.size(), &written,
                                 metadata);
    if (status != ABC_OK) {
        SetError("segment generation failed", status);
        return false;
    }
    if (written > samples_.size()) {
        status_ = "ABCurves: segment exceeded sample buffer";
        return false;
    }
    if (metadata->end_timestamp_us > virtual_us_)
        virtual_us_ = metadata->end_timestamp_us;

    AppendTrajectory(samples_.data(), static_cast<std::uint32_t>(written));
    if (samples) *samples = samples_.data();
    if (count) *count = static_cast<std::uint32_t>(written);
    return true;
}

void AbcurvesSession::AppendTrajectory(const abc_sample* samples, std::uint32_t count) {
    if (!samples) return;
    for (std::uint32_t i = 0; i < count; ++i) {
        TrajectoryPoint point;
        point.timestamp_us = samples[i].timestamp_us;
        point.x = static_cast<float>(samples[i].position.x);
        point.y = static_cast<float>(samples[i].position.y);
        trajectory_.push_back(point);
    }
    PruneTrajectory();
}

void AbcurvesSession::PruneTrajectory() {
    const std::int64_t cutoff = virtual_us_ - kTrajectoryRetentionUs;
    while (!trajectory_.empty() && trajectory_.front().timestamp_us < cutoff)
        trajectory_.pop_front();
}

bool AbcurvesSession::PositionAt(std::int64_t timestamp_us, float* x, float* y) const {
    if (!x || !y) return false;
    if (trajectory_.empty()) {
        // The planner's initial position is the configured origin.
        *x = 0.0f;
        *y = 0.0f;
        return true;
    }
    if (timestamp_us < trajectory_.front().timestamp_us) {
        *x = 0.0f;
        *y = 0.0f;
        return true;
    }
    auto it = std::upper_bound(
        trajectory_.begin(), trajectory_.end(), timestamp_us,
        [](std::int64_t time, const TrajectoryPoint& point) {
            return time < point.timestamp_us;
        });
    if (it == trajectory_.begin()) {
        *x = it->x;
        *y = it->y;
        return true;
    }
    --it;
    *x = it->x;
    *y = it->y;
    return true;
}

bool AbcurvesSession::RenderSegment(const abc_sample* samples, std::uint32_t count,
                                    const abc_segment_metadata& metadata,
                                    const abc_report** reports,
                                    std::uint32_t* report_count) {
    if (reports) *reports = nullptr;
    if (report_count) *report_count = 0;
    if (!renderer_ || !samples || count == 0) return false;

    reports_.resize(count);
    std::uint64_t written = 0;
    const abc_status status = lib_->api().segment_render(
        renderer_, samples, count, &metadata, ClampGain(radians_per_native_count_),
        reports_.data(), reports_.size(), &written);
    if (status != ABC_OK) {
        SetError("segment render failed", status);
        return false;
    }
    if (written != count) {
        status_ = "ABCurves: renderer returned a partial segment";
        return false;
    }
    if (reports) *reports = reports_.data();
    if (report_count) *report_count = count;
    return true;
}

bool AbcurvesSession::LoadProfile(const char* path) {
    for (int i = 0; i < 256; ++i) {
        profile_[static_cast<size_t>(i)].dx = abcurves_profile::kProfile256[i][0];
        profile_[static_cast<size_t>(i)].dy = abcurves_profile::kProfile256[i][1];
    }
    profile_embedded_ = true;
    profile_status_ = "profile: embedded 256-report sample";
    if (!path || !*path) return true;

    std::ifstream file(path, std::ios::binary);
    if (!file) return true;

    char magic[4] = {};
    unsigned char header[4] = {};
    file.read(magic, 4);
    file.read(reinterpret_cast<char*>(header), 4);
    if (!file || std::memcmp(magic, "CBP1", 4) != 0) {
        profile_status_ = "profile: invalid file, using embedded sample";
        return true;
    }
    const unsigned version = header[0] | (static_cast<unsigned>(header[1]) << 8);
    const unsigned count = header[2] | (static_cast<unsigned>(header[3]) << 8);
    if (version != 1 || count != 256) {
        profile_status_ = "profile: unsupported header, using embedded sample";
        return true;
    }

    std::array<abc_report, 256> custom{};
    for (int i = 0; i < 256; ++i) {
        unsigned char bytes[4] = {};
        file.read(reinterpret_cast<char*>(bytes), 4);
        if (!file) {
            profile_status_ = "profile: truncated file, using embedded sample";
            return true;
        }
        custom[static_cast<size_t>(i)].dx =
            static_cast<std::int16_t>(bytes[0] | (static_cast<unsigned>(bytes[1]) << 8));
        custom[static_cast<size_t>(i)].dy =
            static_cast<std::int16_t>(bytes[2] | (static_cast<unsigned>(bytes[3]) << 8));
    }

    profile_ = custom;
    profile_embedded_ = false;
    profile_status_ = std::string("profile: ") + path;
    return true;
}

bool AbcurvesSession::CreateRenderer(std::string* error) {
    if (!lib_ || !lib_->Ready()) {
        status_ = "ABCurves: library not loaded";
        if (error) *error = status_;
        return false;
    }
    if (renderer_) return true;

    abc_status status = lib_->api().renderer_create_embedded(&renderer_);
    if (status != ABC_OK) {
        renderer_ = 0;
        SetError("renderer create failed", status);
        if (error) *error = status_;
        return false;
    }
    status = lib_->api().renderer_set_profile(
        renderer_, profile_.data(), static_cast<std::uint64_t>(profile_.size()));
    if (status != ABC_OK) {
        SetError("renderer profile rejected", status);
        lib_->api().renderer_destroy(renderer_);
        renderer_ = 0;
        if (error) *error = status_;
        return false;
    }
    return true;
}

bool AbcurvesSession::Prewarm() {
    prewarmed_ = false;
    if (!lib_ || !lib_->Ready() || !model_ || !renderer_) return false;

    abc_planner_handle planner = 0;
    abc_segment_handle controller = 0;
    abc_planner_options planner_options{};
    planner_options.struct_size = sizeof(planner_options);
    if (lib_->api().planner_options_init(&planner_options, sizeof(planner_options)) !=
        ABC_OK)
        return false;
    planner_options.seed = 7;
    planner_options.initial_position = abc_vec2{ 0.0, 0.0 };
    planner_options.history = nullptr;
    planner_options.history_count = 0;
    if (lib_->api().planner_create(model_, &planner_options, &planner) != ABC_OK)
        return false;

    abc_segment_options segment_options{};
    segment_options.struct_size = sizeof(segment_options);
    if (lib_->api().segment_options_init(&segment_options, sizeof(segment_options)) !=
        ABC_OK) {
        lib_->api().planner_destroy(planner);
        return false;
    }
    segment_options.ordering = ABC_ORDER_CALLER;
    segment_options.max_age_us = 350000;
    if (lib_->api().segment_create(planner, &segment_options, &controller) != ABC_OK) {
        lib_->api().planner_destroy(planner);
        return false;
    }

    bool ok = lib_->api().renderer_reset(renderer_, 7) == ABC_OK;
    if (ok) {
        abc_target_observation observation{};
        observation.struct_size = sizeof(observation);
        observation.kind = ABC_TARGET_ABSOLUTE;
        observation.availability = ABC_TARGET_AVAILABLE;
        observation.capture_time_us = 0;
        observation.receipt_time_us = 0;
        observation.value = abc_vec2{ 16.0, 0.0 };
        lib_->api().segment_submit_observation(controller, &observation);
    }

    std::vector<abc_sample> samples(64);
    std::vector<abc_report> reports(64);
    for (int segment = 0; ok && segment < kPrewarmSegments; ++segment) {
        abc_segment_metadata metadata{};
        metadata.struct_size = sizeof(metadata);
        std::uint64_t written = 0;
        if (lib_->api().segment_next(controller, samples.data(), samples.size(), &written,
                                     &metadata) != ABC_OK ||
            written == 0 || written > samples.size()) {
            ok = false;
            break;
        }
        if (reports.size() < samples.size()) reports.resize(samples.size());
        std::uint64_t rendered = 0;
        if (lib_->api().segment_render(renderer_, samples.data(), written, &metadata,
                                       ClampGain(radians_per_native_count_),
                                       reports.data(), reports.size(), &rendered) != ABC_OK ||
            rendered != written) {
            ok = false;
        }
    }

    lib_->api().segment_destroy(controller);
    lib_->api().planner_destroy(planner);
    // Leave the Renderer at a clean stream boundary; Begin() resets it again.
    if (lib_->api().renderer_reset(renderer_, 7) != ABC_OK) ok = false;
    prewarmed_ = ok;
    return ok;
}

void AbcurvesSession::DestroySession() {
    if (controller_ && lib_ && lib_->Ready()) {
        lib_->api().segment_destroy(controller_);
    }
    controller_ = 0;
    if (planner_ && lib_ && lib_->Ready()) {
        lib_->api().planner_destroy(planner_);
    }
    planner_ = 0;
    virtual_us_ = 0;
    last_capture_us_ = -1;
    trajectory_.clear();
}

void AbcurvesSession::DestroyAll() {
    if (renderer_ && lib_ && lib_->Ready()) {
        lib_->api().renderer_destroy(renderer_);
    }
    renderer_ = 0;
    DestroySession();
    if (model_ && lib_ && lib_->Ready()) {
        lib_->api().model_release(model_);
    }
    model_ = 0;
    model_ms_ = 0;
}

void AbcurvesSession::SetError(const char* what, abc_status status) {
    status_ = std::string("ABCurves: ") + what;
    if (lib_ && lib_->Ready()) {
        status_ += ": ";
        status_ += lib_->ErrorText(status);
    }
}

} // namespace cb
