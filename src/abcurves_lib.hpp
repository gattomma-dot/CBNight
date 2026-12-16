#pragma once
#include <string>

#include "abcurves.h"

namespace cb {

// Every C ABI entry point used by CB. Resolving them explicitly keeps the exe
// independent from an import library and lets the UI report a missing DLL
// instead of failing at process start.
struct AbcurvesApi {
    decltype(&::abc_get_version) get_version = nullptr;
    decltype(&::abc_check_abi) check_abi = nullptr;
    decltype(&::abc_status_message) status_message = nullptr;
    decltype(&::abc_last_error) last_error = nullptr;

    decltype(&::abc_model_load_embedded) model_load_embedded = nullptr;
    decltype(&::abc_model_release) model_release = nullptr;
    decltype(&::abc_model_get_info) model_get_info = nullptr;

    decltype(&::abc_planner_options_init) planner_options_init = nullptr;
    decltype(&::abc_planner_create) planner_create = nullptr;
    decltype(&::abc_planner_destroy) planner_destroy = nullptr;
    decltype(&::abc_planner_reset) planner_reset = nullptr;
    decltype(&::abc_planner_update_target) planner_update_target = nullptr;
    decltype(&::abc_planner_advance) planner_advance = nullptr;
    decltype(&::abc_planner_get_state) planner_get_state = nullptr;

    decltype(&::abc_segment_options_init) segment_options_init = nullptr;
    decltype(&::abc_segment_create) segment_create = nullptr;
    decltype(&::abc_segment_destroy) segment_destroy = nullptr;
    decltype(&::abc_segment_reset_session) segment_reset_session = nullptr;
    decltype(&::abc_segment_submit_observation) segment_submit_observation = nullptr;
    decltype(&::abc_segment_next) segment_next = nullptr;
    decltype(&::abc_segment_required_capacity) segment_required_capacity = nullptr;
    decltype(&::abc_segment_get_diagnostics) segment_get_diagnostics = nullptr;
    decltype(&::abc_segment_get_state) segment_get_state = nullptr;
    decltype(&::abc_segment_render) segment_render = nullptr;

    decltype(&::abc_renderer_create_embedded) renderer_create_embedded = nullptr;
    decltype(&::abc_renderer_destroy) renderer_destroy = nullptr;
    decltype(&::abc_renderer_set_profile) renderer_set_profile = nullptr;
    decltype(&::abc_renderer_reset) renderer_reset = nullptr;
    decltype(&::abc_renderer_step) renderer_step = nullptr;
};

// Owns abcurves.dll and its resolved ABI. All models, planners, controllers and
// renderers must be destroyed before Unload/Reset.
class AbcurvesLib {
public:
    AbcurvesLib() = default;
    ~AbcurvesLib();

    AbcurvesLib(const AbcurvesLib&) = delete;
    AbcurvesLib& operator=(const AbcurvesLib&) = delete;

    // explicit_path may be empty to use the default DLL search. Returns false
    // and fills error when the DLL is missing, the ABI is incompatible or one
    // required symbol is unavailable.
    bool Load(const std::string& explicit_path, std::string* error);
    void Unload();

    bool Ready() const { return module_ != nullptr; }
    const std::string& Status() const { return status_; }
    const std::string& Version() const { return version_; }
    const AbcurvesApi& api() const { return api_; }

    const char* ErrorText(abc_status status) const;

private:
    void* module_ = nullptr;
    AbcurvesApi api_{};
    std::string status_ = "ABCurves: not loaded";
    std::string version_;
};

} // namespace cb
