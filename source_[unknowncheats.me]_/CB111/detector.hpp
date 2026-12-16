#pragma once
#include "frame.hpp"
#include "hsv.hpp"

struct RectI {
    int x = 0, y = 0, w = 0, h = 0;
};

struct Detection {
    bool found = false;
    float cx = 0.0f, cy = 0.0f;
    int pixels = 0;
    // Full component bounding box in frame pixels. The decision core anchors
    // assisted aim to the top of this box (head height), not to the centroid.
    int top_y = 0, bottom_y = 0;
};

// Centre a FOV box of w x h on the frame, offset by off_x/off_y, clamped inside.
RectI FovRect(int frame_w, int frame_h, int fov_w, int fov_h, int off_x, int off_y);

// Nearest-cluster detection inside the ROI. `circular` clips matches outside the
// inscribed circle. `gap_px` dilates the match mask before grouping so thin
// outlines broken by JPEG/scale (1-4 px holes) still count as one component;
// centroid, pixel count and bounding box are computed on the original matches.
// `aim_head` adds head priority for assisted aim: tiny fragments far smaller
// than the best component in the FOV are ignored, and vertically/horizontally
// adjacent body fragments are grouped for the returned bounding box so the
// head anchor lands on the head instead of an arm piece. Trigger detection
// leaves it false and keeps the plain nearest-pixel choice.
Detection Detect(const Frame& frame, const RectI& roi, const cb::HsvRange* ranges, int range_count,
                 int min_pixels, bool circular, int gap_px = 0, bool aim_head = false);
