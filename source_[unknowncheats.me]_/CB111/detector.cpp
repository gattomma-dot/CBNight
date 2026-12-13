#include "detector.hpp"

#include <algorithm>

namespace {

struct Match {
    int x, y;
    int dist2;
};

} // namespace

RectI FovRect(int frame_w, int frame_h, int fov_w, int fov_h, int off_x, int off_y) {
    RectI r;
    r.w = (std::min)(fov_w, frame_w);
    r.h = (std::min)(fov_h, frame_h);
    if (r.w < 0) r.w = 0;
    if (r.h < 0) r.h = 0;
    r.x = (frame_w - r.w) / 2 + off_x;
    r.y = (frame_h - r.h) / 2 + off_y;
    r.x = (std::max)(0, (std::min)(r.x, frame_w - r.w));
    r.y = (std::max)(0, (std::min)(r.y, frame_h - r.h));
    return r;
}

Detection Detect(const Frame& frame, const RectI& roi, const cb::HsvRange* ranges, int range_count,
                 int min_pixels, bool circular) {
    Detection out;
    if (frame.width <= 0 || frame.height <= 0 || frame.stride <= 0 || frame.bgra.empty()) return out;
    if (!ranges || range_count <= 0) return out;

    const int x0 = (std::max)(0, roi.x);
    const int y0 = (std::max)(0, roi.y);
    const int x1 = (std::min)(frame.width, roi.x + roi.w);
    const int y1 = (std::min)(frame.height, roi.y + roi.h);
    if (x1 <= x0 || y1 <= y0) return out;

    const float center_x = roi.x + roi.w * 0.5f;
    const float center_y = roi.y + roi.h * 0.5f;
    const float radius = (std::min)(roi.w, roi.h) * 0.5f;
    const float radius2 = radius * radius;

    // Pass 1: nearest matching pixel to the ROI centre.
    bool have_seed = false;
    Match seed{ 0, 0, 0 };
    int total_matches = 0;
    for (int y = y0; y < y1; ++y) {
        const uint8_t* row = frame.bgra.data() + static_cast<size_t>(y) * frame.stride;
        for (int x = x0; x < x1; ++x) {
            const float dx = x + 0.5f - center_x;
            const float dy = y + 0.5f - center_y;
            if (circular && dx * dx + dy * dy > radius2) continue;
            const uint8_t* px = row + static_cast<size_t>(x) * 4;
            if (!cb::HsvMatchesAny(cb::RgbToHsv(px[2], px[1], px[0]), ranges, range_count)) continue;
            ++total_matches;
            const int dist2 = static_cast<int>(dx * dx + dy * dy);
            if (!have_seed || dist2 < seed.dist2) { seed = Match{ x, y, dist2 }; have_seed = true; }
        }
    }
    if (!have_seed) return out;

    // Pass 2: centroid of matches within 6 px (Chebyshev) of the seed.
    double sum_x = 0.0, sum_y = 0.0;
    int count = 0;
    for (int y = (std::max)(y0, seed.y - 6); y <= (std::min)(y1 - 1, seed.y + 6); ++y) {
        const uint8_t* row = frame.bgra.data() + static_cast<size_t>(y) * frame.stride;
        for (int x = (std::max)(x0, seed.x - 6); x <= (std::min)(x1 - 1, seed.x + 6); ++x) {
            const float dx = x + 0.5f - center_x;
            const float dy = y + 0.5f - center_y;
            if (circular && dx * dx + dy * dy > radius2) continue;
            const uint8_t* px = row + static_cast<size_t>(x) * 4;
            if (!cb::HsvMatchesAny(cb::RgbToHsv(px[2], px[1], px[0]), ranges, range_count)) continue;
            sum_x += x;
            sum_y += y;
            ++count;
        }
    }
    if (count < min_pixels) return out;

    out.found = true;
    out.cx = static_cast<float>(sum_x / count);
    out.cy = static_cast<float>(sum_y / count);
    out.pixels = count;
    (void)total_matches;
    return out;
}
