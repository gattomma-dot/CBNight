#include "abcurves_lib.hpp"

#include <cstdio>
#include <string>

#include <windows.h>

namespace cb {
namespace {

std::wstring Widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (size <= 0) return {};
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), size);
    wide.resize(static_cast<size_t>(size - 1));
    return wide;
}

template <typename T>
bool Bind(void* module, const char* name, T& out) {
    out = reinterpret_cast<T>(GetProcAddress(static_cast<HMODULE>(module), name));
    return out != nullptr;
}

} // namespace

AbcurvesLib::~AbcurvesLib() {
    Unload();
}

bool AbcurvesLib::Load(const std::string& explicit_path, std::string* error) {
    Unload();

    const std::wstring wide = Widen(explicit_path);
    HMODULE module = explicit_path.empty()
                         ? LoadLibraryW(L"abcurves.dll")
                         : LoadLibraryW(wide.c_str());
    if (!module) {
        const DWORD code = GetLastError();
        status_ = "ABCurves: cannot load abcurves.dll (error " + std::to_string(code) + ")";
        if (error) *error = status_;
        return false;
    }
    module_ = module;

    bool ok = true;
    std::string missing;
    do {
        if (!Bind(module, "abc_get_version", api_.get_version)) { missing = "abc_get_version"; ok = false; break; }
        if (!Bind(module, "abc_check_abi", api_.check_abi)) { missing = "abc_check_abi"; ok = false; break; }
        if (!Bind(module, "abc_status_message", api_.status_message)) { missing = "abc_status_message"; ok = false; break; }
        if (!Bind(module, "abc_last_error", api_.last_error)) { missing = "abc_last_error"; ok = false; break; }
        if (!Bind(module, "abc_model_load_embedded", api_.model_load_embedded)) { missing = "abc_model_load_embedded"; ok = false; break; }
        if (!Bind(module, "abc_model_release", api_.model_release)) { missing = "abc_model_release"; ok = false; break; }
        if (!Bind(module, "abc_model_get_info", api_.model_get_info)) { missing = "abc_model_get_info"; ok = false; break; }
        if (!Bind(module, "abc_planner_options_init", api_.planner_options_init)) { missing = "abc_planner_options_init"; ok = false; break; }
        if (!Bind(module, "abc_planner_create", api_.planner_create)) { missing = "abc_planner_create"; ok = false; break; }
        if (!Bind(module, "abc_planner_destroy", api_.planner_destroy)) { missing = "abc_planner_destroy"; ok = false; break; }
        if (!Bind(module, "abc_planner_reset", api_.planner_reset)) { missing = "abc_planner_reset"; ok = false; break; }
        if (!Bind(module, "abc_planner_update_target", api_.planner_update_target)) { missing = "abc_planner_update_target"; ok = false; break; }
        if (!Bind(module, "abc_planner_advance", api_.planner_advance)) { missing = "abc_planner_advance"; ok = false; break; }
        if (!Bind(module, "abc_planner_get_state", api_.planner_get_state)) { missing = "abc_planner_get_state"; ok = false; break; }
        if (!Bind(module, "abc_segment_options_init", api_.segment_options_init)) { missing = "abc_segment_options_init"; ok = false; break; }
        if (!Bind(module, "abc_segment_create", api_.segment_create)) { missing = "abc_segment_create"; ok = false; break; }
        if (!Bind(module, "abc_segment_destroy", api_.segment_destroy)) { missing = "abc_segment_destroy"; ok = false; break; }
        if (!Bind(module, "abc_segment_reset_session", api_.segment_reset_session)) { missing = "abc_segment_reset_session"; ok = false; break; }
        if (!Bind(module, "abc_segment_submit_observation", api_.segment_submit_observation)) { missing = "abc_segment_submit_observation"; ok = false; break; }
        if (!Bind(module, "abc_segment_next", api_.segment_next)) { missing = "abc_segment_next"; ok = false; break; }
        if (!Bind(module, "abc_segment_required_capacity", api_.segment_required_capacity)) { missing = "abc_segment_required_capacity"; ok = false; break; }
        if (!Bind(module, "abc_segment_get_diagnostics", api_.segment_get_diagnostics)) { missing = "abc_segment_get_diagnostics"; ok = false; break; }
        if (!Bind(module, "abc_segment_get_state", api_.segment_get_state)) { missing = "abc_segment_get_state"; ok = false; break; }
        if (!Bind(module, "abc_segment_render", api_.segment_render)) { missing = "abc_segment_render"; ok = false; break; }
        if (!Bind(module, "abc_renderer_create_embedded", api_.renderer_create_embedded)) { missing = "abc_renderer_create_embedded"; ok = false; break; }
        if (!Bind(module, "abc_renderer_destroy", api_.renderer_destroy)) { missing = "abc_renderer_destroy"; ok = false; break; }
        if (!Bind(module, "abc_renderer_set_profile", api_.renderer_set_profile)) { missing = "abc_renderer_set_profile"; ok = false; break; }
        if (!Bind(module, "abc_renderer_reset", api_.renderer_reset)) { missing = "abc_renderer_reset"; ok = false; break; }
        if (!Bind(module, "abc_renderer_step", api_.renderer_step)) { missing = "abc_renderer_step"; ok = false; break; }
    } while (false);

    if (!ok) {
        status_ = "ABCurves: missing export " + missing;
        if (error) *error = status_;
        Unload();
        return false;
    }

    abc_version_info version{};
    version.struct_size = sizeof(version);
    const abc_status vstatus = api_.get_version(&version);
    if (vstatus != ABC_OK) {
        status_ = std::string("ABCurves: version query failed: ") + ErrorText(vstatus);
        if (error) *error = status_;
        Unload();
        return false;
    }
    if (version.abi_major != ABC_ABI_MAJOR) {
        status_ = "ABCurves: incompatible ABI " + std::to_string(version.abi_major) +
                  "." + std::to_string(version.abi_minor);
        if (error) *error = status_;
        Unload();
        return false;
    }
    const abc_status astatus = api_.check_abi(ABC_ABI_MAJOR, ABC_ABI_MINOR);
    if (astatus != ABC_OK) {
        status_ = std::string("ABCurves: ABI check failed: ") + ErrorText(astatus);
        if (error) *error = status_;
        Unload();
        return false;
    }

    char text[160];
    std::snprintf(text, sizeof(text), "ABCurves %u.%u.%u · ABI %u.%u · model %u",
                  version.engine_major, version.engine_minor, version.engine_patch,
                  version.abi_major, version.abi_minor, version.model_format_version);
    version_ = text;
    status_ = "ABCurves: DLL loaded";
    if (error) error->clear();
    return true;
}

void AbcurvesLib::Unload() {
    if (module_) {
        FreeLibrary(static_cast<HMODULE>(module_));
        module_ = nullptr;
    }
    api_ = AbcurvesApi{};
    status_ = "ABCurves: not loaded";
    version_.clear();
}

const char* AbcurvesLib::ErrorText(abc_status status) const {
    if (api_.status_message) {
        const char* text = api_.status_message(status);
        if (text && *text) return text;
    }
    if (api_.last_error) {
        const char* text = api_.last_error();
        if (text && *text) return text;
    }
    return "unknown ABCurves error";
}

} // namespace cb
