#pragma once
#include <cstdint>
#include <memory>
#include <vector>

struct Frame {
    int width = 0;
    int height = 0;
    int stride = 0;                 // bytes per row
    std::vector<uint8_t> bgra;      // width * height * 4
    uint64_t seq = 0;
    int64_t timestamp_ms = 0;
};

using FramePtr = std::shared_ptr<const Frame>;
