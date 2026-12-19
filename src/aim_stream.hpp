#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace cb {

// Consumes scheduled integer reports. Normally this is a 1 kHz output clock;
// if the device cannot sustain that rate, every report that became due is
// merged into one command so the queue cannot fall permanently behind.
class AimStream {
public:
    using Sender = std::function<bool(int dx, int dy)>;
    static constexpr int kMaxPending = 128;   // hard cap (latency budget upper bound)
    static constexpr int kBackpressureAt = 64; // merge oldest reports before saturation

    AimStream() = default;
    ~AimStream();

    AimStream(const AimStream&) = delete;
    AimStream& operator=(const AimStream&) = delete;

    void Start(Sender sender);
    void Stop();
    void Push(int dx, int dy);                    // due immediately
    void PushAt(std::int64_t due_ms, int dx, int dy);
    // Drop stale/overflow queued reports. Does not touch planner/ABCurves state.
    void Trim(std::int64_t now_ms, int max_pending, std::int64_t max_age_ms);
    void Clear();

    int Pending() const;
    // Number of nonzero planner reports actually written. A coalesced command
    // carries more than one report but still counts every one.
    std::uint64_t Sent() const { return sent_.load(); }
    std::uint64_t Dropped() const { return dropped_.load(); }
    // Reports merged by backpressure (displacement preserved, timing coarsened).
    std::uint64_t Coalesced() const { return coalesced_.load(); }
    std::uint64_t Commands() const { return commands_.load(); }
    std::uint64_t Failed() const { return failed_.load(); }
    // Cumulative counts actually written to the device. The Monitor trail uses
    // them to reconstruct the camera path without touching the send thread.
    // The totals are signed, so a monotonic generation identifies a restart;
    // the totals alone cannot distinguish a wrap from genuine left/up motion.
    std::int64_t SentDx() const { return sent_dx_.load(); }
    std::int64_t SentDy() const { return sent_dy_.load(); }
    std::uint64_t Generation() const { return generation_.load(); }

private:
    struct Report {
        std::int64_t due_ms = 0;
        int dx = 0;
        int dy = 0;
        std::uint32_t count = 1;   // original reports represented (for coalescing)
    };

    void Loop();

    mutable std::mutex mu_;
    std::deque<Report> queue_;
    Sender sender_;
    std::thread thread_;
    std::atomic<bool> stop_{ false };
    bool timer_active_ = false;
    std::atomic<std::uint64_t> sent_{ 0 };
    std::atomic<std::uint64_t> dropped_{ 0 };
    std::atomic<std::uint64_t> coalesced_{ 0 };
    std::atomic<std::uint64_t> commands_{ 0 };
    std::atomic<std::uint64_t> failed_{ 0 };
    std::atomic<std::int64_t> sent_dx_{ 0 };
    std::atomic<std::int64_t> sent_dy_{ 0 };
    std::atomic<std::uint64_t> generation_{ 0 };
};

} // namespace cb
