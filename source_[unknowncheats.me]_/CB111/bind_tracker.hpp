#pragma once
#include <cstdint>

#include <windows.h>

#include "config.hpp"
#include "makcu.hpp"

// Maps the physical inputs bridged by the MAKCU to the three configured binds.
// Mouse buttons come from the button-mask stream; keyboard state is polled with
// km.isdown when the link is up, falling back to GetAsyncKeyState locally.
class BindTracker {
public:
    void Reset() {
        aim_ = Slot{};
        trigger_ = Slot{};
        master_ = Slot{};
        last_poll_ms_ = 0;
        kb_aim_ = kb_trigger_ = kb_toggle_ = false;
    }

    void Update(const cb::Config& cfg, cb::MakcuDevice* makcu, int64_t now_ms,
                bool* aim_held, bool* trigger_held, bool* master_held, bool* master_edge) {
        const bool link = makcu != nullptr && makcu->Connected();
        const uint8_t mask = link ? makcu->Buttons() : 0;

        if (now_ms - last_poll_ms_ >= kPollMs) {
            last_poll_ms_ = now_ms;
            kb_aim_ = ReadKey(cfg.aim_bind, link, makcu, kb_aim_);
            kb_trigger_ = ReadKey(cfg.trigger_bind, link, makcu, kb_trigger_);
            kb_toggle_ = ReadKey(cfg.toggle_bind, link, makcu, kb_toggle_);
        }

        const bool raw_aim = RawState(cfg.aim_bind, link, mask, kb_aim_);
        const bool raw_trigger = RawState(cfg.trigger_bind, link, mask, kb_trigger_);
        const bool raw_master = RawState(cfg.toggle_bind, link, mask, kb_toggle_);

        const bool master_rising = raw_master && !master_.raw;

        Apply(cfg.aim_bind, raw_aim, aim_);
        Apply(cfg.trigger_bind, raw_trigger, trigger_);
        Apply(cfg.toggle_bind, raw_master, master_);

        if (aim_held) *aim_held = aim_.active;
        if (trigger_held) *trigger_held = trigger_.active;
        if (master_held) *master_held = master_.active;
        if (master_edge) *master_edge = master_rising;
    }

private:
    struct Slot {
        bool raw = false;
        bool latched = false;
        bool active = false;
    };

    // MAKCU key names for km.isdown; nullptr when the VK has no known name.
    static const char* KeyName(int vk) {
        if (vk >= 'A' && vk <= 'Z') {
            static char lower[26];
            static bool init = false;
            if (!init) {
                for (int i = 0; i < 26; ++i) lower[i] = static_cast<char>('a' + i);
                init = true;
            }
            return &lower[vk - 'A'];
        }
        if (vk >= '0' && vk <= '9') {
            static char digits[10];
            static bool init = false;
            if (!init) {
                for (int i = 0; i < 10; ++i) digits[i] = static_cast<char>('0' + i);
                init = true;
            }
            return &digits[vk - '0'];
        }
        if (vk >= VK_F1 && vk <= VK_F12) {
            static const char* fkeys[12] = { "f1", "f2", "f3", "f4", "f5", "f6",
                                             "f7", "f8", "f9", "f10", "f11", "f12" };
            return fkeys[vk - VK_F1];
        }
        switch (vk) {
        case VK_SPACE: return "space";
        case VK_TAB: return "tab";
        case VK_RETURN: return "enter";
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return "shift";
        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return "ctrl";
        case VK_MENU: case VK_LMENU: case VK_RMENU: return "alt";
        case VK_ESCAPE: return "esc";
        case VK_BACK: return "backspace";
        case VK_DELETE: return "delete";
        case VK_INSERT: return "insert";
        case VK_HOME: return "home";
        case VK_END: return "end";
        case VK_PRIOR: return "pageup";
        case VK_NEXT: return "pagedown";
        case VK_UP: return "up";
        case VK_DOWN: return "down";
        case VK_LEFT: return "left";
        case VK_RIGHT: return "right";
        case VK_CAPITAL: return "capslock";
        default: return nullptr;
        }
    }

    static bool ReadKey(const cb::Bind& bind, bool link, cb::MakcuDevice* makcu, bool previous) {
        if (bind.kind != 2 || bind.key <= 0) return false;

        if (link) {
            const char* name = KeyName(bind.key);
            if (name) {
                bool down = previous;
                if (makcu->QueryIsDown(name, kQueryTimeoutMs, &down)) return down;
            }
        }
        return (GetAsyncKeyState(bind.key) & 0x8000) != 0;
    }

    static bool RawState(const cb::Bind& bind, bool link, uint8_t mask, bool keyboard_state) {
        if (bind.kind == 1) {
            if (!link || bind.key < 1 || bind.key > 5) return false;
            return ((mask >> (bind.key - 1)) & 1u) != 0;
        }
        if (bind.kind == 2) return keyboard_state;
        return false;
    }

    static void Apply(const cb::Bind& bind, bool raw, Slot& slot) {
        if (bind.kind == 0) {
            slot = Slot{};
            return;
        }
        if (bind.mode == 1) {
            if (raw && !slot.raw) slot.latched = !slot.latched;
            slot.active = slot.latched;
        } else {
            slot.active = raw;
        }
        slot.raw = raw;
    }

    static constexpr int64_t kPollMs = 20;
    static constexpr int kQueryTimeoutMs = 12;

    Slot aim_;
    Slot trigger_;
    Slot master_;
    int64_t last_poll_ms_ = 0;
    bool kb_aim_ = false;
    bool kb_trigger_ = false;
    bool kb_toggle_ = false;
};
