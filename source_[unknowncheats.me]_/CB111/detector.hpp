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
    // Full component bounding box in frame pixels. Not used by the decision
    // core yet; kept for head aiming (top of the outline).
    int top_y = 0, bottom_y = 0;
};

// Centre a FOV box of w x h on the frame, offset by off_x/off_y, clamped inside.
RectI FovRect(int frame_w, int frame_h, int fov_w, int fov_h, int off_x, int off_y);

// Nearest-cluster detection inside the ROI. `circular` clips matches outside the
// inscribed circle. `gap_px` dilates the match mask before grouping so thin
// outlines broken by JPEG/scale (1-4 px holes) still count as one component;
// centroid, pixel count and bounding box are computed on the original matches.
Detection Detect(const Frame& frame, const RectI& roi, const cb::HsvRange* ranges, int range_count,
                 int min_pixels, bool circular, int gap_px = 0);
