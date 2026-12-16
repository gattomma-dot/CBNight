#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <d3d11.h>

#include "imgui/imgui.h"
#include "imgui/imgui_internal.h"

#include "assist_presets.hpp"
#include "config.hpp"
#include "detector.hpp"
#include "engine.hpp"
#include "hsv.hpp"
#include "makcu.hpp"
#include "makcu_proto.hpp"
#include "ui_theme.hpp"
#include "valorant.hpp"
#include "video.hpp"

namespace UIRenderer {
    using UITheme::Px;

    // The crop's angular width follows the perspective projection, not the
    // linear width fraction. A 320 px crop of a 1920 px 103-degree view is
    // ~23.7 degrees wide, not 17.2.
    inline float CoverDegrees(const cb::Config& cfg, int cover_px) {
        if (cfg.game_width <= 0 || cfg.hfov <= 0.0f || cover_px <= 0) return 0.0f;
        constexpr double kPi = 3.14159265358979323846;
        const double half = static_cast<double>(cfg.hfov) * kPi / 360.0;
        const double ratio = static_cast<double>(cover_px) / cfg.game_width;
        return static_cast<float>(2.0 * std::atan(ratio * std::tan(half)) * 180.0 / kPi);
    }

    struct Context {
        cb::ConfigStore* cfg = nullptr;
        Engine* engine = nullptr;
        VideoReceiver* video = nullptr;
        cb::MakcuDevice* makcu = nullptr;
        ID3D11Device* device = nullptr;
        ID3D11DeviceContext* context = nullptr;
    };

    struct MenuState {
        int tab = 0;
        int last_tab = 0;
        int binding = 0;                 // 1 aim, 2 trigger, 3 master; 0 idle
        bool overlay_unavailable = false;
        int pick_preset = -1;            // preset index armed for the eyedropper
        uint8_t capture_prev_mask = 0;
        std::string video_error;
        std::string makcu_status;
        std::vector<std::string> ports;
        std::vector<const char*> port_options;
        int64_t last_port_enum_ms = 0;
        char bind_ip[64] = "0.0.0.0";
        bool bind_ip_init = false;
        ImGuiID stepper_edit_id = 0;      // StepperRow currently being typed into
        char stepper_edit_buffer[16] = {};
        bool stepper_edit_focus = false;
    };

    inline MenuState& State() { static MenuState state; return state; }
    inline bool IsCapturingKey() { return State().binding != 0; }

    inline int64_t NowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    inline std::string GetKeyName(int vkey) {
        switch (vkey) {
        case VK_LBUTTON: return "Mouse 1";
        case VK_RBUTTON: return "Mouse 2";
        case VK_MBUTTON: return "Mouse 3";
        case VK_XBUTTON1: return "Mouse 4";
        case VK_XBUTTON2: return "Mouse 5";
        case VK_SPACE: return "Space";
        case VK_SHIFT: return "Shift";
        case VK_CONTROL: return "Ctrl";
        case VK_MENU: return "Alt";
        case VK_INSERT: return "Insert";
        }
        if ((vkey >= '0' && vkey <= '9') || (vkey >= 'A' && vkey <= 'Z'))
            return std::string(1, static_cast<char>(vkey));
        if (vkey >= VK_F1 && vkey <= VK_F24)
            return "F" + std::to_string(vkey - VK_F1 + 1);
        LONG scan = static_cast<LONG>(MapVirtualKeyW(vkey, MAPVK_VK_TO_VSC) << 16);
        if (vkey == VK_LEFT || vkey == VK_RIGHT || vkey == VK_UP || vkey == VK_DOWN ||
            vkey == VK_DELETE || vkey == VK_HOME || vkey == VK_END || vkey == VK_PRIOR || vkey == VK_NEXT)
            scan |= 1 << 24;
        wchar_t keyName[64] = {};
        if (GetKeyNameTextW(scan, keyName, 64)) {
            char utf8[192] = {};
            WideCharToMultiByte(CP_UTF8, 0, keyName, -1, utf8, 192, nullptr, nullptr);
            return utf8;
        }
        char fallback[16];
        std::snprintf(fallback, sizeof(fallback), "Key %02X", vkey);
        return fallback;
    }

    inline std::string BindText(const cb::Bind& bind) {
        if (bind.kind == 1) return bind.key >= 1 && bind.key <= 5
                                   ? "Mouse " + std::to_string(bind.key)
                                   : "None";
        if (bind.kind == 2 && bind.key > 0) return GetKeyName(bind.key);
        return "None";
    }

