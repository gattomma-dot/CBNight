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

constexpr int kMaxCommandDelta = 32767;

int TakeCommandDelta(std::int64_t* value) {
    if (*value > kMaxCommandDelta) {
        *value -= kMaxCommandDelta;
        return kMaxCommandDelta;
    }
    if (*value < -kMaxCommandDelta) {
        *value += kMaxCommandDelta;
        return -kMaxCommandDelta;
    }
    const int out = static_cast<int>(*value);
    *value = 0;
    return out;
}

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
    coalesced_.store(0);
    commands_.store(0);
    failed_.store(0);
    sent_dx_.store(0);
    sent_dy_.store(0);
    // The signed totals restart at zero. A new generation tells the Monitor
    // trail this is a restart, not a genuine negative movement.
    generation_.fetch_add(1);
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

    // Backpressure: when the sender/serial lags, merge the oldest queued
    // reports into the next instead of letting the queue grow to the hard cap
    // and then losing motion. Drain already coalesces all due reports into one
    // command, so this preserves displacement and timing order while bounding
    // latency. (This also covers the case where drain is blocked in sender_.)
    while (static_cast<int>(queue_.size()) >= kBackpressureAt && queue_.size() > 1) {
        queue_[1].dx += queue_[0].dx;
        queue_[1].dy += queue_[0].dy;
        queue_[1].count += queue_[0].count;
        queue_.pop_front();
        // Merged, not lost: displacement preserved.
        coalesced_.fetch_add(1);
    }

    // Hard cap safety (should rarely trigger after the merge above).
    while (static_cast<int>(queue_.size()) >= kMaxPending && !queue_.empty()) {
        if (queue_.size() > 1) {
            queue_[1].dx += queue_[0].dx;
            queue_[1].dy += queue_[0].dy;
            queue_[1].count += queue_[0].count;
            queue_.pop_front();
            // Merged, not lost.
            coalesced_.fetch_add(1);
        } else {
            // Single-slot squeeze: nowhere to merge displacement into.
            dropped_.fetch_add(queue_[0].count);
            queue_.pop_front();
            break;
        }
    }

    // Keep the queue ordered by due time even if the caller submits a batch
    // out of order. Stable for equal deadlines.
    size_t pos = queue_.size();
    while (pos > 0 && queue_[pos - 1].due_ms > due_ms) --pos;
    queue_.insert(queue_.begin() + static_cast<std::ptrdiff_t>(pos),
                  Report{ due_ms, dx, dy, 1 });
}

void AimStream::Trim(std::int64_t now_ms, int max_pending, std::int64_t max_age_ms) {
    if (max_pending < 0) max_pending = 0;
    if (max_age_ms < 0) max_age_ms = 0;
    std::lock_guard<std::mutex> lock(mu_);
    const std::int64_t min_due = now_ms - max_age_ms;
    while (!queue_.empty()) {
        const Report& r = queue_.front();
        // Drop stale reports (older than max_age_ms relative to now).
        if (r.due_ms < min_due) {
            queue_.pop_front();
            dropped_.fetch_add(1);
            continue;
        }
        break;
    }
    // Keep only the freshest max_pending reports (preserve tail / latest motion).
    while (static_cast<int>(queue_.size()) > max_pending) {
        queue_.pop_front();
        dropped_.fetch_add(1);
    }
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
        std::int64_t dx = 0;
        std::int64_t dy = 0;
        std::uint64_t reports = 0;
        {
            std::lock_guard<std::mutex> lock(mu_);
            // Drain everything that is due, not just one report. A device write
            // can take longer than 1 ms on a slow link or under load; consuming
            // only one report per tick would then accumulate a backlog forever
            // and every later report would be discarded as late.
            while (!queue_.empty() && queue_.front().due_ms <= now) {
                const Report report = queue_.front();
                queue_.pop_front();
                dx += report.dx;
                dy += report.dy;
                reports += report.count;
            }
        }

        if ((dx != 0 || dy != 0) && sender_) {
            // Merge the reports that became due into output commands. The
            // displacement total is unchanged: the planner's absolute position
            // still matches the physical camera, only the packet boundaries
            // move when the link cannot keep the ideal 1 ms cadence.
            std::int64_t remaining_x = dx;
            std::int64_t remaining_y = dy;
            bool ok = true;
            while (remaining_x != 0 || remaining_y != 0) {
                const int cmd_x = TakeCommandDelta(&remaining_x);
                const int cmd_y = TakeCommandDelta(&remaining_y);
                if (!sender_(cmd_x, cmd_y)) {
                    ok = false;
                    break;
                }
                sent_dx_.fetch_add(cmd_x);
                sent_dy_.fetch_add(cmd_y);
                commands_.fetch_add(1);
            }
            if (ok)
                sent_.fetch_add(reports);
            else
                failed_.fetch_add(reports);
        }

        // A zero report is a real 1 ms texture pause: consume its slot instead
        // of immediately sending the next sample.
        next += std::chrono::milliseconds(1);
        const auto current = clock::now();
        if (next < current - std::chrono::milliseconds(5)) next = current;
        if (next > current) std::this_thread::sleep_until(next);
    }
}

} // namespace cb
