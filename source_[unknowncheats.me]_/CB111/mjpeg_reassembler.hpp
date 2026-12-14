#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace cb {

// Reassembles concatenated JPEG frames from an arbitrary chunking of the byte
// stream (UDP datagrams from an FFmpeg `mjpeg` muxer). Frame boundaries are
// FFD8..FFD9; a new SOI before an EOI restarts the frame and counts a drop.
class JpegReassembler {
public:
    static constexpr size_t kMaxFrameBytes = 8u * 1024u * 1024u;
    static constexpr size_t kMaxQueued = 2;

    void Feed(const uint8_t* data, size_t len);
    bool Pop(std::vector<uint8_t>& out);

    // Truncated/oversized frames: real stream damage (packet loss, restarts).
    size_t IncompleteFrames() const { return incomplete_; }
    // Frames completed faster than they were consumed: intentional skipping.
    size_t SkippedFrames() const { return skipped_; }
    size_t DroppedFrames() const { return incomplete_ + skipped_; }
    void ResetStats() { incomplete_ = skipped_ = 0; }

private:
    void PushFrame(size_t start, size_t end);

    std::vector<uint8_t> buf_;
    std::deque<std::vector<uint8_t>> done_;
    size_t incomplete_ = 0;
    size_t skipped_ = 0;
};

inline void JpegReassembler::PushFrame(size_t start, size_t end) {
    done_.emplace_back(buf_.begin() + static_cast<std::ptrdiff_t>(start),
                       buf_.begin() + static_cast<std::ptrdiff_t>(end) + 1);
    while (done_.size() > kMaxQueued) {
        done_.pop_front();
        ++skipped_;
    }
}

inline void JpegReassembler::Feed(const uint8_t* data, size_t len) {
    if (len == 0) return;
    buf_.insert(buf_.end(), data, data + len);

    const size_t size = buf_.size();
    size_t pos = 0;
    while (pos + 1 < size) {
        if (!(buf_[pos] == 0xFF && buf_[pos + 1] == 0xD8)) { ++pos; continue; }

        size_t scan = pos + 2;
        size_t frame_end = 0;
        bool restarted = false;
        while (scan + 1 < size) {
            if (buf_[scan] == 0xFF) {
                if (buf_[scan + 1] == 0xD9) { frame_end = scan + 1; break; }
                if (buf_[scan + 1] == 0xD8) { restarted = true; ++incomplete_; break; }
            }
            ++scan;
        }
        if (restarted) { pos = scan; continue; }
        if (frame_end == 0) break;                 // incomplete frame: keep it
        PushFrame(pos, frame_end);
        pos = frame_end + 1;
    }

    if (size - pos > kMaxFrameBytes) {             // runaway frame: discard
        ++incomplete_;
        pos = size;
    }
    if (pos > 0) buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(pos));
}

inline bool JpegReassembler::Pop(std::vector<uint8_t>& out) {
    if (done_.empty()) return false;
    out = std::move(done_.front());
    done_.pop_front();
    return true;
}

} // namespace cb
