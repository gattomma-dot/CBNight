#include "detector.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

// Scratch buffers reused across calls: detection runs once per frame, and
// allocating a few hundred KB per frame would add avoidable CPU load.
thread_local std::vector<uint8_t> g_mask;
thread_local std::vector<int> g_stack;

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

    const int w = x1 - x0;
    const int h = y1 - y0;
    const float center_x = roi.x + roi.w * 0.5f;
    const float center_y = roi.y + roi.h * 0.5f;
    const float radius = (std::min)(roi.w, roi.h) * 0.5f;
    const float radius2 = radius * radius;

    // Pass 1: boolean mask of matching pixels inside the ROI. RgbMatchesAny
    // rejects dark/desaturated pixels before the hue conversion, which is what
    // keeps a 60-120 fps engine affordable on an old CPU.
    g_mask.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0);
    int total_matches = 0;
    for (int y = y0; y < y1; ++y) {
        const uint8_t* row = frame.bgra.data() + static_cast<size_t>(y) * frame.stride;
        for (int x = x0; x < x1; ++x) {
            if (circular) {
                const float dx = x + 0.5f - center_x;
                const float dy = y + 0.5f - center_y;
                if (dx * dx + dy * dy > radius2) continue;
            }
            const uint8_t* px = row + static_cast<size_t>(x) * 4;
            if (!cb::RgbMatchesAny(px[2], px[1], px[0], ranges, range_count)) continue;
            g_mask[static_cast<size_t>(y - y0) * w + (x - x0)] = 1;
            ++total_matches;
        }
    }
    if (total_matches < min_pixels) return out;

    // Pass 2: 8-connected components. Pick the component whose nearest pixel is
    // closest to the ROI centre, then return its full centroid. Averaging only a
    // fixed 13x13 window around one seed (the old method) biased the centre
    // toward the nearest outline edge and missed most of a thin silhouette.
    double best_sum_x = 0.0, best_sum_y = 0.0;
    int best_count = 0;
    float best_dist2 = std::numeric_limits<float>::max();

    for (int sy = 0; sy < h; ++sy) {
        for (int sx = 0; sx < w; ++sx) {
            const size_t seed = static_cast<size_t>(sy) * w + sx;
            if (g_mask[seed] != 1) continue;

            g_stack.clear();
            g_stack.push_back(static_cast<int>(seed));
            g_mask[seed] = 2;

            double sum_x = 0.0, sum_y = 0.0;
            int count = 0;
            float min_dist2 = std::numeric_limits<float>::max();

            while (!g_stack.empty()) {
                const int index = g_stack.back();
                g_stack.pop_back();
                const int yy = index / w;
                const int xx = index - yy * w;

                sum_x += static_cast<double>(x0 + xx);
                sum_y += static_cast<double>(y0 + yy);
                ++count;

                const float dx = static_cast<float>(x0 + xx) + 0.5f - center_x;
                const float dy = static_cast<float>(y0 + yy) + 0.5f - center_y;
                const float d2 = dx * dx + dy * dy;
                if (d2 < min_dist2) min_dist2 = d2;

                for (int ny = (std::max)(0, yy - 1); ny <= (std::min)(h - 1, yy + 1); ++ny) {
                    for (int nx = (std::max)(0, xx - 1); nx <= (std::min)(w - 1, xx + 1); ++nx) {
                        const size_t next = static_cast<size_t>(ny) * w + nx;
                        if (g_mask[next] == 1) {
                            g_mask[next] = 2;
                            g_stack.push_back(static_cast<int>(next));
                        }
                    }
                }
            }

            if (count >= min_pixels && min_dist2 < best_dist2) {
                best_dist2 = min_dist2;
                best_count = count;
                best_sum_x = sum_x;
                best_sum_y = sum_y;
            }
        }
    }

    if (best_count < min_pixels || best_count == 0) return out;

    out.found = true;
    out.cx = static_cast<float>(best_sum_x / best_count);
    out.cy = static_cast<float>(best_sum_y / best_count);
    out.pixels = best_count;
    return out;
}
