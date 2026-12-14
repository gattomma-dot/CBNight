#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace cb {

// Consumes scheduled integer reports at a 1 kHz cadence. The planner runs on the
// engine thread; this thread owns only the output clock, so a slow detection
// frame cannot collapse a 16-32 ms segment into one jump.
class AimStream {
public:
    using Sender = std::function<bool(int dx, int dy)>;
    static constexpr int kMaxPending = 128;   // 128 ms latency budget

    AimStream() = default;
    ~AimStream();

    AimStream(const AimStream&) = delete;
    AimStream& operator=(const AimStream&) = delete;

    void Start(Sender sender);
    void Stop();
    void Push(int dx, int dy);                    // due immediately
    void PushAt(std::int64_t due_ms, int dx, int dy);
    void Clear();

    int Pending() const;
    std::uint64_t Sent() const { return sent_.load(); }
    std::uint64_t Dropped() const { return dropped_.load(); }

private:
    struct Report {
        std::int64_t due_ms = 0;
        int dx = 0;
        int dy = 0;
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
};

} // namespace cb
