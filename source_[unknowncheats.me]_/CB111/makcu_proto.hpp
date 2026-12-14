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

// Directional locks discard physical mouse movement on that axis while still
// passing injected km.move reports. They are how the assist takes ownership
// without any absolute/forced aim command.
inline std::string CmdLockX(int on) {
    return on ? "km.lock_mx(1)\r\n" : "km.lock_mx(0)\r\n";
}

inline std::string CmdLockY(int on) {
    return on ? "km.lock_my(1)\r\n" : "km.lock_my(0)\r\n";
}

// Accepts both bare mask bytes and "km.<mask>\r\n" frames, ignoring ASCII echo
// text so a noisy device cannot desynchronise the button state.
//
// The framed form (km.buttons mode 1/2) is what Connect() enables and the only
// unambiguous one: a bare 0x0A/0x0D mask byte cannot be told apart from a line
// terminator, so bare-mode input is accepted only for values below 0x20 other
// than CR/LF. Masks 0x0A/0x0D are handled correctly inside frames.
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
            if (b >= 0x20) {
                // Keep a "k"/"km" that may be the start of a prefix split
                // across reads instead of discarding it as echo text.
                if (b == 'k' && (pos + 1 == size || (pos + 2 == size && buf_[pos + 1] == 'm')))
                    break;
                ++pos;
                continue;
            }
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

    // Callers may hand over a whole read (reply + ">>> " prompt), so look at the
    // first line only, trimming spaces and a trailing CR.
    const size_t eol = line.find_first_of("\r\n");
    std::string text = (eol == std::string::npos) ? line : line.substr(0, eol);
    size_t begin = 0, end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t')) ++begin;
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
    text = text.substr(begin, end - begin);

    // Framed legacy reply: "km.isdown(1)". The command echo "km.isdown(\"a\")"
    // must not match.
    const size_t at = text.find("km.isdown(");
    if (at != std::string::npos) {
        const size_t digit = at + 10;
        if (digit < text.size() && text[digit] == '1') { *out = true; return true; }
        if (digit < text.size() && text[digit] == '0') { *out = false; return true; }
        return false;
    }

    // V4 with echo off (our configuration) answers a bare result line.
    if (text == "1") { *out = true; return true; }
    if (text == "0") { *out = false; return true; }
    return false;
}

// Attributes km.isdown replies to queries. Only one query is in flight at a
// time; after a timeout the link is given one more timeout period to deliver
// the late reply, which is then swallowed instead of answering the next query.
class IsDownGate {
public:
    void OnSend(int64_t now_ms) {
        waiting_ = true;
        (void)now_ms;
    }

    bool Ready(int64_t now_ms) const { return now_ms >= drain_until_ms_; }

    void OnTimeout(int64_t now_ms, int timeout_ms) {
        waiting_ = false;
        drain_until_ms_ = now_ms + (timeout_ms > 0 ? timeout_ms : 0);
    }

    // True when this reply answers the outstanding query.
    bool Accept(bool value, bool* out) {
        if (!waiting_) return false;
        waiting_ = false;
        if (out) *out = value;
        return true;
    }

    void Reset() {
        waiting_ = false;
        drain_until_ms_ = 0;
    }

private:
    bool waiting_ = false;
    int64_t drain_until_ms_ = 0;
};

} // namespace makcu
} // namespace cb
