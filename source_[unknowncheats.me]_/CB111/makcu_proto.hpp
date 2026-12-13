#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

namespace cb {
namespace makcu {

// MAKCU serial protocol: ASCII commands terminated by CRLF, replies prefixed
// with "km." — e.g. "km.move(10,-3)\r\n".

inline int ClampDelta(int v) {
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return v;
}

// Relative movement only: the MCU adds injected motion to the physical mouse,
// so absolute positioning (moveto) is never used.
inline std::string CmdMove(int dx, int dy, int segments = 0) {
    char buf[64];
    if (segments <= 0)
        std::snprintf(buf, sizeof(buf), "km.move(%d,%d)\r\n", ClampDelta(dx), ClampDelta(dy));
    else
        std::snprintf(buf, sizeof(buf), "km.move(%d,%d,%d)\r\n", ClampDelta(dx), ClampDelta(dy), segments);
    return buf;
}

inline std::string CmdClick(int button, int count, int delay_ms) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "km.click(%d,%d,%d)\r\n", button, count, delay_ms);
    return buf;
}

inline const char* ButtonName(int button) {
    switch (button) {
    case 2: return "right";
    case 3: return "middle";
    case 4: return "side1";
    case 5: return "side2";
    default: return "left";
    }
}

inline std::string CmdButton(int button, int state) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "km.%s(%d)\r\n", ButtonName(button), state ? 1 : 0);
    return buf;
}

inline std::string CmdIsDown(const char* key) {
    std::string out = "km.isdown(\"";
    out += key ? key : "";
    out += "\")\r\n";
    return out;
}

inline std::string CmdButtonsStream(int mode, int period_ms) {
    char buf[64];
    if (mode == 0)
        std::snprintf(buf, sizeof(buf), "km.buttons(0)\r\n");
    else
        std::snprintf(buf, sizeof(buf), "km.buttons(1,%d)\r\n", period_ms);
    return buf;
}

inline std::string CmdEcho(int on) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "km.echo(%d)\r\n", on ? 1 : 0);
    return buf;
}

inline std::string CmdVersion() {
    return "km.version()\r\n";
}

// Accepts both bare mask bytes and "km.<mask>\r\n" frames, ignoring ASCII echo
// text so a noisy device cannot desynchronise the button state.
class ButtonMaskParser {
public:
    static constexpr size_t kMaxQueued = 4;

    void Feed(const uint8_t* data, size_t len) {
        if (!data || len == 0) return;
        buf_.insert(buf_.end(), data, data + len);
        Scan();
    }

    bool Pop(uint8_t& mask) {
        if (out_.empty()) return false;
        mask = out_.front();
        out_.pop_front();
        return true;
    }

    void Clear() {
        buf_.clear();
        out_.clear();
    }

private:
    void PushMask(uint8_t mask) {
        out_.push_back(mask);
        while (out_.size() > kMaxQueued) out_.pop_front();
    }

    void Scan() {
        size_t pos = 0;
        const size_t size = buf_.size();
        while (pos < size) {
            if (pos + 2 < size && buf_[pos] == 'k' && buf_[pos + 1] == 'm' && buf_[pos + 2] == '.') {
                if (pos + 4 > size) break;                  // mask byte not arrived yet
                const uint8_t mask = buf_[pos + 3];
                if (mask >= 0x20) { pos += 4; continue; }   // "km.<printable>": echo, skip
                if (pos + 4 == size) break;                 // wait for the terminator
                const uint8_t term = buf_[pos + 4];
                if (term == 0x0D || term == 0x0A) {
                    PushMask(mask);
                    size_t next = pos + 5;
                    if (term == 0x0D && next < size && buf_[next] == 0x0A) ++next;
                    pos = next;
                    continue;
                }
                pos += 4;                                   // unexpected: treat prefix as noise
                continue;
            }

            const uint8_t b = buf_[pos];
            if (b == 0x0D || b == 0x0A) { ++pos; continue; }
            if (b >= 0x20) { ++pos; continue; }             // printable echo noise
            if (pos + 1 == size) {                          // bare mask at end of read
                PushMask(b);
                ++pos;
                continue;
            }
            const uint8_t term = buf_[pos + 1];
            if (term == 0x0D) {
                PushMask(b);
                pos += 2;
                if (pos < size && buf_[pos] == 0x0A) ++pos;
                continue;
            }
            if (term == 0x0A) {
                PushMask(b);
                pos += 2;
                continue;
            }
            PushMask(b);                                    // bare mask, no terminator
            ++pos;
        }

        if (pos > 0) buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(pos));
    }

    std::vector<uint8_t> buf_;
    std::deque<uint8_t> out_;
};

inline bool ParseIsDownReply(const std::string& line, bool* out) {
    if (!out) return false;
    const size_t at = line.find("km.isdown(");
    if (at == std::string::npos) return false;
    const size_t digit = at + 10;
    if (digit >= line.size()) return false;
    if (line[digit] == '1') { *out = true; return true; }
    if (line[digit] == '0') { *out = false; return true; }
    return false;
}

} // namespace makcu
} // namespace cb
