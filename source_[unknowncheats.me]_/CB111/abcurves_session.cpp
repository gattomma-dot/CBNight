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

    // Prepared 160 x 1 ms displacement prefix. Zero net movement, tiny
    // amplitude: enough to leave the model's idle HOLDING state at engagement
    // start without pushing the first sample in a preferred direction.
    constexpr double kPi = 3.14159265358979323846;
    for (int i = 0; i < static_cast<int>(prefix_.size()); ++i) {
        const double angle = 2.0 * kPi * static_cast<double>(i) /
                             static_cast<double>(prefix_.size());
        prefix_[static_cast<size_t>(i)] =
            abc_vec2{ 0.05 * std::cos(angle), 0.05 * std::sin(angle) };
    }

    if (!CreateRenderer(error)) {
        Shutdown();
        return false;
    }

    status_ = "ABCurves: ready · " + profile_status_;
    if (error) error->clear();
    return true;
}

void AbcurvesSession::Shutdown() {
    DestroyAll();
    lib_ = nullptr;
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
    status_ = "ABCurves: model " + std::to_string(model_ms_) + " ms ready";
    if (error) error->clear();
    return true;
}

bool AbcurvesSession::Begin(std::uint64_t seed, std::string* error) {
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
    planner_options.history = prefix_.data();
    planner_options.history_count = prefix_.size();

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
    segment_options.ordering = ABC_ORDER_LATEST;

    status = lib_->api().segment_create(planner_, &segment_options, &controller_);
    if (status != ABC_OK) {
        SetError("segment controller failed", status);
        DestroySession();
        if (error) *error = status_;
        return false;
    }

    status = lib_->api().renderer_reset(renderer_, seed);
    if (status != ABC_OK) {
        SetError("renderer reset failed", status);
        DestroySession();
        if (error) *error = status_;
        return false;
    }

    manual_res_x_ = 0.0f;
    manual_res_y_ = 0.0f;
    virtual_us_ = 0;
    last_observation_us_ = -1000;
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
    (void)capture_us;
    (void)receipt_us;
    if (!controller_) {
        status_ = "ABCurves: observation without a controller";
        return false;
    }

    const std::int64_t planner_us = ObservationTimeUs();
    abc_target_observation observation{};
    observation.struct_size = sizeof(observation);
    observation.kind = ABC_TARGET_RELATIVE;
    observation.availability = ABC_TARGET_AVAILABLE;
    observation.capture_time_us = planner_us;
    observation.receipt_time_us = planner_us;
    observation.value = abc_vec2{ common_x, common_y };

    const abc_status status =
        lib_->api().segment_submit_observation(controller_, &observation);
    if (status != ABC_OK) {
        SetError("observation rejected", status);
        return false;
    }
    return true;
}

bool AbcurvesSession::SubmitUnavailable(std::int64_t capture_us, std::int64_t receipt_us) {
    (void)capture_us;
    (void)receipt_us;
    if (!controller_) return false;

    const std::int64_t planner_us = ObservationTimeUs();
    abc_target_observation observation{};
    observation.struct_size = sizeof(observation);
    observation.kind = ABC_TARGET_RELATIVE;
    observation.availability = ABC_TARGET_UNAVAILABLE;
    observation.capture_time_us = planner_us;
    observation.receipt_time_us = planner_us;
    observation.value = abc_vec2{ 0.0, 0.0 };

    const abc_status status =
        lib_->api().segment_submit_observation(controller_, &observation);
    if (status != ABC_OK) {
        // A duplicate loss event is harmless; keep the status for diagnostics.
        SetError("target-loss observation rejected", status);
        return false;
    }
    return true;
}

bool AbcurvesSession::NextSegment(const abc_sample** samples, std::uint32_t* count,
                                  abc_segment_metadata* metadata) {
    if (samples) *samples = nullptr;
    if (count) *count = 0;
    if (!controller_ || !metadata) return false;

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
    if (samples) *samples = samples_.data();
    if (count) *count = static_cast<std::uint32_t>(written);
    return true;
}

std::int64_t AbcurvesSession::ObservationTimeUs() {
    // The controller only accepts observations at or after the start of the
    // segment it is about to produce. Its virtual clock can lead the wall
    // clock by up to one committed segment, so wall capture times would be
    // rejected. Every fresh frame is therefore treated as current; target
    // motion over the real capture-to-execution delay is handled in pixels.
    std::int64_t now_us = virtual_us_;
    if (now_us < last_observation_us_ + 1000)
        now_us = last_observation_us_ + 1000;
    last_observation_us_ = now_us;
    return now_us;
}

bool AbcurvesSession::RenderStep(float common_dx, float common_dy, float weight, int* dx,
                                 int* dy) {
    if (dx) *dx = 0;
    if (dy) *dy = 0;
    if (!std::isfinite(common_dx) || !std::isfinite(common_dy)) return false;
    if (!(weight > 0.0f)) return true;

    const double gain = ClampGain(radians_per_native_count_);
    const double scale = ABC_COMMON_RADIANS_PER_COUNT / gain;
    const double native_x = static_cast<double>(common_dx) * scale * weight;
    const double native_y = static_cast<double>(common_dy) * scale * weight;

    if (renderer_) {
        abc_report report{};
        const abc_status status =
            lib_->api().renderer_step(renderer_, abc_vec2{ native_x, native_y }, &report);
        if (status == ABC_OK) {
            if (dx) *dx = report.dx;
            if (dy) *dy = report.dy;
            return true;
        }
        SetError("renderer step failed", status);
    }

    // Deterministic fallback: preserve fractional counts and emit native X/Y.
    const double ax = native_x + manual_res_x_;
    const double ay = native_y + manual_res_y_;
    int ix = static_cast<int>(std::lround(ax));
    int iy = static_cast<int>(std::lround(ay));
    manual_res_x_ = static_cast<float>(ax - static_cast<double>(ix));
    manual_res_y_ = static_cast<float>(ay - static_cast<double>(iy));
    ix = (std::max)(-32768, (std::min)(32767, ix));
    iy = (std::max)(-32768, (std::min)(32767, iy));
    if (dx) *dx = ix;
    if (dy) *dy = iy;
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

void AbcurvesSession::DestroySession() {
    if (controller_ && lib_ && lib_->Ready()) {
        lib_->api().segment_destroy(controller_);
    }
    controller_ = 0;
    if (planner_ && lib_ && lib_->Ready()) {
        lib_->api().planner_destroy(planner_);
    }
    planner_ = 0;
    manual_res_x_ = 0.0f;
    manual_res_y_ = 0.0f;
    virtual_us_ = 0;
    last_observation_us_ = -1000;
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
