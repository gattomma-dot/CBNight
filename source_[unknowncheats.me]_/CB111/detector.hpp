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
};

// Centre a FOV box of w x h on the frame, offset by off_x/off_y, clamped inside.
RectI FovRect(int frame_w, int frame_h, int fov_w, int fov_h, int off_x, int off_y);

// Nearest-cluster detection inside the ROI. `circular` clips matches outside the
// inscribed circle. Returns the centroid of the cluster nearest the ROI centre.
Detection Detect(const Frame& frame, const RectI& roi, const cb::HsvRange* ranges, int range_count,
                 int min_pixels, bool circular);
