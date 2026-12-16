#include "../mjpeg_reassembler.hpp"
#include "test_util.hpp"
#include <vector>

static std::vector<uint8_t> Jpeg(uint8_t a, uint8_t b, size_t pad) {
    std::vector<uint8_t> v{0xFF,0xD8, a, b};
    v.insert(v.end(), pad, 0x11);
    v.push_back(0xFF); v.push_back(0xD9);
    return v;
}

void RunReassemblerTests() {
    {   // one complete frame in one datagram
        cb::JpegReassembler r; auto f = Jpeg(1, 2, 10);
        r.Feed(f.data(), f.size());
        std::vector<uint8_t> out;
        CHECK(r.Pop(out) && out == f);
        CHECK(!r.Pop(out));
    }
    {   // split across datagrams, junk before SOI
        cb::JpegReassembler r; auto f = Jpeg(3, 4, 50);
        uint8_t junk[3] = {0x00, 0x12, 0x34};
        r.Feed(junk, 3);
        r.Feed(f.data(), 20);
        r.Feed(f.data() + 20, f.size() - 20);
        std::vector<uint8_t> out;
        CHECK(r.Pop(out) && out == f);
    }
    {   // two frames in one datagram
        cb::JpegReassembler r; auto a = Jpeg(5, 6, 4); auto b = Jpeg(7, 8, 4);
        std::vector<uint8_t> both = a; both.insert(both.end(), b.begin(), b.end());
        r.Feed(both.data(), both.size());
        std::vector<uint8_t> out;
        CHECK(r.Pop(out) && out == a);
        CHECK(r.Pop(out) && out == b);
    }
    {   // truncated frame then a good one: 1 incomplete, frame recovered
        cb::JpegReassembler r; auto f = Jpeg(9, 10, 60);
        r.Feed(f.data(), 10);                 // no EOI yet
        r.Feed(f.data(), f.size());           // new SOI -> drop partial, then complete
        std::vector<uint8_t> out;
        CHECK(r.Pop(out) && out == f);
        CHECK(r.DroppedFrames() == 1);
        CHECK(r.IncompleteFrames() == 1 && r.SkippedFrames() == 0);
    }
    {   // oversized frame is dropped, never queued
        cb::JpegReassembler r;
        std::vector<uint8_t> big{0xFF,0xD8};
        big.resize(cb::JpegReassembler::kMaxFrameBytes + 16, 0x22);
        r.Feed(big.data(), big.size());
        std::vector<uint8_t> out;
        CHECK(!r.Pop(out));
        CHECK(r.DroppedFrames() >= 1);
        CHECK(r.IncompleteFrames() >= 1 && r.SkippedFrames() == 0);
    }
    {   // depth 2: third frame completes -> oldest skipped, not incomplete
        cb::JpegReassembler r;
        auto a = Jpeg(1,1,2), b = Jpeg(2,2,2), c = Jpeg(3,3,2);
        r.Feed(a.data(), a.size()); r.Feed(b.data(), b.size()); r.Feed(c.data(), c.size());
        std::vector<uint8_t> out;
        CHECK(r.Pop(out) && out == b);
        CHECK(r.Pop(out) && out == c);
        CHECK(r.SkippedFrames() == 1 && r.IncompleteFrames() == 0);
    }
}
