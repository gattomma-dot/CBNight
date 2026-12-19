#include "detector.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

struct ComponentStats {
    double sum_x = 0.0;
    double sum_y = 0.0;
    int count = 0;
    float min_dist2 = std::numeric_limits<float>::max();
    int min_x = std::numeric_limits<int>::max();
    int max_x = std::numeric_limits<int>::min();
    int min_y = std::numeric_limits<int>::max();
    int max_y = std::numeric_limits<int>::min();
    // Topmost fragment of a clustered silhouette: its centroid is the head
    // anchor for assisted aim, so a detached arm/torso does not drag aim away.
    int head_min_y = std::numeric_limits<int>::max();
    double head_sum_x = 0.0;
    double head_sum_y = 0.0;
    int head_count = 0;
};

// Scratch buffers reused across calls: detection runs once per frame, and
// allocating a few hundred KB per frame would add avoidable CPU load.
thread_local std::vector<uint8_t> g_mask;
thread_local std::vector<uint8_t> g_dilated;
thread_local std::vector<uint8_t> g_dilate_scratch;
thread_local std::vector<int> g_labels;
thread_local std::vector<int> g_stack;
thread_local std::vector<ComponentStats> g_stats;
thread_local std::vector<int> g_parent;
thread_local std::vector<ComponentStats> g_cluster;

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
                 int min_pixels, bool circular, int gap_px, bool aim_head) {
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
    const size_t pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
    const float center_x = roi.x + roi.w * 0.5f;
    const float center_y = roi.y + roi.h * 0.5f;
    const float radius = (std::min)(roi.w, roi.h) * 0.5f;
    const float radius2 = radius * radius;

    // Pass 1: boolean mask of matching pixels inside the ROI. RgbMatchesAny
    // rejects dark/desaturated pixels before the hue conversion, which is what
    // keeps a 60-120 fps engine affordable on an old CPU.
    g_mask.assign(pixels, 0);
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

    // Optional gap bridging. The dilation is used only for grouping: a thin
    // Valorant outline broken into pieces by 4:2:0 JPEG and scaling becomes one
    // component, while centroid, pixel count and bounding box below still use
    // only the original matching pixels. This is the useful part of the Python
    // reference's cv2.dilate(5), without its 8-neighbour halo inflating stats.
    const int gap = (std::max)(0, (std::min)(gap_px, 16));
    const std::vector<uint8_t>* label_mask = &g_mask;
    if (gap > 0) {
        // Square-kernel dilation is separable: one horizontal and one vertical
        // pass give the same result as `gap` full 3x3 passes, at O(pixels)
        // regardless of radius. This keeps the bridge affordable at 120 fps.
        g_dilated.assign(g_mask.begin(), g_mask.end());
        g_dilate_scratch.resize(pixels);

        for (int y = 0; y < h; ++y) {
            const size_t row = static_cast<size_t>(y) * w;
            int last = -gap - 1;
            for (int x = 0; x < w; ++x) {
                if (g_dilated[row + x] != 0) last = x;
                g_dilate_scratch[row + x] = (x - last <= gap) ? 1 : 0;
            }
            last = w + gap;
            for (int x = w - 1; x >= 0; --x) {
                if (g_dilated[row + x] != 0) last = x;
                if (last - x <= gap) g_dilate_scratch[row + x] = 1;
            }
        }
        g_dilated.swap(g_dilate_scratch);

        for (int x = 0; x < w; ++x) {
            int last = -gap - 1;
            for (int y = 0; y < h; ++y) {
                const size_t index = static_cast<size_t>(y) * w + x;
                if (g_dilated[index] != 0) last = y;
                g_dilate_scratch[index] = (y - last <= gap) ? 1 : 0;
            }
            last = h + gap;
            for (int y = h - 1; y >= 0; --y) {
                const size_t index = static_cast<size_t>(y) * w + x;
                if (g_dilated[index] != 0) last = y;
                if (last - y <= gap) g_dilate_scratch[index] = 1;
            }
        }
        g_dilated.swap(g_dilate_scratch);
        label_mask = &g_dilated;
    }

    // Pass 2: label 8-connected components on the (optionally bridged) mask.
    g_labels.assign(pixels, 0);
    int label_count = 0;
    for (int sy = 0; sy < h; ++sy) {
        for (int sx = 0; sx < w; ++sx) {
            const size_t seed = static_cast<size_t>(sy) * w + sx;
            if ((*label_mask)[seed] == 0 || g_labels[seed] != 0) continue;

            ++label_count;
            g_stack.clear();
            g_stack.push_back(static_cast<int>(seed));
            g_labels[seed] = label_count;

            while (!g_stack.empty()) {
                const int index = g_stack.back();
                g_stack.pop_back();
                const int yy = index / w;
                const int xx = index - yy * w;

                for (int ny = (std::max)(0, yy - 1); ny <= (std::min)(h - 1, yy + 1); ++ny) {
                    const size_t row = static_cast<size_t>(ny) * w;
                    for (int nx = (std::max)(0, xx - 1); nx <= (std::min)(w - 1, xx + 1); ++nx) {
                        const size_t next = row + nx;
                        if ((*label_mask)[next] != 0 && g_labels[next] == 0) {
                            g_labels[next] = label_count;
                            g_stack.push_back(static_cast<int>(next));
                        }
                    }
                }
            }
        }
    }
    if (label_count == 0) return out;

    // Pass 3: accumulate the original (non-dilated) pixels per label. A label
    // may cover several bridged fragments; its stats stay the true silhouette.
    g_stats.assign(static_cast<size_t>(label_count) + 1, ComponentStats{});
    for (int yy = 0; yy < h; ++yy) {
        const size_t row = static_cast<size_t>(yy) * w;
        for (int xx = 0; xx < w; ++xx) {
            const size_t index = row + xx;
            if (g_mask[index] == 0) continue;
            const int label = g_labels[index];
            if (label <= 0) continue;

            ComponentStats& s = g_stats[static_cast<size_t>(label)];
            const float px = static_cast<float>(x0 + xx) + 0.5f;
            const float py = static_cast<float>(y0 + yy) + 0.5f;
            const float dx = px - center_x;
            const float dy = py - center_y;
            const float dist2 = dx * dx + dy * dy;

            // Same integer-coordinate centroid convention as the old detector;
            // only the bridging above is new, so aim behaviour is unchanged.
            s.sum_x += static_cast<double>(x0 + xx);
            s.sum_y += static_cast<double>(y0 + yy);
            ++s.count;
            if (dist2 < s.min_dist2) s.min_dist2 = dist2;
            if (x0 + xx < s.min_x) s.min_x = x0 + xx;
            if (x0 + xx > s.max_x) s.max_x = x0 + xx;
            if (y0 + yy < s.min_y) s.min_y = y0 + yy;
            if (y0 + yy > s.max_y) s.max_y = y0 + yy;
        }
    }

    // Trigger detection and every legacy caller keep the original nearest
    // component choice. Assisted aim asks for head priority: fragments of one
    // silhouette are clustered so the top of the cluster is the head, and tiny
    // detached fragments (an arm peeking around cover) cannot beat a real
    // silhouette just because they are closer to the crosshair.
    if (!aim_head) {
        int best_label = 0;
        float best_dist2 = std::numeric_limits<float>::max();
        for (int label = 1; label <= label_count; ++label) {
            const ComponentStats& s = g_stats[static_cast<size_t>(label)];
            if (s.count < min_pixels) continue;
            if (s.min_dist2 < best_dist2) {
                best_dist2 = s.min_dist2;
                best_label = label;
            }
        }
        if (best_label == 0) return out;

        const ComponentStats& best = g_stats[static_cast<size_t>(best_label)];
        out.found = true;
        out.cx = static_cast<float>(best.sum_x / best.count);
        out.cy = static_cast<float>(best.sum_y / best.count);
        out.pixels = best.count;
        out.top_y = best.min_y;
        out.bottom_y = best.max_y;
        return out;
    }

    // Fragments left apart by the gap bridge can still belong to one actor:
    // a head outline split from the torso by a wider neck gap, or an arm/shoulder
    // strip a few pixels to the side. Union bboxes whose empty gap is small on
    // both axes. Components of two different enemies are horizontally much
    // farther apart and stay separate.
    constexpr int kClusterGapX = 10;
    constexpr int kClusterGapY = 18;
    const int component_min_pixels = (std::max)(1, min_pixels / 2);
    g_parent.assign(static_cast<size_t>(label_count) + 1, -1);
    for (int label = 1; label <= label_count; ++label) {
        if (g_stats[static_cast<size_t>(label)].count >= component_min_pixels)
            g_parent[static_cast<size_t>(label)] = label;
    }
    auto find_root = [&](int label) {
        int root = label;
        while (g_parent[static_cast<size_t>(root)] != root)
            root = g_parent[static_cast<size_t>(root)];
        while (label != root) {
            const int next = g_parent[static_cast<size_t>(label)];
            g_parent[static_cast<size_t>(label)] = root;
            label = next;
        }
        return root;
    };
    for (int a = 1; a <= label_count; ++a) {
        if (g_parent[static_cast<size_t>(a)] < 0) continue;
        const ComponentStats& sa = g_stats[static_cast<size_t>(a)];
        for (int b = a + 1; b <= label_count; ++b) {
            if (g_parent[static_cast<size_t>(b)] < 0) continue;
            const ComponentStats& sb = g_stats[static_cast<size_t>(b)];
            const int gap_x = (std::max)(0, (std::max)(sa.min_x, sb.min_x) -
                                               (std::min)(sa.max_x, sb.max_x) - 1);
            if (gap_x > kClusterGapX) continue;
            const int gap_y = (std::max)(0, (std::max)(sa.min_y, sb.min_y) -
                                               (std::min)(sa.max_y, sb.max_y) - 1);
            if (gap_y > kClusterGapY) continue;
            const int ra = find_root(a);
            const int rb = find_root(b);
            if (ra != rb) g_parent[static_cast<size_t>(ra)] = rb;
        }
    }

    g_cluster.assign(static_cast<size_t>(label_count) + 1, ComponentStats{});
    for (int label = 1; label <= label_count; ++label) {
        if (g_parent[static_cast<size_t>(label)] < 0) continue;
        const ComponentStats& s = g_stats[static_cast<size_t>(label)];
        ComponentStats& c = g_cluster[static_cast<size_t>(find_root(label))];
        c.sum_x += s.sum_x;
        c.sum_y += s.sum_y;
        c.count += s.count;
        if (s.min_dist2 < c.min_dist2) c.min_dist2 = s.min_dist2;
        c.min_x = (std::min)(c.min_x, s.min_x);
        c.max_x = (std::max)(c.max_x, s.max_x);
        c.min_y = (std::min)(c.min_y, s.min_y);
        c.max_y = (std::max)(c.max_y, s.max_y);
        if (s.min_y < c.head_min_y) {
            c.head_min_y = s.min_y;
            c.head_sum_x = s.sum_x;
            c.head_sum_y = s.sum_y;
            c.head_count = s.count;
        } else if (s.min_y == c.head_min_y) {
            c.head_sum_x += s.sum_x;
            c.head_sum_y += s.sum_y;
            c.head_count += s.count;
        }
    }

    int largest_count = 0;
    for (int label = 1; label <= label_count; ++label) {
        if (g_parent[static_cast<size_t>(label)] != label) continue;
        const ComponentStats& c = g_cluster[static_cast<size_t>(label)];
        if (c.count > largest_count) largest_count = c.count;
    }
    if (largest_count <= 0) return out;

    int best_cluster = 0;
    float best_dist2 = std::numeric_limits<float>::max();
    int best_count = 0;
    for (int label = 1; label <= label_count; ++label) {
        if (g_parent[static_cast<size_t>(label)] != label) continue;
        const ComponentStats& c = g_cluster[static_cast<size_t>(label)];
        if (c.count < min_pixels) continue;
        // A detached arm/weapon sliver can sit exactly under the crosshair
        // while a real silhouette is nearby in the FOV. Require at least a
        // quarter of the largest silhouette's pixels before it may win.
        if (static_cast<long long>(c.count) * 4 < static_cast<long long>(largest_count))
            continue;
        // Prefer the largest cluster (whole silhouette) so nearby fragments do
        // not steal aim frame-to-frame during motion; break ties by distance.
        if (c.count > best_count ||
            (c.count == best_count && c.min_dist2 < best_dist2)) {
            best_count = c.count;
            best_dist2 = c.min_dist2;
            best_cluster = label;
        }
    }
    if (best_cluster == 0) return out;

    const ComponentStats& best = g_cluster[static_cast<size_t>(best_cluster)];
    out.found = true;
    const int cluster_h = (std::max)(0, best.max_y - best.min_y);

    // X anchor: prefer head fragment centroid; fallback to cluster centroid.
    out.cx = static_cast<float>(
        best.head_count > 0 ? best.head_sum_x / best.head_count
                            : best.sum_x / best.count);

    // Y anchor (top-fixed): top-of-silhouette band + conservative fixed offset.
    // Do NOT use bottom_y-proportional anchor (leg flicker makes it oscillate).
    if (cluster_h >= 14) {
        // Conservative top band: slightly below min_y so we don't bias too high.
        constexpr float kHeadOffsetPx = 5.0f;
        const float top = static_cast<float>(best.min_y);
        const float h = static_cast<float>(cluster_h);
        out.cy = top + std::min(kHeadOffsetPx, h * 0.20f);
    } else if (best.head_count > 0) {
        out.cy = static_cast<float>(best.head_sum_y / best.head_count);
    } else {
        out.cy = static_cast<float>(best.min_y) + 0.14f * static_cast<float>(cluster_h);
    }

    out.pixels = best.count;
    out.top_y = best.min_y;
    out.bottom_y = best.max_y;
    return out;
}
