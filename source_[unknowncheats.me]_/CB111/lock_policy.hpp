#pragma once
#include <cstdint>

namespace cb {

// Safety governor for the optional physical-axis lock.
//
// Locking is only safe while the assist is actually writing reports: if the
// planner stalls just outside the deadband, the old policy kept the lock for
// the whole pursuit and the physical mouse stayed frozen. This policy requires
// recent injected motion and also caps continuous ownership, so a stuck state
// machine or a dropped unlock can never hold the mouse for more than a moment.
class LockPolicy {
public:
    static constexpr std::int64_t kMotionTailMs = 80;   // keep through short gaps
    static constexpr std::int64_t kMaxHoldMs = 600;     // hard ownership ceiling
    static constexpr std::int64_t kCooldownMs = 150;    // release window after the cap

    // wanted: the assist still wants ownership. motion_ms: last time a nonzero
    // report was actually written to the device; 0 means none this engagement.
    bool Update(std::int64_t now_ms, bool wanted, std::int64_t motion_ms) {
        if (!wanted) {
            Release();
            return false;
        }
        if (locked_ && now_ms - since_ms_ >= kMaxHoldMs) {
            Release();
            cooldown_until_ms_ = now_ms + kCooldownMs;
            return false;
        }
        if (!locked_ && now_ms < cooldown_until_ms_) return false;

        const bool moving = motion_ms > 0 && now_ms - motion_ms <= kMotionTailMs;
        if (!moving) {
            Release();
            return false;
        }
        if (!locked_) {
            locked_ = true;
            since_ms_ = now_ms;
        }
        return true;
    }

    bool Locked() const { return locked_; }

    void Reset() {
        locked_ = false;
        since_ms_ = 0;
        cooldown_until_ms_ = 0;
    }

private:
    void Release() {
        locked_ = false;
        since_ms_ = 0;
    }

    bool locked_ = false;
    std::int64_t since_ms_ = 0;
    std::int64_t cooldown_until_ms_ = 0;
};

} // namespace cb
