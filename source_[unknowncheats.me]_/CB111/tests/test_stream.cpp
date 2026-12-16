#include "../aim_stream.hpp"

#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "test_util.hpp"

namespace {

std::int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

void RunStreamTests() {
    std::mutex mu;
    std::vector<std::pair<int, int>> got;
    cb::AimStream stream;
    stream.Start([&](int dx, int dy) {
        std::lock_guard<std::mutex> lock(mu);
        got.push_back({ dx, dy });
        return true;
    });

    const std::int64_t now = NowMs();
    stream.PushAt(now + 30, 1, 2);
    stream.PushAt(now, 3, 4);
    stream.PushAt(now + 15, 0, 0);   // texture pause: consumed, never sent
    stream.PushAt(now + 45, 5, 6);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
    while (std::chrono::steady_clock::now() < deadline) {
        {
            std::lock_guard<std::mutex> lock(mu);
            if (got.size() >= 3 && stream.Sent() >= 3) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    {
        std::lock_guard<std::mutex> lock(mu);
        CHECK(got.size() == 3);
        if (got.size() == 3) {
            CHECK(got[0].first == 3 && got[0].second == 4);
            CHECK(got[1].first == 1 && got[1].second == 2);
            CHECK(got[2].first == 5 && got[2].second == 6);
        }
    }
    CHECK(stream.Pending() == 0);
    CHECK(stream.Sent() == 3);
    CHECK(stream.SentDx() == 9);
    CHECK(stream.SentDy() == 12);

    stream.Stop();
    stream.Push(9, 9);
    CHECK(stream.Pending() <= cb::AimStream::kMaxPending);
    stream.Clear();

    {   // Bounded queue drops the oldest report, never grows without limit.
        cb::AimStream bounded;
        for (int i = 0; i < cb::AimStream::kMaxPending + 20; ++i)
            bounded.PushAt(NowMs() + 10000, i, -i);
        CHECK(bounded.Pending() == cb::AimStream::kMaxPending);
        CHECK(bounded.Dropped() == 20);
    }

    {   // A failed device write must not move the Monitor trail.
        cb::AimStream failing;
        failing.Start([](int, int) { return false; });
        failing.PushAt(NowMs(), 4, 5);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
        while (std::chrono::steady_clock::now() < deadline && failing.Pending() > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        CHECK(failing.Sent() == 0);
        CHECK(failing.SentDx() == 0);
        CHECK(failing.SentDy() == 0);
        failing.Stop();
    }

    {   // A sender slower than 1 kHz must not lose the queue: merge the reports
        // that became due into one command. This is the production failure mode
        // on a saturated serial link, where the old code discarded every report
        // as late and the crosshair never moved.
        cb::AimStream slow;
        slow.Start([](int, int) {
            std::this_thread::sleep_for(std::chrono::microseconds(1500));
            return true;
        });
        const std::int64_t start = NowMs();
        for (int i = 0; i < 120; ++i) slow.PushAt(start + i, 1, 0);

        const auto slow_deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
        while (std::chrono::steady_clock::now() < slow_deadline &&
               (slow.Pending() > 0 || slow.Sent() < 120)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(slow.Sent() == 120);
        CHECK(slow.SentDx() == 120);
        CHECK(slow.Dropped() == 0);
        CHECK(slow.Failed() == 0);
        CHECK(slow.Commands() > 0);
        CHECK(slow.Commands() < slow.Sent());   // at least one merge happened
        slow.Stop();
    }
}
