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
            if (got.size() >= 3) break;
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
}
