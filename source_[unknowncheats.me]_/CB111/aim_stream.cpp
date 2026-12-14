#include "aim_stream.hpp"

#include <chrono>
#include <utility>

#include <windows.h>

namespace cb {
namespace {

std::int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

constexpr std::int64_t kMaxLatenessMs = 30;

} // namespace

AimStream::~AimStream() {
    Stop();
}

void AimStream::Start(Sender sender) {
    Stop();
    {
        std::lock_guard<std::mutex> lock(mu_);
        queue_.clear();
    }
    sender_ = std::move(sender);
    sent_.store(0);
    dropped_.store(0);
    stop_.store(false);
    timeBeginPeriod(1);
    timer_active_ = true;
    thread_ = std::thread(&AimStream::Loop, this);
}

void AimStream::Stop() {
    stop_.store(true);
    if (thread_.joinable()) thread_.join();
    {
        std::lock_guard<std::mutex> lock(mu_);
        queue_.clear();
    }
    if (timer_active_) {
        timeEndPeriod(1);
        timer_active_ = false;
    }
}

void AimStream::Push(int dx, int dy) {
    PushAt(NowMs(), dx, dy);
}

void AimStream::PushAt(std::int64_t due_ms, int dx, int dy) {
    const std::int64_t now = NowMs();
    if (due_ms < now) due_ms = now;

    std::lock_guard<std::mutex> lock(mu_);
    while (static_cast<int>(queue_.size()) >= kMaxPending) {
        queue_.pop_front();
        dropped_.fetch_add(1);
    }
    // Keep the queue ordered by due time even if the caller submits a batch
    // out of order. Stable for equal deadlines.
    size_t pos = queue_.size();
    while (pos > 0 && queue_[pos - 1].due_ms > due_ms) --pos;
    queue_.insert(queue_.begin() + static_cast<std::ptrdiff_t>(pos),
                  Report{ due_ms, dx, dy });
}

void AimStream::Clear() {
    std::lock_guard<std::mutex> lock(mu_);
    queue_.clear();
}

int AimStream::Pending() const {
    std::lock_guard<std::mutex> lock(mu_);
    return static_cast<int>(queue_.size());
}

void AimStream::Loop() {
    using clock = std::chrono::steady_clock;
    auto next = clock::now();

    while (!stop_.load()) {
        const std::int64_t now = NowMs();
        Report report;
        bool have = false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (!queue_.empty() && queue_.front().due_ms <= now) {
                report = queue_.front();
                queue_.pop_front();
                have = true;
            }
        }

        if (have) {
            if (report.due_ms + kMaxLatenessMs < now) {
                dropped_.fetch_add(1);
            } else if ((report.dx != 0 || report.dy != 0) && sender_) {
                sender_(report.dx, report.dy);
                sent_.fetch_add(1);
            }
            // A zero report is a real 1 ms texture pause: consume its slot
            // instead of immediately sending the next sample.
        }

        next += std::chrono::milliseconds(1);
        const auto current = clock::now();
        if (next < current - std::chrono::milliseconds(5)) next = current;
        if (next > current) std::this_thread::sleep_until(next);
    }
}

} // namespace cb
