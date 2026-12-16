#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#include <windows.h>

#include "config.hpp"
#include "makcu.hpp"

// Maps the physical inputs bridged by the MAKCU to the three configured binds.
// Mouse buttons come from the button-mask stream; keyboard state is polled with
// km.isdown on a dedicated thread, falling back to GetAsyncKeyState locally.
//
// The serial query is a blocking round trip (up to 12 ms). Doing it on the
// engine thread stalled the aim/trigger loop every 20 ms and capped it at
// roughly 65 fps; the engine now only reads an atomic snapshot.
class BindTracker {
public:
    BindTracker() : poller_(&BindTracker::PollLoop, this) {}

    ~BindTracker() {
        stop_.store(true);
        if (poller_.joinable()) poller_.join();
    }

    BindTracker(const BindTracker&) = delete;
    BindTracker& operator=(const BindTracker&) = delete;

    void Reset() {
        aim_ = Slot{};
        trigger_ = Slot{};
        master_ = Slot{};
        kb_mask_.store(0);
        aim_vk_.store(0);
        trigger_vk_.store(0);
        toggle_vk_.store(0);
    }

    void Update(const cb::Config& cfg, cb::MakcuDevice* makcu, int64_t now_ms,
                bool* aim_held, bool* trigger_held, bool* master_held, bool* master_edge) {
        (void)now_ms;
        makcu_.store(makcu);

        // Published for the poller. Kind 2 is keyboard; anything else is not.
        aim_vk_.store(cfg.aim_bind.kind == 2 ? cfg.aim_bind.key : 0);
        trigger_vk_.store(cfg.trigger_bind.kind == 2 ? cfg.trigger_bind.key : 0);
        toggle_vk_.store(cfg.toggle_bind.kind == 2 ? cfg.toggle_bind.key : 0);

        const uint8_t bits = kb_mask_.load();
        const bool kb_aim = (bits & 1u) != 0;
        const bool kb_trigger = (bits & 2u) != 0;
        const bool kb_toggle = (bits & 4u) != 0;

        const bool link = makcu != nullptr && makcu->Connected();
        const uint8_t mask = link ? makcu->Buttons() : 0;

        const bool raw_aim = RawState(cfg.aim_bind, link, mask, kb_aim);
        const bool raw_trigger = RawState(cfg.trigger_bind, link, mask, kb_trigger);
        const bool raw_master = RawState(cfg.toggle_bind, link, mask, kb_toggle);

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

    static bool ReadKeyVk(int vk, bool link, cb::MakcuDevice* makcu, bool previous) {
        if (vk <= 0) return false;

        if (link) {
            const char* name = KeyName(vk);
            if (name) {
                bool down = previous;
                if (makcu->QueryIsDown(name, kQueryTimeoutMs, &down)) return down;
            }
        }
        return (GetAsyncKeyState(vk) & 0x8000) != 0;
    }

    void PollLoop() {
        while (!stop_.load()) {
            cb::MakcuDevice* makcu = makcu_.load();
            const bool link = makcu != nullptr && makcu->Connected();
            const uint8_t previous = kb_mask_.load();

            const int keys[3] = { aim_vk_.load(), trigger_vk_.load(), toggle_vk_.load() };
            uint8_t bits = 0;
            for (int i = 0; i < 3; ++i) {
                if (ReadKeyVk(keys[i], link, makcu, (previous >> i) & 1u)) bits |= 1u << i;
            }
            kb_mask_.store(bits);

            // Sleep in small slices so destruction does not wait a full period.
            for (int slept = 0; slept < kPollMs && !stop_.load(); slept += 2)
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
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

    static constexpr int kPollMs = 20;
    static constexpr int kQueryTimeoutMs = 12;

    Slot aim_;
    Slot trigger_;
    Slot master_;

    std::atomic<bool> stop_{ false };
    std::thread poller_;
    std::atomic<cb::MakcuDevice*> makcu_{ nullptr };
    std::atomic<int> aim_vk_{ 0 };
    std::atomic<int> trigger_vk_{ 0 };
    std::atomic<int> toggle_vk_{ 0 };
    std::atomic<uint8_t> kb_mask_{ 0 };
};