    inline void TransparentButtonColors() {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.025f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1, 1, 1, 0.045f));
    }

    inline void RailButton(int tab, ImVec2 origin, const char* name) {
        ImGui::SetCursorScreenPos(origin);
        TransparentButtonColors();
        ImGui::PushID(tab);
        if (ImGui::Button("##Navigation", ImVec2(Px(44), Px(44)))) State().tab = tab;
        ImGui::PopID();
        ImGui::PopStyleColor(3);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", name);

        auto* draw = ImGui::GetWindowDrawList();
        ImU32 color = ImGui::GetColorU32(State().tab == tab ? UITheme::kAccent : UITheme::kMuted);
        ImVec2 c(origin.x + Px(22), origin.y + Px(22));
        switch (tab) {
        case 0:  // main: crosshair
            draw->AddCircle(c, Px(7), color, 24, Px(1.5f));
            draw->AddLine(ImVec2(c.x - Px(11), c.y), ImVec2(c.x - Px(4), c.y), color, Px(1.5f));
            draw->AddLine(ImVec2(c.x + Px(4), c.y), ImVec2(c.x + Px(11), c.y), color, Px(1.5f));
            draw->AddLine(ImVec2(c.x, c.y - Px(11)), ImVec2(c.x, c.y - Px(4)), color, Px(1.5f));
            draw->AddLine(ImVec2(c.x, c.y + Px(4)), ImVec2(c.x, c.y + Px(11)), color, Px(1.5f));
            break;
        case 1:  // monitor: eye
            draw->AddBezierQuadratic(ImVec2(c.x - Px(11), c.y), ImVec2(c.x, c.y - Px(11)),
                                     ImVec2(c.x + Px(11), c.y), color, Px(1.5f));
            draw->AddBezierQuadratic(ImVec2(c.x + Px(11), c.y), ImVec2(c.x, c.y + Px(11)),
                                     ImVec2(c.x - Px(11), c.y), color, Px(1.5f));
            draw->AddCircleFilled(c, Px(3.5f), color, 12);
            break;
        case 2:  // trigger: dot in ring
            draw->AddCircle(c, Px(9), color, 24, Px(1.5f));
            draw->AddCircleFilled(c, Px(3), color, 12);
            break;
        case 3:  // aim: arrow
            draw->AddLine(ImVec2(c.x - Px(8), c.y + Px(8)), ImVec2(c.x + Px(6), c.y - Px(6)), color, Px(1.5f));
            draw->AddLine(ImVec2(c.x + Px(6), c.y - Px(6)), ImVec2(c.x + Px(2), c.y - Px(6)), color, Px(1.5f));
            draw->AddLine(ImVec2(c.x + Px(6), c.y - Px(6)), ImVec2(c.x + Px(6), c.y - Px(2)), color, Px(1.5f));
            break;
        case 4:  // video: screen
            draw->AddRect(ImVec2(c.x - Px(10), c.y - Px(7)), ImVec2(c.x + Px(10), c.y + Px(7)), color, Px(2), 0, Px(1.5f));
            draw->AddLine(ImVec2(c.x - Px(4), c.y + Px(11)), ImVec2(c.x + Px(4), c.y + Px(11)), color, Px(1.5f));
            break;
        case 5:  // makcu: plug
            draw->AddRect(ImVec2(c.x - Px(8), c.y - Px(7)), ImVec2(c.x + Px(6), c.y + Px(7)), color, Px(2), 0, Px(1.5f));
            draw->AddLine(ImVec2(c.x + Px(6), c.y), ImVec2(c.x + Px(11), c.y), color, Px(1.5f));
            break;
        default: // binds: keycap grid
            for (int row = 0; row < 2; ++row)
                for (int col = 0; col < 3; ++col)
                    draw->AddRectFilled(
                        ImVec2(c.x - Px(9) + Px(static_cast<float>(col) * 7.0f),
                               c.y - Px(6) + Px(static_cast<float>(row) * 7.0f)),
                        ImVec2(c.x - Px(5) + Px(static_cast<float>(col) * 7.0f),
                               c.y - Px(2) + Px(static_cast<float>(row) * 7.0f)),
                        color, Px(1));
            break;
        }
        if (State().tab == tab)
            draw->AddRectFilled(ImVec2(origin.x + Px(50), origin.y + Px(8)),
                                ImVec2(origin.x + Px(53), origin.y + Px(36)), color, Px(2));
    }

    struct Layout {
        float left, control, right;
        ImVec2 origin;
    };

    inline void Section(const Layout& layout, const char* label, float y) {
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(y)));
        ImGui::PushFont(UITheme::heading_font);
        ImGui::TextUnformatted(label);
        ImGui::PopFont();
        float line_y = layout.origin.y + Px(y + 28);
        ImGui::GetWindowDrawList()->AddLine(ImVec2(layout.left, line_y), ImVec2(layout.right, line_y),
                                            ImGui::GetColorU32(ImGuiCol_Separator));
    }

    inline void RowLabel(const Layout& layout, const char* label, float y) {
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(y + 7)));
        ImGui::TextUnformatted(label);
    }

    inline bool ToggleRow(const Layout& layout, const char* label, const char* id, float y, bool& enabled) {
        RowLabel(layout, label, y);
        ImVec2 pos(layout.right - Px(42), layout.origin.y + Px(y + 4));
        ImGui::SetCursorScreenPos(pos);
        TransparentButtonColors();
        bool changed = ImGui::Button(id, ImVec2(Px(42), Px(22)));
        if (changed) enabled = !enabled;
        ImGui::PopStyleColor(3);
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(pos, ImVec2(pos.x + Px(42), pos.y + Px(22)),
                            enabled ? ImGui::GetColorU32(UITheme::kAccent) : IM_COL32(38, 38, 53, 255), Px(11));
        draw->AddCircleFilled(ImVec2(pos.x + Px(enabled ? 31.0f : 11.0f), pos.y + Px(11)),
                              Px(7), enabled ? IM_COL32(240, 237, 255, 255) : IM_COL32(149, 149, 166, 255), 24);
        ImGui::SetCursorScreenPos(ImVec2(layout.right - Px(83), layout.origin.y + Px(y + 7)));
        ImGui::TextColored(enabled ? UITheme::kText : UITheme::kMuted, "%s", enabled ? "On" : "Off");
        return changed;
    }

    inline bool StepperRow(const Layout& layout, const char* label, const char* id, float y,
                           int& value, int min_value, int max_value, const char* suffix = "px") {
        RowLabel(layout, label, y);
        const int previous = value;
        value = (std::max)(min_value, (std::min)(value, max_value));
        ImVec2 pos(layout.control, layout.origin.y + Px(y));
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(pos, ImVec2(layout.right, pos.y + Px(32)),
                            ImGui::GetColorU32(ImGuiCol_FrameBg), Px(5));
        ImGui::PushID(id);
        TransparentButtonColors();
        ImGui::PushButtonRepeat(true);
        ImGui::SetCursorScreenPos(ImVec2(pos.x + Px(4), pos.y));
        ImGui::BeginDisabled(value <= min_value);
        if (ImGui::Button("-", ImVec2(Px(32), Px(32)))) --value;
        ImGui::EndDisabled();
        ImGui::SetCursorScreenPos(ImVec2(layout.right - Px(36), pos.y));
        ImGui::BeginDisabled(value >= max_value);
        if (ImGui::Button("+", ImVec2(Px(32), Px(32)))) ++value;
        ImGui::EndDisabled();
        ImGui::PopButtonRepeat();
        ImGui::PopStyleColor(3);

        // The middle of the row is an editable value: click it to type digits
        // directly, or keep using the -/+ buttons. The numeric text is only
        // replaced by an input while this row owns the edit.
        const ImGuiID edit_id = ImGui::GetID("##type");
        const float center_left = pos.x + Px(40);
        const float center_right = layout.right - Px(40);
        const ImVec2 center_pos(center_left, pos.y);
        const ImVec2 center_size(center_right - center_left, Px(32));
        if (State().stepper_edit_id == edit_id) {
            constexpr float kEditWidth = 96.0f;
            ImGui::SetCursorScreenPos(
                ImVec2(center_left + (center_size.x - Px(kEditWidth)) * 0.5f, pos.y));
            ImGui::SetNextItemWidth(Px(kEditWidth));
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(1, 1, 1, 0.05f));
            ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(1, 1, 1, 0.07f));
            ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(1, 1, 1, 0.07f));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(Px(6), Px(8)));
            if (State().stepper_edit_focus) {
                ImGui::SetKeyboardFocusHere();
                State().stepper_edit_focus = false;
            }
            ImGui::InputText("##type", State().stepper_edit_buffer,
                             sizeof(State().stepper_edit_buffer),
                             ImGuiInputTextFlags_CharsDecimal |
                                 ImGuiInputTextFlags_EnterReturnsTrue |
                                 ImGuiInputTextFlags_AutoSelectAll);
            const bool edited = ImGui::IsItemDeactivatedAfterEdit();
            const bool done = ImGui::IsItemDeactivated();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(4);
            if (done) {
                if (edited && State().stepper_edit_buffer[0] != '\0') {
                    value = std::atoi(State().stepper_edit_buffer);
                    value = (std::max)(min_value, (std::min)(value, max_value));
                }
                State().stepper_edit_id = 0;
            }
        } else {
            ImGui::SetCursorScreenPos(center_pos);
            ImGui::InvisibleButton("##value", center_size);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to type a value");
            if (ImGui::IsItemClicked(0)) {
                State().stepper_edit_id = edit_id;
                State().stepper_edit_focus = true;
                std::snprintf(State().stepper_edit_buffer,
                              sizeof(State().stepper_edit_buffer), "%d", value);
            }
            char text[32];
            std::snprintf(text, sizeof(text), "%d %s", value, suffix);
            const float text_width = ImGui::CalcTextSize(text).x;
            draw->AddText(ImVec2((pos.x + layout.right - text_width) * 0.5f, pos.y + Px(7)),
                          ImGui::GetColorU32(UITheme::kText), text);
        }

        ImGui::PopID();
        value = (std::max)(min_value, (std::min)(value, max_value));
        return value != previous;
    }

    inline bool SliderRow(const Layout& layout, const char* label, const char* id,
                          float y, int& value, int min, int max, const char* format) {
        RowLabel(layout, label, y);
        ImGui::PushID(id);
        ImGui::SetCursorScreenPos(ImVec2(layout.right - Px(70), layout.origin.y + Px(y)));
        ImGui::SetNextItemWidth(Px(70));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
        bool changed = ImGui::DragInt("##Value", &value, 1.0f, min, max, format, ImGuiSliderFlags_AlwaysClamp);
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag to adjust. Ctrl + click to type a value.");

        float width = layout.right - Px(88) - layout.control;
        ImVec2 pos(layout.control, layout.origin.y + Px(y));
        ImGui::SetCursorScreenPos(pos);
        auto* window = ImGui::GetCurrentWindow();
        auto& context = *GImGui;
        ImGuiID slider_id = window->GetID("##Slider");
        ImRect bounds(pos, ImVec2(pos.x + width, pos.y + Px(30)));
        ImGui::ItemSize(bounds);
        if (!ImGui::ItemAdd(bounds, slider_id)) { ImGui::PopID(); return changed; }
        bool hovered = ImGui::ItemHoverable(bounds, slider_id);
        if ((hovered && ImGui::IsMouseClicked(0)) || context.NavActivateId == slider_id ||
            context.NavActivateInputId == slider_id) {
            ImGui::SetActiveID(slider_id, window);
            ImGui::SetFocusID(slider_id, window);
            ImGui::FocusWindow(window);
            context.ActiveIdUsingNavDirMask |= (1 << ImGuiDir_Left) | (1 << ImGuiDir_Right);
        }
        ImRect grab;
        bool slider_changed = ImGui::SliderBehavior(bounds, slider_id, ImGuiDataType_S32,
                                                    &value, &min, &max, "%d",
                                                    ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput,
                                                    &grab);
        if (slider_changed) ImGui::MarkItemEdited(slider_id);
        changed |= slider_changed;
        bool active = context.ActiveId == slider_id || hovered;
        auto* draw = ImGui::GetWindowDrawList();
        float center_y = (bounds.Min.y + bounds.Max.y) * 0.5f;
        float start_x = pos.x + Px(8);
        float end_x = bounds.Max.x - Px(8);
        float knob_x = (grab.Min.x + grab.Max.x) * 0.5f;
        draw->AddRectFilled(ImVec2(start_x, center_y - Px(3)), ImVec2(end_x, center_y + Px(3)),
                            IM_COL32(24, 24, 36, 255), Px(3));
        draw->AddRectFilled(ImVec2(start_x, center_y - Px(3)), ImVec2(knob_x, center_y + Px(3)),
                            ImGui::GetColorU32(UITheme::kAccent), Px(3));
        draw->AddCircleFilled(ImVec2(knob_x, center_y), Px(active ? 6.0f : 5.0f),
                              active ? IM_COL32(155, 134, 255, 255) : IM_COL32(129, 107, 247, 255), 24);
        ImGui::RenderNavHighlight(bounds, slider_id);
        ImGui::PopID();
        return changed;
    }

    inline bool FloatRow(const Layout& layout, const char* label, const char* id,
                         float y, float& value, float min, float max, const char* format) {
        RowLabel(layout, label, y);
        ImGui::PushID(id);
        ImGui::SetCursorScreenPos(ImVec2(layout.right - Px(80), layout.origin.y + Px(y)));
        ImGui::SetNextItemWidth(Px(80));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
        bool changed = ImGui::DragFloat("##Value", &value, (max - min) / 200.0f, min, max, format,
                                        ImGuiSliderFlags_AlwaysClamp);
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag to adjust. Ctrl + click to type a value.");

        float width = layout.right - Px(98) - layout.control;
        ImVec2 pos(layout.control, layout.origin.y + Px(y));
        ImGui::SetCursorScreenPos(pos);
        auto* window = ImGui::GetCurrentWindow();
        auto& context = *GImGui;
        ImGuiID slider_id = window->GetID("##Slider");
        ImRect bounds(pos, ImVec2(pos.x + width, pos.y + Px(30)));
        ImGui::ItemSize(bounds);
        if (!ImGui::ItemAdd(bounds, slider_id)) { ImGui::PopID(); return changed; }
        bool hovered = ImGui::ItemHoverable(bounds, slider_id);
        if ((hovered && ImGui::IsMouseClicked(0)) || context.NavActivateId == slider_id ||
            context.NavActivateInputId == slider_id) {
            ImGui::SetActiveID(slider_id, window);
            ImGui::SetFocusID(slider_id, window);
            ImGui::FocusWindow(window);
            context.ActiveIdUsingNavDirMask |= (1 << ImGuiDir_Left) | (1 << ImGuiDir_Right);
        }
        ImRect grab;
        bool slider_changed = ImGui::SliderBehavior(bounds, slider_id, ImGuiDataType_Float,
                                                    &value, &min, &max, format,
                                                    ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput,
                                                    &grab);
        if (slider_changed) ImGui::MarkItemEdited(slider_id);
        changed |= slider_changed;
        bool active = context.ActiveId == slider_id || hovered;
        auto* draw = ImGui::GetWindowDrawList();
        float center_y = (bounds.Min.y + bounds.Max.y) * 0.5f;
        float start_x = pos.x + Px(8);
        float end_x = bounds.Max.x - Px(8);
        float knob_x = (grab.Min.x + grab.Max.x) * 0.5f;
        draw->AddRectFilled(ImVec2(start_x, center_y - Px(3)), ImVec2(end_x, center_y + Px(3)),
                            IM_COL32(24, 24, 36, 255), Px(3));
        draw->AddRectFilled(ImVec2(start_x, center_y - Px(3)), ImVec2(knob_x, center_y + Px(3)),
                            ImGui::GetColorU32(UITheme::kAccent), Px(3));
        draw->AddCircleFilled(ImVec2(knob_x, center_y), Px(active ? 6.0f : 5.0f),
                              active ? IM_COL32(155, 134, 255, 255) : IM_COL32(129, 107, 247, 255), 24);
        ImGui::RenderNavHighlight(bounds, slider_id);
        ImGui::PopID();
        return changed;
    }

    inline bool ComboField(const Layout& layout, const char* id, float y, int& selected,
                           const char* const* options, int count, bool color_swatch = false) {
        ImGui::PushID(id);
        ImVec2 pos(layout.control, layout.origin.y + Px(y));
        float width = layout.right - layout.control;
        ImGui::SetCursorScreenPos(pos);
        if (ImGui::Button("##Field", ImVec2(width, Px(32)))) ImGui::OpenPopup("Options");
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddText(ImVec2(pos.x + Px(color_swatch ? 32.0f : 12.0f), pos.y + Px(7)),
                      ImGui::GetColorU32(UITheme::kText), options[selected]);
        if (color_swatch)
            draw->AddCircleFilled(ImVec2(pos.x + Px(17), pos.y + Px(16)), Px(4), IM_COL32(155, 100, 245, 255), 20);
        ImU32 arrow = ImGui::GetColorU32(UITheme::kMuted);
        draw->AddLine(ImVec2(layout.right - Px(21), pos.y + Px(14)),
                      ImVec2(layout.right - Px(17), pos.y + Px(18)), arrow, Px(1.4f));
        draw->AddLine(ImVec2(layout.right - Px(17), pos.y + Px(18)),
                      ImVec2(layout.right - Px(13), pos.y + Px(14)), arrow, Px(1.4f));
        bool changed = false;
        float popup_height = Px(12.0f + static_cast<float>(count) * 30.0f) +
                             ImGui::GetStyle().ItemSpacing.y * static_cast<float>(count - 1);
        float popup_y = pos.y + Px(36);
        if (popup_y + popup_height > ImGui::GetIO().DisplaySize.y - Px(12))
            popup_y = pos.y - popup_height - Px(4);
        ImGui::SetNextWindowPos(ImVec2(pos.x, popup_y));
        ImGui::SetNextWindowSize(ImVec2(width, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(6), Px(6)));
        if (ImGui::BeginPopup("Options", ImGuiWindowFlags_NoSavedSettings)) {
            ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, 0.5f));
            for (int i = 0; i < count; ++i) {
                ImGui::PushID(i);
                ImGui::PushStyleColor(ImGuiCol_Button, i == selected ? ImVec4(0.16f, 0.12f, 0.29f, 1.0f)
                                                                     : ImVec4(0, 0, 0, 0));
                if (ImGui::Button(options[i], ImVec2(width - Px(12), Px(30)))) {
                    selected = i;
                    changed = true;
                    ImGui::CloseCurrentPopup();
                }
                if (i == selected) {
                    ImVec2 item = ImGui::GetItemRectMin();
                    ImGui::RenderCheckMark(ImGui::GetWindowDrawList(),
                                           ImVec2(layout.right - Px(31), item.y + Px(10)),
                                           ImGui::GetColorU32(UITheme::kAccent), Px(10));
                    ImGui::SetItemDefaultFocus();
                }
                ImGui::PopStyleColor();
                ImGui::PopID();
            }
            ImGui::PopStyleVar();
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
        ImGui::PopID();
        return changed;
    }

    inline bool TextFieldRow(const Layout& layout, const char* id, float y, char* buffer, size_t size) {
        ImGui::PushID(id);
        ImGui::SetCursorScreenPos(ImVec2(layout.control, layout.origin.y + Px(y)));
        ImGui::SetNextItemWidth(layout.right - layout.control);
        bool changed = ImGui::InputText("##text", buffer, size);
        ImGui::PopID();
        return changed;
    }

    inline bool CheckboxChip(const char* label, bool& value, ImVec2 pos, float width) {
        ImGui::PushID(label);
        ImGui::SetCursorScreenPos(pos);
        const bool clicked = ImGui::InvisibleButton("##chip", ImVec2(width, Px(26)));
        ImGui::PopID();

        auto* draw = ImGui::GetWindowDrawList();
        const bool hovered = ImGui::IsItemHovered();
        const ImU32 border = value ? ImGui::GetColorU32(UITheme::kAccent)
                                   : (hovered ? IM_COL32(90, 90, 112, 255) : IM_COL32(54, 54, 70, 255));
        draw->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + Px(26)),
                            value ? IM_COL32(40, 32, 66, 255) : IM_COL32(22, 22, 33, 255), Px(5));
        draw->AddRect(pos, ImVec2(pos.x + width, pos.y + Px(26)), border, Px(5));

        ImVec2 box(pos.x + Px(8), pos.y + Px(6));
        draw->AddRect(box, ImVec2(box.x + Px(14), box.y + Px(14)), border, Px(3));
        if (value) {
            draw->AddLine(ImVec2(box.x + Px(3), box.y + Px(7)), ImVec2(box.x + Px(6), box.y + Px(11)),
                          ImGui::GetColorU32(UITheme::kAccent), Px(1.8f));
            draw->AddLine(ImVec2(box.x + Px(6), box.y + Px(11)), ImVec2(box.x + Px(11), box.y + Px(3)),
                          ImGui::GetColorU32(UITheme::kAccent), Px(1.8f));
        }
        draw->AddText(ImVec2(pos.x + Px(30), pos.y + Px(5)),
                      ImGui::GetColorU32(value ? UITheme::kText : UITheme::kMuted), label);
        if (clicked) value = !value;
        return clicked;
    }

    inline void ColorSwatch(ImVec2 pos, ImVec2 size, const cb::HsvRange& range) {
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(20, 20, 30, 255), Px(4));
        const int steps = 48;
        const float step_w = size.x / static_cast<float>(steps);
        for (int i = 0; i < steps; ++i) {
            const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(steps);
            const float hue = range.h_low + (range.h_high - range.h_low) * t;
            const ImU32 color = ImGui::ColorConvertFloat4ToU32(
                ImColor::HSV(hue / 360.0f, range.s_high / 100.0f, range.v_high / 100.0f).Value);
            draw->AddRectFilled(ImVec2(pos.x + i * step_w, pos.y),
                                ImVec2(pos.x + (i + 1) * step_w + 0.5f, pos.y + size.y), color);
        }
        draw->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(60, 60, 82, 255), Px(4));
    }

    inline bool ColorBlock(const Layout& layout, cb::Config& cfg, int index, const char* name,
                           float y, int& pick_preset) {
        cb::ColorPreset& preset = cfg.colors[index];
        bool changed = false;
        ImGui::PushID(index);

        if (CheckboxChip(name, preset.enabled, ImVec2(layout.left, layout.origin.y + Px(y)), Px(124)))
            changed = true;

        ColorSwatch(ImVec2(layout.left + Px(136), layout.origin.y + Px(y + 2)),
                    ImVec2(Px(150), Px(24)), preset.range);

        ImGui::SetCursorScreenPos(ImVec2(layout.left + Px(298), layout.origin.y + Px(y)));
        if (ImGui::Button(pick_preset == index ? "Picking..." : "Pick", ImVec2(Px(72), Px(26)))) {
            pick_preset = (pick_preset == index) ? -1 : index;
        }

        float field_w = (layout.right - layout.left) / 6.0f - Px(8);
        const char* labels[6] = { "H low", "H high", "S low", "S high", "V low", "V high" };
        float* values[6] = { &preset.range.h_low, &preset.range.h_high, &preset.range.s_low,
                             &preset.range.s_high, &preset.range.v_low, &preset.range.v_high };
        for (int i = 0; i < 6; ++i) {
            ImGui::PushID(i);
            ImGui::SetCursorScreenPos(ImVec2(layout.left + (field_w + Px(8)) * i,
                                             layout.origin.y + Px(y + 34)));
            ImGui::SetNextItemWidth(field_w);
            const float max_value = (i < 2) ? 360.0f : 100.0f;
            if (ImGui::DragFloat("##field", values[i], 0.5f, 0.0f, max_value, "%.0f",
                                 ImGuiSliderFlags_AlwaysClamp))
                changed = true;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", labels[i]);
            ImGui::PopID();
        }
        ImGui::PopID();
        return changed;
    }

    inline const char* const* WeaponNames() {
        static const char* names[cb::kWeaponCount];
        static bool init = false;
        if (!init) {
            for (int i = 0; i < cb::kWeaponCount; ++i) names[i] = cb::kWeapons[i].name;
            init = true;
        }
        return names;
    }

    inline const char* const* AimPresetNames() {
        static const char* names[cb::kAimPresetCount];
        static bool init = false;
        if (!init) {
            for (int i = 0; i < cb::kAimPresetCount; ++i) names[i] = cb::kAimPresets[i].name;
            init = true;
        }
        return names;
    }

    // ---- D3D11 preview texture ------------------------------------------------

    struct PreviewTexture {
        ID3D11Texture2D* texture = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
        int w = 0;
        int h = 0;
        uint64_t seq = 0;
        int64_t last_ms = 0;

        void Release() {
            if (srv) { srv->Release(); srv = nullptr; }
            if (texture) { texture->Release(); texture = nullptr; }
            w = h = 0;
            seq = 0;
            last_ms = 0;
        }

        bool Create(ID3D11Device* device, int width, int height) {
            Release();
            if (!device || width <= 0 || height <= 0) return false;
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = static_cast<UINT>(width);
            desc.Height = static_cast<UINT>(height);
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) { Release(); return false; }
            D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
            srv_desc.Format = desc.Format;
            srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srv_desc.Texture2D.MipLevels = 1;
            if (FAILED(device->CreateShaderResourceView(texture, &srv_desc, &srv))) {
                Release();
                return false;
            }
            w = width;
            h = height;
            return true;
        }

        void Update(ID3D11DeviceContext* context, const uint8_t* data, int stride) {
            if (!texture || !context || !data || stride <= 0) return;
            context->UpdateSubresource(texture, 0, nullptr, data,
                                       static_cast<UINT>(stride), 0);
        }

        void Update(ID3D11DeviceContext* context, const Frame& frame) {
            Update(context, frame.bgra.data(), frame.stride);
        }
    };

    inline PreviewTexture& Preview() {
        static PreviewTexture texture;
        return texture;
    }

    inline PreviewTexture& BotPreview() {
        static PreviewTexture texture;
        return texture;
    }

    // Debug view of what the detector sees: matched pixels are painted green and
    // everything outside the FOV is dimmed. Rebuilt at a capped rate so a 1:1
    // decode cannot stall the UI thread.
    struct BotView {
        int width = 0, height = 0;
        std::vector<uint8_t> bgra;
        RectI roi{};
        int matches = 0;
        int ranges = 0;
        uint64_t src_key = 0;
        uint64_t src_seq = 0;
        int64_t built_ms = 0;
        bool valid = false;
    };

    inline BotView& MonitorView() {
        static BotView view;
        return view;
    }

    inline void BuildBotView(BotView& view, const Frame& frame, const cb::Config& cfg) {
        if (frame.width <= 0 || frame.height <= 0 || frame.stride <= 0 || frame.bgra.empty())
            return;
        const int64_t now = NowMs();
        const int64_t interval =
            (static_cast<int64_t>(frame.width) * frame.height > 600000) ? 120 : 60;
        if (view.valid && view.src_key == static_cast<uint64_t>(frame.timestamp_ms) &&
            view.src_seq == frame.seq)
            return;                                    // same frame: nothing changed
        if (view.valid && now - view.built_ms < interval) return;   // cap the work rate

        cb::HsvRange ranges[3];
        int range_count = 0;
        for (const cb::ColorPreset& color : cfg.colors)
            if (color.enabled && range_count < 3)
                ranges[range_count++] = cb::ExpandSv(color.range, cfg.tolerance);

        const RectI roi = FovRect(frame.width, frame.height, cfg.fov_w, cfg.fov_h,
                                  cfg.fov_off_x, cfg.fov_off_y);
        const float center_x = roi.x + roi.w * 0.5f;
        const float center_y = roi.y + roi.h * 0.5f;
        const float radius = (std::min)(roi.w, roi.h) * 0.5f;
        const float radius2 = radius * radius;
        const bool circular = cfg.fov_shape == 1;

        view.bgra.resize(static_cast<size_t>(frame.width) * frame.height * 4);
        view.width = frame.width;
        view.height = frame.height;
        view.roi = roi;
        view.ranges = range_count;
        view.matches = 0;

        for (int y = 0; y < frame.height; ++y) {
            const uint8_t* src_row = frame.bgra.data() + static_cast<size_t>(y) * frame.stride;
            uint8_t* dst_row = view.bgra.data() + static_cast<size_t>(y) * frame.width * 4;
            for (int x = 0; x < frame.width; ++x) {
                const uint8_t* src = src_row + static_cast<size_t>(x) * 4;
                uint8_t* dst = dst_row + static_cast<size_t>(x) * 4;
                bool in_roi = x >= roi.x && x < roi.x + roi.w && y >= roi.y && y < roi.y + roi.h;
                if (in_roi && circular) {
                    const float dx = x + 0.5f - center_x;
                    const float dy = y + 0.5f - center_y;
                    if (dx * dx + dy * dy > radius2) in_roi = false;
                }
                bool matched = false;
                if (in_roi && range_count > 0)
                    matched = cb::RgbMatchesAny(src[2], src[1], src[0], ranges, range_count);
                if (matched) {
                    ++view.matches;
                    dst[0] = 70;    // B
                    dst[1] = 255;   // G
                    dst[2] = 110;   // R
                } else {
                    const int shade = in_roi ? 120 : 38;   // keep the FOV readable
                    dst[0] = static_cast<uint8_t>(src[0] * shade / 255);
                    dst[1] = static_cast<uint8_t>(src[1] * shade / 255);
                    dst[2] = static_cast<uint8_t>(src[2] * shade / 255);
                }
                dst[3] = 255;
            }
        }
        view.src_key = static_cast<uint64_t>(frame.timestamp_ms);
        view.src_seq = frame.seq;
        view.built_ms = now;
        view.valid = true;
    }

    // Uploads `data` into `texture` when the key changed and draws it centred in
    // the box. Returns false when no texture is available.
    inline bool DrawImage(PreviewTexture& texture, ID3D11Device* device,
                          ID3D11DeviceContext* context, const uint8_t* data, int stride,
                          int width, int height, uint64_t key, ImVec2 box_min, ImVec2 box_max,
                          float pad, ImVec2& image_pos, float& scale) {
        if (!data || width <= 0 || height <= 0 || stride <= 0) return false;
        if (texture.w != width || texture.h != height || !texture.srv)
            texture.Create(device, width, height);
        const int64_t now = NowMs();
        if (texture.srv && key != texture.seq && now - texture.last_ms >= 33) {
            texture.Update(context, data, stride);
            texture.seq = key;
            texture.last_ms = now;   // cap 30 Hz: previews do not need 120 Hz
        }
        if (!texture.srv) return false;
        const float available_w = box_max.x - box_min.x - pad * 2.0f;
        const float available_h = box_max.y - box_min.y - pad * 2.0f;
        if (available_w <= 1.0f || available_h <= 1.0f) return false;
        scale = (std::min)(available_w / static_cast<float>(width),
                           available_h / static_cast<float>(height));
        const ImVec2 image_size(width * scale, height * scale);
        image_pos = ImVec2(box_min.x + (box_max.x - box_min.x - image_size.x) * 0.5f,
                           box_min.y + (box_max.y - box_min.y - image_size.y) * 0.5f);
        ImGui::SetCursorScreenPos(image_pos);
        ImGui::Image(texture.srv, image_size);
        return true;
    }

    inline void RenderPreview(Context& ctx, const Layout& layout, float y) {
        auto& state = State();
        FramePtr frame = ctx.video ? ctx.video->Latest() : nullptr;
        auto& texture = Preview();

        ImVec2 box_min(layout.left, layout.origin.y + Px(y));
        ImVec2 box_max(layout.right, layout.origin.y + ImGui::GetIO().DisplaySize.y - Px(40));
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(box_min, box_max, IM_COL32(12, 12, 20, 255), Px(6));
        draw->AddRect(box_min, box_max, IM_COL32(40, 40, 56, 255), Px(6));

        if (!frame || frame->width <= 0 || frame->height <= 0) {
            ImGui::SetCursorScreenPos(ImVec2(box_min.x + Px(12), box_min.y + Px(10)));
            ImGui::TextColored(UITheme::kMuted, "No frame — connect the video source.");
            return;
        }

        if (texture.w != frame->width || texture.h != frame->height || !texture.srv)
            texture.Create(ctx.device, frame->width, frame->height);
        const int64_t now = NowMs();
        if (texture.srv && frame->seq != texture.seq && now - texture.last_ms >= 33) {
            texture.Update(ctx.context, *frame);
            texture.seq = frame->seq;
            texture.last_ms = now;   // 30 Hz previews are plenty and save CPU/GPU
        }
        if (!texture.srv) return;

        const float available_w = box_max.x - box_min.x - Px(12);
        const float available_h = box_max.y - box_min.y - Px(12);
        const float scale = (std::min)(available_w / static_cast<float>(frame->width),
                                       available_h / static_cast<float>(frame->height));
        ImVec2 image_size(frame->width * scale, frame->height * scale);
        ImVec2 image_pos(box_min.x + (box_max.x - box_min.x - image_size.x) * 0.5f,
                         box_min.y + (box_max.y - box_min.y - image_size.y) * 0.5f);

        ImGui::SetCursorScreenPos(image_pos);
        ImGui::Image(texture.srv, image_size);

        const cb::Config cfg = ctx.cfg->Snapshot();
        const RectI roi = FovRect(frame->width, frame->height, cfg.fov_w, cfg.fov_h,
                                  cfg.fov_off_x, cfg.fov_off_y);
        auto map = [image_pos, scale](float x, float y_value) {
            return ImVec2(image_pos.x + x * scale, image_pos.y + y_value * scale);
        };
        draw->AddRect(map(static_cast<float>(roi.x), static_cast<float>(roi.y)),
                      map(static_cast<float>(roi.x + roi.w), static_cast<float>(roi.y + roi.h)),
                      IM_COL32(160, 140, 255, 220), 0.0f, 0, Px(1.5f));
        const RectI trig_roi = FovRect(frame->width, frame->height, cfg.trigger_fov_w,
                                       cfg.trigger_fov_h, 0, 0);
        draw->AddRect(map(static_cast<float>(trig_roi.x), static_cast<float>(trig_roi.y)),
                      map(static_cast<float>(trig_roi.x + trig_roi.w),
                          static_cast<float>(trig_roi.y + trig_roi.h)),
                      IM_COL32(255, 170, 80, 240), 0.0f, 0, Px(1.5f));
        ImVec2 center = map(frame->width * 0.5f, frame->height * 0.5f);
        draw->AddLine(ImVec2(center.x - Px(8), center.y), ImVec2(center.x + Px(8), center.y),
                      IM_COL32(255, 255, 255, 150));
        draw->AddLine(ImVec2(center.x, center.y - Px(8)), ImVec2(center.x, center.y + Px(8)),
                      IM_COL32(255, 255, 255, 150));

        if (state.pick_preset >= 0 && ImGui::IsItemHovered() && ImGui::IsMouseClicked(0)) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const float u = (mouse.x - image_pos.x) / image_size.x;
            const float v = (mouse.y - image_pos.y) / image_size.y;
            if (u >= 0.0f && u < 1.0f && v >= 0.0f && v < 1.0f) {
                const int px = (std::min)(frame->width - 1, static_cast<int>(u * frame->width));
                const int py = (std::min)(frame->height - 1, static_cast<int>(v * frame->height));
                // Sample the most saturated pixel in a 7x7 neighbourhood: a thin
                // highlight outline rarely lands exactly under the cursor and
                // edges are blended, which used to give a grey/desaturated pick.
                cb::Hsv hsv;
                float best_s = -1.0f;
                for (int sy = (std::max)(0, py - 3); sy <= (std::min)(frame->height - 1, py + 3); ++sy) {
                    for (int sx = (std::max)(0, px - 3); sx <= (std::min)(frame->width - 1, px + 3); ++sx) {
                        const uint8_t* p = frame->bgra.data() +
                                           static_cast<size_t>(sy) * frame->stride +
                                           static_cast<size_t>(sx) * 4;
                        const cb::Hsv candidate = cb::RgbToHsv(p[2], p[1], p[0]);
                        if (candidate.s > best_s) { best_s = candidate.s; hsv = candidate; }
                    }
                }
                const float tolerance = (std::max)(1.0f, cfg.tolerance);
                const int preset = state.pick_preset;
                ctx.cfg->Edit([&](cb::Config& c) {
                    c.colors[preset].range = cb::RangeAround(hsv, tolerance, tolerance);
                    c.colors[preset].enabled = true;
                });
                state.pick_preset = -1;
            }
        }
    }

    // ---- Bind capture ---------------------------------------------------------

    inline void SetBind(Context& ctx, int which, int kind, int key) {
        ctx.cfg->Edit([which, kind, key](cb::Config& c) {
            cb::Bind* bind = which == 1 ? &c.aim_bind : (which == 2 ? &c.trigger_bind : &c.toggle_bind);
            bind->kind = kind;
            bind->key = key;
        });
    }

    inline void UpdateBindCapture(Context& ctx) {
        auto& state = State();
        if (state.binding == 0) return;
        if (ImGui::GetIO().AppFocusLost) { state.binding = 0; return; }
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) { state.binding = 0; return; }
        if (ImGui::IsMouseDown(0)) return;   // ignore the click that armed capture

        // Mouse binds come from the MAKCU mask; a rising edge is the capture.
        if (ctx.makcu && ctx.makcu->Connected()) {
            const uint8_t mask = ctx.makcu->Buttons();
            const uint8_t rising = static_cast<uint8_t>(mask & ~state.capture_prev_mask);
            state.capture_prev_mask = mask;
            if (rising) {
                for (int bit = 0; bit < 5; ++bit) {
                    if (rising & (1u << bit)) {
                        SetBind(ctx, state.binding, 1, bit + 1);
                        state.binding = 0;
                        return;
                    }
                }
            }
        } else {
            // Without the MAKCU the local mouse can still pick the button index,
            // so the bind is configurable before PC1 is wired up. The same bit
            // is what the button stream will report once the device is online.
            static const int mouse_vks[5] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON,
                                              VK_XBUTTON1, VK_XBUTTON2 };
            for (int i = 0; i < 5; ++i) {
                if (GetAsyncKeyState(mouse_vks[i]) & 0x8000) {
                    SetBind(ctx, state.binding, 1, i + 1);
                    state.binding = 0;
                    return;
                }
            }
        }

        // Local keyboard fallback (and the main path when the MAKCU is not up).
        // Mouse VKs are skipped: those binds travel through the MAKCU mask.
        for (int key = 1; key < 256; ++key) {
            if (key == VK_ESCAPE) continue;
            if (key >= VK_LBUTTON && key <= VK_XBUTTON2) continue;
            if (GetAsyncKeyState(key) & 0x8000) {
                SetBind(ctx, state.binding, 2, key);
                state.binding = 0;
                return;
            }
        }
    }

    inline void EnsurePorts(Context& ctx) {
        auto& state = State();
        const int64_t now = NowMs();
        if (now - state.last_port_enum_ms < 1000 && !state.ports.empty()) return;
        state.last_port_enum_ms = now;

        state.ports.clear();
        state.ports.push_back("AUTO");
        for (const std::string& port : cb::MakcuDevice::EnumeratePorts())
            if (port != "AUTO") state.ports.push_back(port);

        const cb::Config cfg = ctx.cfg->Snapshot();
        bool found = false;
        for (const std::string& port : state.ports)
            if (port == cfg.com_port) found = true;
        if (!found) state.ports.push_back(cfg.com_port);

        state.port_options.clear();
        for (const std::string& port : state.ports) state.port_options.push_back(port.c_str());
    }

    // ---- Tabs ------------------------------------------------------------------

    inline void RenderMain(const Layout& layout, Context& ctx) {
        auto& state = State();
        cb::Config cfg = ctx.cfg->Snapshot();
        const cb::Config base = cfg;   // snapshot before edits, for the delta commit
        bool changed = false;

        Section(layout, "Master", 82);
        bool enabled = cfg.enabled;
        if (ToggleRow(layout, "Enable", "##Enable", 124, enabled)) {
            cfg.enabled = enabled;
            changed = true;
        }

        RowLabel(layout, "Mode", 164);
        const char* modes[] = { "Trigger only", "Aim only", "Both" };
        int mode = cfg.mode;
        if (ComboField(layout, "ModeCombo", 164, mode, modes, 3)) {
            cfg.mode = mode;
            changed = true;
        }

        Section(layout, "Enemy colors", 214);
        if (ColorBlock(layout, cfg, 0, "Purple", 256, state.pick_preset)) changed = true;
        if (ColorBlock(layout, cfg, 1, "Yellow", 322, state.pick_preset)) changed = true;
        if (ColorBlock(layout, cfg, 2, "Yellow 2", 388, state.pick_preset)) changed = true;

        if (FloatRow(layout, "Color tolerance", "Tolerance", 456, cfg.tolerance, 0.0f, 50.0f, "%.1f"))
            changed = true;
        if (StepperRow(layout, "Min pixels", "MinPixels", 496, cfg.min_pixels, 1, 50, "px"))
            changed = true;
        if (SliderRow(layout, "Join gaps", "DetectGap", 536, cfg.detect_gap, 0, 12, "%d px"))
            changed = true;

        const EngineStats engine = ctx.engine ? ctx.engine->Stats() : EngineStats{};
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(580)));
        ImGui::TextColored(UITheme::kMuted, "Engine %d fps · %llu frames · %llu detections",
                           engine.fps, static_cast<unsigned long long>(engine.frames),
                           static_cast<unsigned long long>(engine.detections));

        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(606)));
        ImGui::TextColored(UITheme::kMuted, "%s",
                           state.pick_preset >= 0
                               ? "Eyedropper armed: click the preview on the Video tab."
                               : "Tolerance widens S/V of every preset; 20-30 helps compressed streams.");
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(630)));
        ImGui::TextColored(UITheme::kMuted,
                           "Join gaps = outline bridging (JPEG), 0 = off. Aim uses at least 4 px; the trigger uses this value.");

        if (changed) ctx.cfg->UpdateDelta(base, cfg);
    }

    inline void RenderTrigger(const Layout& layout, Context& ctx) {
        cb::Config cfg = ctx.cfg->Snapshot();
        const cb::Config base = cfg;   // snapshot before edits, for the delta commit
        bool changed = false;

        Section(layout, "Trigger", 82);

        RowLabel(layout, "Weapon preset", 124);
        int weapon = cfg.weapon_preset;
        if (weapon < 0 || weapon >= cb::kWeaponCount) weapon = 0;
        if (ComboField(layout, "Weapon", 124, weapon, WeaponNames(), cb::kWeaponCount)) {
            cfg.weapon_preset = weapon;
            cfg.trigger_cooldown_ms = cb::kWeapons[weapon].cooldown_ms;
            cfg.hold_ms = cb::kWeapons[weapon].hold_ms;
            changed = true;
        }

        if (SliderRow(layout, "Cooldown", "Cooldown", 164, cfg.trigger_cooldown_ms, 1, 2000, "%d ms"))
            changed = true;
        if (SliderRow(layout, "Hold", "Hold", 204, cfg.hold_ms, 1, 200, "%d ms"))
            changed = true;
        if (SliderRow(layout, "Random jitter", "Rand", 244, cfg.hold_rand_ms, 0, 50, "±%d ms"))
            changed = true;
        if (SliderRow(layout, "Click count", "Clicks", 284, cfg.click_count, 1, 10, "%d"))
            changed = true;

        Section(layout, "Trigger FOV (video px, centred)", 332);
        if (StepperRow(layout, "Width", "TrigFovW", 374, cfg.trigger_fov_w, 1, 720, "px"))
            changed = true;
        if (StepperRow(layout, "Height", "TrigFovH", 414, cfg.trigger_fov_h, 1, 720, "px"))
            changed = true;
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(456)));
        ImGui::TextColored(UITheme::kMuted,
                           "Only pixels inside this crosshair box can fire. Keep it small (16-48 px).");

        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(500)));
        if (ImGui::Button("Send test click", ImVec2(Px(180), Px(32)))) {
            if (ctx.makcu && ctx.makcu->Connected()) {
                const int count = (std::max)(1, cfg.click_count);
                ctx.makcu->Send(cb::makcu::CmdClick(1, count, cfg.hold_ms));
            }
        }

        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(548)));
        ImGui::TextColored(UITheme::kMuted, "%s",
                           ctx.makcu && ctx.makcu->Connected()
                               ? "Click is injected by the MAKCU on PC1."
                               : "MAKCU disconnected: no click can be injected.");

        if (changed) ctx.cfg->UpdateDelta(base, cfg);
    }

    inline void RenderAim(const Layout& layout, Context& ctx) {
        cb::Config cfg = ctx.cfg->Snapshot();
        const cb::Config base = cfg;   // snapshot before edits, for the delta commit
        bool changed = false;

        const float gap = Px(28);
        const float half = (layout.right - layout.left - gap) * 0.5f;
        Layout left = layout;
        left.right = layout.left + half;
        left.control = left.left + Px(118);
        Layout right = layout;
        right.left = left.right + gap;
        right.control = right.left + Px(118);
        right.right = layout.right;

        Section(left, "Aim", 82);

        if (FloatRow(left, "Sensitivity", "Sens", 124, cfg.sens, 0.01f, 2.0f, "%.3f"))
            changed = true;

        RowLabel(left, "Resolution", 164);
        int preset = -1;
        for (int i = 0; i < cb::kAimPresetCount; ++i)
            if (cb::kAimPresets[i].width == cfg.game_width) preset = i;
        if (preset < 0) preset = 0;
        if (ComboField(left, "Resolution", 164, preset, AimPresetNames(), cb::kAimPresetCount)) {
            cfg.game_width = cb::kAimPresets[preset].width;
            cfg.hfov = cb::kAimPresets[preset].hfov;
            changed = true;
        }

        if (FloatRow(left, "Horizontal FOV", "Hfov", 204, cfg.hfov, 60.0f, 120.0f, "%.1f°"))
            changed = true;
        if (SliderRow(left, "Video covers", "SourceGameW", 244, cfg.source_game_width,
                      0, cfg.game_width, "%d px"))
            changed = true;
        {
            const int cover_px = cfg.source_game_width > 0 ? cfg.source_game_width : cfg.game_width;
            const float cover_deg = CoverDegrees(cfg, cover_px);
            ImGui::SetCursorScreenPos(ImVec2(left.left, left.origin.y + Px(274)));
            ImGui::TextColored(UITheme::kMuted, "Covers %d px = %.1f° · 0 = full game",
                               cover_px, cover_deg);
        }

        RowLabel(left, "Model", 308);
        const char* models[] = { "8 ms", "16 ms", "32 ms" };
        int model_index = cfg.aim_model_ms == 8 ? 0 : (cfg.aim_model_ms == 32 ? 2 : 1);
        if (ComboField(left, "Model", 308, model_index, models, 3)) {
            cfg.aim_model_ms = model_index == 0 ? 8 : (model_index == 2 ? 32 : 16);
            changed = true;
        }
        if (SliderRow(left, "Latency comp.", "Latency", 348, cfg.aim_latency_ms,
                      0, 300, "%d ms"))
            changed = true;
        if (SliderRow(left, "Humanize", "Humanize", 388, cfg.aim_humanize_ms,
                      10, 250, "%d ms"))
            changed = true;
        if (SliderRow(left, "Assist", "Assist", 428, cfg.aim_assist_pct,
                      0, 100, "%d%%"))
            changed = true;
        if (SliderRow(left, "Target hold", "Hold", 468, cfg.aim_hold_ms,
                      0, 500, "%d ms"))
            changed = true;
        if (ToggleRow(left, "Lock axes", "Lock", 508, cfg.aim_lock_mouse))
            changed = true;

        ImGui::SetCursorScreenPos(ImVec2(left.left, left.origin.y + Px(544)));
        ImGui::TextColored(UITheme::kMuted, "Assist presets");

        const float preset_gap = Px(6);
        const float preset_w =
            (left.right - left.left - preset_gap * (cb::kAssistPresetCount - 1)) /
            static_cast<float>(cb::kAssistPresetCount);
        for (int i = 0; i < cb::kAssistPresetCount; ++i) {
            const cb::AssistPreset& preset = cb::kAssistPresets[i];
            const bool active = cb::AssistPresetMatches(cfg, preset);
            ImGui::SetCursorScreenPos(
                ImVec2(left.left + static_cast<float>(i) * (preset_w + preset_gap),
                       left.origin.y + Px(568)));
            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button, UITheme::kAccent);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                                      ImVec4(0.51f, 0.41f, 1.0f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                                      ImVec4(0.36f, 0.27f, 0.82f, 1.0f));
            }
            char label[64];
            std::snprintf(label, sizeof(label), "%s##Preset%d", preset.name, i);
            if (ImGui::Button(label, ImVec2(preset_w, Px(28)))) {
                cb::ApplyAssistPreset(cfg, preset);
                changed = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", preset.detail);
            if (active) ImGui::PopStyleColor(3);
        }

        ImGui::SetCursorScreenPos(ImVec2(left.left, left.origin.y + Px(602)));
        if (cfg.aim_lock_mouse) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f),
                               "Lock axes ON · experimental, can freeze the mouse");
        } else {
            ImGui::TextColored(UITheme::kMuted,
                               "Presets set model, latency, settle, assist, hold and band.");
        }

        Section(right, "Target filtering", 82);
        if (FloatRow(right, "Deadband", "Deadband", 124, cfg.aim_deadband_px,
                     0.0f, 50.0f, "%.1f px")) {
            if (cfg.aim_hysteresis_px < cfg.aim_deadband_px)
                cfg.aim_hysteresis_px = cfg.aim_deadband_px;
            changed = true;
        }
        if (FloatRow(right, "Hysteresis", "Hysteresis", 164, cfg.aim_hysteresis_px,
                     cfg.aim_deadband_px, 100.0f, "%.1f px"))
            changed = true;
        ImGui::SetCursorScreenPos(ImVec2(right.left, right.origin.y + Px(204)));
        ImGui::TextColored(UITheme::kMuted, "Stop inside deadband; resume outside hysteresis.");
        ImGui::SetCursorScreenPos(ImVec2(right.left, right.origin.y + Px(220)));
        ImGui::TextColored(UITheme::kMuted, "Hysteresis is clamped to at least the deadband.");

        Section(right, "Aim FOV box (video pixels)", 254);
        if (StepperRow(right, "Width", "FovW", 296, cfg.fov_w, 1, 720, "px")) changed = true;
        if (StepperRow(right, "Height", "FovH", 336, cfg.fov_h, 1, 720, "px")) changed = true;
        if (SliderRow(right, "Offset X", "OffX", 376, cfg.fov_off_x, -720, 720, "%d")) changed = true;
        if (SliderRow(right, "Offset Y", "OffY", 416, cfg.fov_off_y, -720, 720, "%d")) changed = true;

        RowLabel(right, "Shape", 456);
        const char* shapes[] = { "Square", "Circle" };
        int shape = cfg.fov_shape;
        if (ComboField(right, "Shape", 456, shape, shapes, 2)) {
            cfg.fov_shape = shape;
            changed = true;
        }

        Section(right, "Planner status", 508);
        const EngineStats engine = ctx.engine ? ctx.engine->Stats() : EngineStats{};
        char line[192];
        ImGui::SetCursorScreenPos(ImVec2(right.left, right.origin.y + Px(546)));
        ImGui::TextColored(UITheme::kMuted, "%.96s",
                           engine.aim_version.empty() ? "ABCurves: not loaded"
                                                      : engine.aim_version.c_str());
        ImGui::SetCursorScreenPos(ImVec2(right.left, right.origin.y + Px(566)));
        std::snprintf(line, sizeof(line), "Model %d ms · %s", engine.aim_model_ms,
                      engine.profile_embedded ? "embedded profile" : "CB.profile");
        ImGui::TextColored(UITheme::kMuted, "%s", line);
        ImGui::SetCursorScreenPos(ImVec2(right.left, right.origin.y + Px(586)));
        std::snprintf(line, sizeof(line), "State %s · %s · hand-over %.0f%%",
                      engine.aim_engaged ? "engaged" : "idle",
                      engine.aim_assisted ? "assisting"
                                          : (engine.aim_deadband ? "deadband" : "manual"),
                      engine.aim_weight * 100.0f);
        ImGui::TextColored(engine.aim_engaged ? UITheme::kText : UITheme::kMuted, "%s", line);
        ImGui::SetCursorScreenPos(ImVec2(right.left, right.origin.y + Px(606)));
        std::snprintf(line, sizeof(line), "%llu generated · %llu sent · %d pending · %llu dropped",
                      static_cast<unsigned long long>(engine.aim_generated),
                      static_cast<unsigned long long>(engine.aim_reports),
                      engine.aim_pending,
                      static_cast<unsigned long long>(engine.aim_dropped));
        ImGui::TextColored(UITheme::kMuted, "%s", line);
        ImGui::SetCursorScreenPos(ImVec2(right.left, right.origin.y + Px(626)));
        std::snprintf(line, sizeof(line), "ABCurves obs: %llu ok · %llu rejected (stale %llu, order %llu, dup %llu)",
                      static_cast<unsigned long long>(engine.aim_accepted),
                      static_cast<unsigned long long>(engine.aim_rejected),
                      static_cast<unsigned long long>(engine.aim_stale),
                      static_cast<unsigned long long>(engine.aim_order),
                      static_cast<unsigned long long>(engine.aim_duplicate));
        ImGui::TextColored(UITheme::kMuted, "%.110s", line);
        ImGui::SetCursorScreenPos(ImVec2(right.left, right.origin.y + Px(646)));
        ImGui::TextColored(UITheme::kMuted, "%.96s", engine.aim_status.c_str());

        if (changed) ctx.cfg->UpdateDelta(base, cfg);
    }

    inline void StatusChip(ImDrawList* draw, ImVec2 at, float& cursor, const char* label, bool on) {
        const ImVec2 text = ImGui::CalcTextSize(label);
        const ImVec2 lo(at.x + cursor, at.y);
        const ImVec2 hi(lo.x + text.x + Px(18), lo.y + Px(26));
        draw->AddRectFilled(lo, hi,
                            ImGui::GetColorU32(on ? UITheme::kAccent
                                                  : ImVec4(0.09f, 0.09f, 0.13f, 1.0f)), Px(5));
        draw->AddRect(lo, hi,
                      ImGui::GetColorU32(on ? UITheme::kAccent
                                            : ImVec4(0.16f, 0.16f, 0.22f, 1.0f)), Px(5));
        draw->AddText(ImVec2(lo.x + Px(9), lo.y + Px(5)),
                      ImGui::GetColorU32(on ? ImVec4(1, 1, 1, 1) : UITheme::kMuted), label);
        cursor += text.x + Px(18) + Px(8);
    }

    inline void DrawPreviewBox(ImVec2 box_min, ImVec2 box_max, const char* title) {
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(box_min, box_max, IM_COL32(12, 12, 20, 255), Px(6));
        draw->AddRect(box_min, box_max, IM_COL32(40, 40, 56, 255), Px(6));
        ImGui::SetCursorScreenPos(ImVec2(box_min.x + Px(10), box_min.y + Px(8)));
        ImGui::TextColored(UITheme::kMuted, "%s", title);
    }

    inline void RenderMonitor(const Layout& layout, Context& ctx) {
        auto& state = State();
        const cb::Config cfg = ctx.cfg->Snapshot();
        const VideoStats stats = ctx.video ? ctx.video->Stats() : VideoStats{};
        const EngineStats engine = ctx.engine ? ctx.engine->Stats() : EngineStats{};
        FramePtr frame = ctx.video ? ctx.video->Latest() : nullptr;
        const long long age = frame ? static_cast<long long>(NowMs() - frame->timestamp_ms) : -1;
        const bool det_found = frame != nullptr && age >= 0 && age < 1000 && engine.det_found;
        const bool trig_found = frame != nullptr && age >= 0 && age < 1000 && engine.trig_found;
        auto* draw = ImGui::GetWindowDrawList();

        Section(layout, "Live status", 82);
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(116)));
        ImGui::TextColored(UITheme::kMuted,
                           "FPS %d · packets %llu · skipped %llu · incomplete %llu · bad decode %llu · %dx%d",
                           stats.fps, static_cast<unsigned long long>(stats.packets),
                           static_cast<unsigned long long>(stats.skipped),
                           static_cast<unsigned long long>(stats.incomplete),
                           static_cast<unsigned long long>(stats.bad_decode), stats.width, stats.height);
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(138)));
        if (ctx.video && ctx.video->Running()) {
            ImGui::TextColored(UITheme::kMuted, "Frame age %lld ms · last sender %s", age,
                               stats.last_packet_from.empty() ? "-" : stats.last_packet_from.c_str());
        } else if (!state.video_error.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", state.video_error.c_str());
        } else {
            ImGui::TextColored(UITheme::kMuted, "Receiver stopped: press Apply on the Video tab.");
        }

        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(162)));
        if (det_found) {
            ImGui::TextColored(ImVec4(0.36f, 0.86f, 0.52f, 1.0f),
                               "Target: %d px @ (%.1f, %.1f) · crosshair: %s · engine %d fps · loop %d/s · detect %d ms/s · binds %d ms/s",
                               engine.det_pixels, engine.det_cx, engine.det_cy,
                               trig_found ? "FOUND" : "none", engine.fps,
                               engine.loop_hz, engine.detect_ms, engine.bind_ms);
        } else {
            ImGui::TextColored(UITheme::kMuted,
                               "Target: none · crosshair: %s · engine %d fps · loop %d/s · detect %d ms/s · binds %d ms/s",
                               trig_found ? "FOUND" : "none", engine.fps,
                               engine.loop_hz, engine.detect_ms, engine.bind_ms);
        }

        Section(layout, "Inputs", 198);
        char chip[64];
        float cursor = 0.0f;
        const ImVec2 chip_origin(layout.left, layout.origin.y + Px(234));
        std::snprintf(chip, sizeof(chip), "Bot %s", engine.bot_enabled ? "ON" : "OFF");
        StatusChip(draw, chip_origin, cursor, chip, engine.bot_enabled);
        std::snprintf(chip, sizeof(chip), "Aim %s", engine.aim_held ? "HELD" : "idle");
        StatusChip(draw, chip_origin, cursor, chip, engine.aim_held);
        std::snprintf(chip, sizeof(chip), "Trigger %s", engine.trigger_held ? "HELD" : "idle");
        StatusChip(draw, chip_origin, cursor, chip, engine.trigger_held);
        std::snprintf(chip, sizeof(chip), "Target %s", det_found ? "FOUND" : "none");
        StatusChip(draw, chip_origin, cursor, chip, det_found);
        std::snprintf(chip, sizeof(chip), "Crosshair %s", trig_found ? "FOUND" : "none");
        StatusChip(draw, chip_origin, cursor, chip, trig_found);

        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(274)));
        ImGui::TextUnformatted("MAKCU buttons");
        const uint8_t mask = ctx.makcu && ctx.makcu->Connected() ? ctx.makcu->Buttons() : 0;
        for (int i = 0; i < 5; ++i) {
            const bool down = ((mask >> i) & 1u) != 0;
            const ImVec2 pos(layout.control + Px(static_cast<float>(i) * 62.0f),
                             layout.origin.y + Px(270));
            draw->AddRectFilled(pos, ImVec2(pos.x + Px(54), pos.y + Px(28)),
                                down ? ImGui::GetColorU32(UITheme::kAccent)
                                     : IM_COL32(24, 24, 36, 255), Px(5));
            char label[8];
            std::snprintf(label, sizeof(label), "MB%d", i + 1);
            const ImVec2 text_size = ImGui::CalcTextSize(label);
            draw->AddText(ImVec2(pos.x + (Px(54) - text_size.x) * 0.5f, pos.y + Px(6)),
                          ImGui::GetColorU32(down ? ImVec4(1, 1, 1, 1) : UITheme::kMuted), label);
        }
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(308)));
        ImGui::TextColored(UITheme::kMuted, "Binds: Aim %s · Trigger %s · Master %s",
                           BindText(cfg.aim_bind).c_str(), BindText(cfg.trigger_bind).c_str(),
                           BindText(cfg.toggle_bind).c_str());
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(326)));
        ImGui::TextColored(UITheme::kMuted,
                           "ABCurves %d ms · %s · assist %.0f%% · %llu reports · %.72s",
                           engine.aim_model_ms,
                           engine.aim_engaged ? "engaged" : "idle",
                           static_cast<double>(cfg.aim_assist_pct),
                           static_cast<unsigned long long>(engine.aim_reports),
                           engine.aim_status.c_str());

        Section(layout, "Receiver frame and bot view", 342);
        const float top = layout.origin.y + Px(382);
        const float bottom = layout.origin.y + ImGui::GetIO().DisplaySize.y - Px(44);
        const float gap = Px(12);
        const float box_w = (layout.right - layout.left - gap) * 0.5f;
        const ImVec2 left_min(layout.left, top);
        const ImVec2 left_max(left_min.x + box_w, bottom);
        const ImVec2 right_min(left_max.x + gap, top);
        const ImVec2 right_max(layout.right, bottom);

        DrawPreviewBox(left_min, left_max, "Receiver frame");
        DrawPreviewBox(right_min, right_max, "Bot view · green = target · orange = ABCurves");

        if (!frame || frame->width <= 0 || frame->height <= 0) {
            ImGui::SetCursorScreenPos(ImVec2(left_min.x + Px(10), left_min.y + Px(30)));
            ImGui::TextColored(UITheme::kMuted, "No frame: start the video source.");
            return;
        }

        BotView& view = MonitorView();
        BuildBotView(view, *frame, cfg);

        ImVec2 raw_pos, bot_pos;
        float raw_scale = 1.0f, bot_scale = 1.0f;
        const bool raw_ok = DrawImage(Preview(), ctx.device, ctx.context, frame->bgra.data(),
                                      frame->stride, frame->width, frame->height,
                                      static_cast<uint64_t>(frame->timestamp_ms),
                                      left_min, left_max, Px(10), raw_pos, raw_scale);
        const bool bot_ok = view.valid &&
            DrawImage(BotPreview(), ctx.device, ctx.context, view.bgra.data(),
                      view.width * 4, view.width, view.height, view.src_key,
                      right_min, right_max, Px(10), bot_pos, bot_scale);
        if (!raw_ok || !bot_ok) {
            ImGui::SetCursorScreenPos(ImVec2(left_min.x + Px(10), left_min.y + Px(30)));
            ImGui::TextColored(UITheme::kMuted, "Preview texture unavailable.");
            return;
        }

        ImGui::SetCursorScreenPos(ImVec2(right_min.x + Px(10), right_max.y - Px(24)));
        ImGui::TextColored(UITheme::kMuted, "%d matched px · %d color ranges · %s",
                           view.matches, view.ranges,
                           view.ranges == 0 ? "no colors enabled" : "detector colors enabled");

        auto map = [&](float x, float y) {
            return ImVec2(bot_pos.x + x * bot_scale, bot_pos.y + y * bot_scale);
        };
        const float roi_cx = view.roi.x + view.roi.w * 0.5f;
        const float roi_cy = view.roi.y + view.roi.h * 0.5f;
        if (cfg.fov_shape == 1) {
            draw->AddCircle(map(roi_cx, roi_cy), (std::min)(view.roi.w, view.roi.h) * 0.5f * bot_scale,
                            IM_COL32(160, 140, 255, 220), 32, Px(1.5f));
        } else {
            draw->AddRect(map(static_cast<float>(view.roi.x), static_cast<float>(view.roi.y)),
                          map(static_cast<float>(view.roi.x + view.roi.w),
                              static_cast<float>(view.roi.y + view.roi.h)),
                          IM_COL32(160, 140, 255, 220), 0.0f, 0, Px(1.5f));
        }

        // ABCurves trail: the engine stores the crosshair's recent movement in
        // frame pixels relative to the centre. Old points drift away from the
        // centre as the camera moves, leaving an orange path behind the aim.
        if (engine.aim_trail_count > 0) {
            const float cross_x = view.width * 0.5f;
            const float cross_y = view.height * 0.5f;
            // Draw the whole path. The old code reset the polyline whenever a
            // point left the aim FOV, which turned any longer movement into a
            // row of disconnected dashes. The FOV box is a detection region,
            // not a clip rectangle for the diagnostic trail.
            const std::int64_t trail_now = NowMs();
            int previous = -1;
            for (int i = 0; i < engine.aim_trail_count; ++i) {
                const cb::AimTrailPoint& p = engine.aim_trail[i];
                const float px = cross_x + p.x;
                const float py = cross_y + p.y;
                if (previous >= 0) {
                    const cb::AimTrailPoint& q = engine.aim_trail[previous];
                    const float age = std::clamp(
                        static_cast<float>(trail_now - p.ms) /
                            static_cast<float>(cb::AimTrail::kLifetimeMs),
                        0.0f, 1.0f);
                    const int alpha = static_cast<int>(255.0f * (1.0f - age) * 0.95f);
                    const ImVec2 a = map(cross_x + q.x, cross_y + q.y);
                    const ImVec2 b = map(px, py);
                    draw->AddLine(a, b, IM_COL32(255, 90, 20, alpha / 4), Px(5.0f));
                    draw->AddLine(a, b, IM_COL32(255, 145, 40, alpha), Px(2.0f));
                }
                previous = i;
            }

            const cb::AimTrailPoint& head = engine.aim_trail[engine.aim_trail_count - 1];
            if (trail_now - head.ms < 250) {
                draw->AddCircleFilled(map(cross_x, cross_y), Px(2.5f),
                                      IM_COL32(255, 190, 80, 235));
            }
        }

        if (det_found && engine.det_pixels > 0) {
            const ImVec2 p = map(engine.det_cx, engine.det_cy);
            draw->AddCircle(p, Px(7), IM_COL32(80, 255, 130, 255), 20, Px(2.0f));
            draw->AddLine(ImVec2(p.x - Px(12), p.y), ImVec2(p.x - Px(9), p.y),
                          IM_COL32(80, 255, 130, 255), Px(1.5f));
            draw->AddLine(ImVec2(p.x + Px(9), p.y), ImVec2(p.x + Px(12), p.y),
                          IM_COL32(80, 255, 130, 255), Px(1.5f));
            draw->AddLine(ImVec2(p.x, p.y - Px(12)), ImVec2(p.x, p.y - Px(9)),
                          IM_COL32(80, 255, 130, 255), Px(1.5f));
            draw->AddLine(ImVec2(p.x, p.y + Px(9)), ImVec2(p.x, p.y + Px(12)),
                          IM_COL32(80, 255, 130, 255), Px(1.5f));
        }

        // Trigger box and its own target (orange), for verifying that the
        // trigger only fires when the crosshair is actually covered.
        const RectI trig_roi = FovRect(view.width, view.height, cfg.trigger_fov_w,
                                       cfg.trigger_fov_h, 0, 0);
        draw->AddRect(map(static_cast<float>(trig_roi.x), static_cast<float>(trig_roi.y)),
                      map(static_cast<float>(trig_roi.x + trig_roi.w),
                          static_cast<float>(trig_roi.y + trig_roi.h)),
                      IM_COL32(255, 170, 80, 240), 0.0f, 0, Px(1.5f));
        if (cfg.mode != 0 && trig_found && engine.trig_pixels > 0) {
            const ImVec2 p = map(engine.trig_cx, engine.trig_cy);
            draw->AddCircle(p, Px(5), IM_COL32(255, 170, 80, 255), 16, Px(2.0f));
        }
    }

    inline void RenderVideo(const Layout& layout, Context& ctx) {
        auto& state = State();
        cb::Config cfg = ctx.cfg->Snapshot();
        const cb::Config base = cfg;   // snapshot before edits, for the delta commit
        bool changed = false;

        Section(layout, "Video source", 82);

        RowLabel(layout, "Source", 124);
        const char* sources[] = { "Local screen", "UDP video" };
        int source = cfg.source == 0 ? 0 : 1;
        if (ComboField(layout, "Source", 124, source, sources, 2)) {
            cfg.source = source;
            changed = true;
        }

        if (!state.bind_ip_init) {
            std::snprintf(state.bind_ip, sizeof(state.bind_ip), "%s", cfg.bind_ip.c_str());
            state.bind_ip_init = true;
        }
        RowLabel(layout, "Bind IP", 164);
        if (TextFieldRow(layout, "BindIp", 164, state.bind_ip, sizeof(state.bind_ip))) {
            cfg.bind_ip = state.bind_ip;
            changed = true;
        }

        if (SliderRow(layout, "Port", "Port", 204, cfg.port, 1, 65535, "%d")) changed = true;

        RowLabel(layout, "Decode scale", 244);
        const char* scales[] = { "1/8", "1/4", "1/2", "1/1" };
        int scale = (std::max)(0, (std::min)(cfg.decode_scale, 3));
        if (ComboField(layout, "Decode", 244, scale, scales, 4)) {
            cfg.decode_scale = scale;
            changed = true;
        }
        if (changed) ctx.cfg->UpdateDelta(base, cfg);

        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(284)));
        if (ImGui::Button("Apply", ImVec2(Px(110), Px(32)))) {
            state.video_error.clear();
            if (ctx.video) {
                ctx.video->Stop();
                if (cfg.source == 1) {
                    ctx.video->SetDecodeScale(cfg.decode_scale);
                    std::string error;
                    if (!ctx.video->Start(cfg.bind_ip, cfg.port, &error)) state.video_error = error;
                }
            }
        }
        ImGui::SetCursorScreenPos(ImVec2(layout.left + Px(122), layout.origin.y + Px(284)));
        if (ImGui::Button("Disconnect", ImVec2(Px(120), Px(32)))) {
            if (ctx.video) ctx.video->Stop();
            state.video_error.clear();
        }

        if (ctx.video && ctx.video->Running()) {
            ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(322)));
            ImGui::TextColored(UITheme::kMuted, "Receiver running on %s:%d",
                               cfg.bind_ip.c_str(), cfg.port);
        } else if (!state.video_error.empty()) {
            ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(322)));
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", state.video_error.c_str());
        } else {
            ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(322)));
            ImGui::TextColored(UITheme::kMuted, "Receiver stopped");
        }

        const VideoStats stats = ctx.video ? ctx.video->Stats() : VideoStats{};
        FramePtr latest = ctx.video ? ctx.video->Latest() : nullptr;
        const long long age = latest ? static_cast<long long>(NowMs() - latest->timestamp_ms) : -1;
        const int cover_px = cfg.source_game_width > 0 ? cfg.source_game_width : cfg.game_width;
        const float cover_deg = CoverDegrees(cfg, cover_px);
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(350)));
        ImGui::TextColored(UITheme::kMuted,
                           "FPS %d · skipped %llu · incomplete %llu · bad decode %llu · %dx%d · covers %.1f°",
                           stats.fps, static_cast<unsigned long long>(stats.skipped),
                           static_cast<unsigned long long>(stats.incomplete),
                           static_cast<unsigned long long>(stats.bad_decode), stats.width, stats.height,
                           cover_deg);
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(372)));
        ImGui::TextColored(UITheme::kMuted, "Age %lld ms · packets %llu from %s", age,
                           static_cast<unsigned long long>(stats.packets),
                           stats.last_packet_from.empty() ? "-" : stats.last_packet_from.c_str());

        const bool no_packets = ctx.video && ctx.video->Running() && stats.packets == 0;
        const bool overlay_missing = cfg.source == 0 && state.overlay_unavailable;
        const bool small_crop = cfg.source_game_width > 0 && cfg.game_width > 0 &&
                                cfg.source_game_width * 8 < cfg.game_width;
        float preview_y = 400.0f;
        if (no_packets) {
            ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(392)));
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f),
                               "No datagrams on UDP %d.", cfg.port);
            ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(412)));
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f),
                               "OBS: Recording > Output to URL, then Start Recording; allow UDP in.");
            preview_y = 446.0f;
        } else if (small_crop) {
            ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(392)));
            ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.35f, 1.0f),
                               "Small crop: the bot sees only %d game px (%.1f°). Enemies outside it are invisible.",
                               cover_px, cover_deg);
            preview_y = 416.0f;
        } else if (overlay_missing) {
            ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(392)));
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f),
                               "FOV outline unavailable: screen-capture exclusion was refused.");
            preview_y = 416.0f;
        }

        RenderPreview(ctx, layout, preview_y);
    }

    inline void RenderMakcu(const Layout& layout, Context& ctx) {
        auto& state = State();
        cb::Config cfg = ctx.cfg->Snapshot();
        EnsurePorts(ctx);

        Section(layout, "MAKCU serial", 82);

        RowLabel(layout, "COM port", 124);
        int port_index = 0;
        for (size_t i = 0; i < state.ports.size(); ++i)
            if (state.ports[i] == cfg.com_port) { port_index = static_cast<int>(i); break; }
        if (ComboField(layout, "ComPort", 124, port_index, state.port_options.data(),
                       static_cast<int>(state.port_options.size()))) {
            const std::string chosen = state.ports[static_cast<size_t>(port_index)];
            ctx.cfg->Edit([chosen](cb::Config& c) { c.com_port = chosen; });
        }

        RowLabel(layout, "Baud rate", 164);
        const char* bauds[] = { "4000000", "115200" };
        int baud_index = cfg.baud == 115200 ? 1 : 0;
        if (ComboField(layout, "Baud", 164, baud_index, bauds, 2)) {
            const int chosen = baud_index == 1 ? 115200 : 4000000;
            ctx.cfg->Edit([chosen](cb::Config& c) { c.baud = chosen; });
        }

        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(204)));
        if (ImGui::Button("Connect", ImVec2(Px(110), Px(32)))) {
            if (ctx.makcu) {
                std::string error;
                if (ctx.makcu->Connect(cfg.com_port, cfg.baud, &error))
                    state.makcu_status = "Connected: " + ctx.makcu->Version() + " @ " +
                                         std::to_string(ctx.makcu->Baud());
                else
                    state.makcu_status = "Connect failed: " + error;
            }
        }
        ImGui::SetCursorScreenPos(ImVec2(layout.left + Px(122), layout.origin.y + Px(204)));
        if (ImGui::Button("Disconnect", ImVec2(Px(120), Px(32)))) {
            if (ctx.makcu) ctx.makcu->Disconnect();
            state.makcu_status = "Disconnected";
        }

        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(246)));
        if (ctx.makcu && ctx.makcu->Connected()) {
            ImGui::TextColored(UITheme::kMuted, "%s", state.makcu_status.c_str());
        } else {
            // A stale "Connected: ..." must never outlive the link.
            const bool failed = state.makcu_status.rfind("Connect failed", 0) == 0;
            ImGui::TextColored(UITheme::kMuted, "%s",
                               failed ? state.makcu_status.c_str() : "Disconnected");
        }

        const uint8_t mask = ctx.makcu && ctx.makcu->Connected() ? ctx.makcu->Buttons() : 0;
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(286)));
        ImGui::TextUnformatted("Buttons");
        for (int i = 0; i < 5; ++i) {
            const bool down = ((mask >> i) & 1u) != 0;
            ImVec2 pos(layout.control + Px(static_cast<float>(i) * 62.0f), layout.origin.y + Px(280));
            ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + Px(54), pos.y + Px(28)),
                                                      down ? ImGui::GetColorU32(UITheme::kAccent)
                                                           : IM_COL32(24, 24, 36, 255), Px(5));
            char label[8];
            std::snprintf(label, sizeof(label), "MB%d", i + 1);
            ImVec2 text_size = ImGui::CalcTextSize(label);
            ImGui::GetWindowDrawList()->AddText(
                ImVec2(pos.x + (Px(54) - text_size.x) * 0.5f, pos.y + Px(6)),
                ImGui::GetColorU32(down ? ImVec4(1, 1, 1, 1) : UITheme::kMuted), label);
        }

        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(330)));
        if (ImGui::Button("Test move", ImVec2(Px(110), Px(32)))) {
            if (ctx.makcu) ctx.makcu->Send(cb::makcu::CmdMove(50, 0));
        }
        ImGui::SetCursorScreenPos(ImVec2(layout.left + Px(122), layout.origin.y + Px(330)));
        if (ImGui::Button("Test click", ImVec2(Px(110), Px(32)))) {
            if (ctx.makcu) ctx.makcu->Send(cb::makcu::CmdClick(1, 1, 30));
        }

        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(380)));
        ImGui::TextColored(UITheme::kMuted, "%s",
                           ctx.makcu && ctx.makcu->Connected()
                               ? "USB2 = COM to this PC, USB3 = mouse to the game PC."
                               : "Connect the MAKCU: aim, trigger and binds depend on it.");
    }

    inline void BindRow(const Layout& layout, const char* label, int which, const cb::Bind& bind,
                        float y, Context& ctx) {
        auto& state = State();
        RowLabel(layout, label, y);
        ImGui::PushID(which);

        const bool listening = state.binding == which;
        const std::string text = listening ? "Press mouse/key..." : BindText(bind);
        ImGui::SetCursorScreenPos(ImVec2(layout.control, layout.origin.y + Px(y)));
        if (ImGui::Button((text + "###capture").c_str(), ImVec2(Px(230), Px(32)))) {
            state.binding = which;
            state.capture_prev_mask = (ctx.makcu && ctx.makcu->Connected()) ? ctx.makcu->Buttons() : 0;
        }
        if (listening)
            ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                                ImGui::GetColorU32(UITheme::kAccent), Px(5));

        int mode = bind.mode == 1 ? 1 : 0;
        const char* modes[] = { "Hold", "Toggle" };
        ImGui::SetCursorScreenPos(ImVec2(layout.control + Px(244), layout.origin.y + Px(y + 4)));
        ImGui::SetNextItemWidth(Px(130));
        if (ImGui::Combo("##mode", &mode, modes, 2)) {
            ctx.cfg->Edit([which, mode](cb::Config& c) {
                cb::Bind* b = which == 1 ? &c.aim_bind : (which == 2 ? &c.trigger_bind : &c.toggle_bind);
                b->mode = mode;
            });
        }
        ImGui::PopID();
    }

    inline void RenderBinds(const Layout& layout, Context& ctx) {
        auto& state = State();
        const cb::Config cfg = ctx.cfg->Snapshot();

        Section(layout, "Binds", 82);
        BindRow(layout, "Aim", 1, cfg.aim_bind, 130, ctx);
        BindRow(layout, "Trigger", 2, cfg.trigger_bind, 188, ctx);
        BindRow(layout, "Master toggle", 3, cfg.toggle_bind, 246, ctx);

        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(314)));
        ImGui::TextColored(UITheme::kMuted, "%s",
                           state.binding ? "Listening: press a mouse button or a key. Esc cancels."
                                         : "Click Bind, then press the input you want to use.");

        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(344)));
        ImGui::TextColored(UITheme::kMuted, "%s",
                           "Mouse binds use the MAKCU button stream when connected; without it the local");
        ImGui::SetCursorScreenPos(ImVec2(layout.left, layout.origin.y + Px(364)));
        ImGui::TextColored(UITheme::kMuted, "%s",
                           "mouse still picks the button. Keyboard binds fall back to local keys.");
    }

    inline void Render(Context& ctx, bool& should_exit) {
        auto& state = State();
        if (!ctx.cfg) return;

        if (state.tab != state.last_tab) {
            state.binding = 0;
            state.pick_preset = -1;
            state.last_tab = state.tab;
        }

        UpdateBindCapture(ctx);

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("CB Menu", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
            ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings);
        ImVec2 origin = ImGui::GetWindowPos();
        ImVec2 size = ImGui::GetWindowSize();
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(origin, ImVec2(origin.x + Px(64), origin.y + size.y), IM_COL32(14, 14, 23, 255));
        draw->AddLine(ImVec2(origin.x + Px(64), origin.y), ImVec2(origin.x + Px(64), origin.y + size.y),
                      IM_COL32(23, 23, 34, 255));
        draw->AddLine(ImVec2(origin.x + Px(64), origin.y + Px(58)),
                      ImVec2(origin.x + size.x, origin.y + Px(58)), IM_COL32(23, 23, 34, 255));

        ImGui::SetCursorScreenPos(ImVec2(origin.x + Px(21), origin.y + Px(20)));
        ImGui::PushFont(UITheme::heading_font);
        ImGui::TextColored(UITheme::kAccent, "CB");
        ImGui::PopFont();

        const char* tab_names[7] = { "Main", "Monitor", "Trigger", "Aim",
                                     "Video", "Makcu", "Binds" };
        ImGui::SetCursorScreenPos(ImVec2(origin.x + Px(52), origin.y + Px(21)));
        ImGui::TextColored(UITheme::kMuted, "· %s", tab_names[state.tab]);
        for (int i = 0; i < 7; ++i)
            RailButton(i, ImVec2(origin.x + Px(10), origin.y + Px(80 + static_cast<float>(i) * 56)),
                       tab_names[i]);

        ImVec2 close(origin.x + size.x - Px(46), origin.y + Px(14));
        ImGui::SetCursorScreenPos(close);
        TransparentButtonColors();
        if (ImGui::Button("##Close", ImVec2(Px(28), Px(28)))) should_exit = true;
        ImU32 close_color = ImGui::GetColorU32(ImGui::IsItemHovered() ? UITheme::kText : UITheme::kMuted);
        ImGui::PopStyleColor(3);
        draw->AddLine(ImVec2(close.x + Px(10), close.y + Px(10)),
                      ImVec2(close.x + Px(18), close.y + Px(18)), close_color, Px(1.4f));
        draw->AddLine(ImVec2(close.x + Px(18), close.y + Px(10)),
                      ImVec2(close.x + Px(10), close.y + Px(18)), close_color, Px(1.4f));

        Layout layout{ origin.x + Px(94), origin.x + Px(268), origin.x + size.x - Px(38), origin };
        switch (state.tab) {
        case 0: RenderMain(layout, ctx); break;
        case 1: RenderMonitor(layout, ctx); break;
        case 2: RenderTrigger(layout, ctx); break;
        case 3: RenderAim(layout, ctx); break;
        case 4: RenderVideo(layout, ctx); break;
        case 5: RenderMakcu(layout, ctx); break;
        default: RenderBinds(layout, ctx); break;
        }

        ImGui::SetCursorScreenPos(ImVec2(layout.left, origin.y + size.y - Px(30)));
        ImGui::TextColored(UITheme::kMuted, "Insert to hide menu");
        ImGui::End();
    }
}
