#pragma once
#include <cstdint>

namespace cb {

// One point of the Monitor's ABCurves trail, in decoded video pixels relative
// to the current crosshair (the frame centre).
struct AimTrailPoint {
    float x = 0.0f;
    float y = 0.0f;
    std::int64_t ms = 0;
};

// Screen-space trail of the crosshair's recent ABCurves movement. Every
// executed relative report shifts the scene opposite to the camera, so old
// points move away from the centre while the newest point stays on the
// crosshair. Points are sampled every 16 ms (and on large jumps) and expire
// after 1.4 s.
class AimTrail {
public:
    static constexpr int kMaxPoints = 192;
    static constexpr std::int64_t kLifetimeMs = 1400;
    static constexpr std::int64_t kSampleMs = 16;
    static constexpr float kMaxSegmentPx = 2.0f;

    void Reset() {
        count_ = 0;
        last_ms_ = 0;
    }

    // dx/dy are native counts just written to the device. pixels_per_count
    // converts them to the Monitor's video-pixel scale.
    void AddCounts(int dx, int dy, float pixels_per_count, std::int64_t now_ms) {
        if ((dx == 0 && dy == 0) || !(pixels_per_count > 0.0f)) return;

        const float shift_x = static_cast<float>(dx) * pixels_per_count;
        const float shift_y = static_cast<float>(dy) * pixels_per_count;
        for (int i = 0; i < count_; ++i) {
            points_[i].x -= shift_x;
            points_[i].y -= shift_y;
        }

        const bool due = count_ == 0 || now_ms - last_ms_ >= kSampleMs;
        bool jumped = false;
        if (count_ > 0) {
            const float x = points_[count_ - 1].x;
            const float y = points_[count_ - 1].y;
            jumped = x * x + y * y > kMaxSegmentPx * kMaxSegmentPx;
        }
        if (due || jumped) Append(now_ms);
    }

    void Prune(std::int64_t now_ms) {
        int drop = 0;
        while (drop < count_ && now_ms - points_[drop].ms > kLifetimeMs) ++drop;
        if (drop == 0) return;
        for (int i = drop; i < count_; ++i) points_[i - drop] = points_[i];
        count_ -= drop;
    }

    int Count() const { return count_; }
    const AimTrailPoint* Points() const { return points_; }

private:
    void Append(std::int64_t now_ms) {
        if (count_ == kMaxPoints) {
            for (int i = 1; i < count_; ++i) points_[i - 1] = points_[i];
            --count_;
        }
        points_[count_++] = AimTrailPoint{ 0.0f, 0.0f, now_ms };
        last_ms_ = now_ms;
    }

    AimTrailPoint points_[kMaxPoints];
    int count_ = 0;
    std::int64_t last_ms_ = 0;
};

// Converts the sender's net cumulative totals into per-frame deltas. The
// totals are signed sums, so a genuine left/up movement is a negative delta;
// only a new AimStream generation means the counters restarted. Treating every
// negative delta as a wrap silently discarded half of the trail.
class AimTrailCursor {
public:
    struct Delta {
        int dx = 0;
        int dy = 0;
    };

    Delta Consume(std::uint64_t generation, std::int64_t sent_dx, std::int64_t sent_dy) {
        if (generation != generation_) {
            Reset(generation, sent_dx, sent_dy);
            return {};
        }
        const std::int64_t dx = sent_dx - seen_dx_;
        const std::int64_t dy = sent_dy - seen_dy_;
        seen_dx_ = sent_dx;
        seen_dy_ = sent_dy;
        return Delta{ static_cast<int>(dx), static_cast<int>(dy) };
    }

    void Reset(std::uint64_t generation, std::int64_t sent_dx, std::int64_t sent_dy) {
        generation_ = generation;
        seen_dx_ = sent_dx;
        seen_dy_ = sent_dy;
    }

private:
    std::uint64_t generation_ = 0;
    std::int64_t seen_dx_ = 0;
    std::int64_t seen_dy_ = 0;
};

} // namespace cb
