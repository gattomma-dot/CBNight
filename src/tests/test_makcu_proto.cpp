#include "../makcu_proto.hpp"
#include <cstring>
#include <string>
#include "test_util.hpp"

void RunMakcuProtoTests() {
    CHECK(cb::makcu::CmdMove(10, -3) == "km.move(10,-3)\r\n");
    CHECK(cb::makcu::CmdMove(10, -3, 8) == "km.move(10,-3,8)\r\n");
    CHECK(cb::makcu::CmdMove(40000, -40000) == "km.move(32767,-32768)\r\n");
    CHECK(cb::makcu::CmdMove(-40000, 40000) == "km.move(-32768,32767)\r\n");
    CHECK(cb::makcu::CmdClick(1, 3, 50) == "km.click(1,3,50)\r\n");
    CHECK(cb::makcu::CmdButton(1, 1) == "km.left(1)\r\n");
    CHECK(cb::makcu::CmdButton(2, 0) == "km.right(0)\r\n");
    CHECK(cb::makcu::CmdButton(5, 0) == "km.side2(0)\r\n");
    CHECK(cb::makcu::CmdButton(4, 1) == "km.side1(1)\r\n");
    CHECK(cb::makcu::CmdButton(3, 1) == "km.middle(1)\r\n");
    CHECK(cb::makcu::CmdIsDown("a") == "km.isdown(\"a\")\r\n");
    CHECK(cb::makcu::CmdButtonsStream(1, 10) == "km.buttons(1,10)\r\n");
    CHECK(cb::makcu::CmdButtonsStream(0, 0) == "km.buttons(0)\r\n");
    CHECK(cb::makcu::CmdEcho(0) == "km.echo(0)\r\n");
    CHECK(cb::makcu::CmdVersion() == "km.version()\r\n");
    CHECK(cb::makcu::CmdLockX(1) == "km.lock_mx(1)\r\n");
    CHECK(cb::makcu::CmdLockX(0) == "km.lock_mx(0)\r\n");
    CHECK(cb::makcu::CmdLockY(1) == "km.lock_my(1)\r\n");
    CHECK(cb::makcu::CmdLockY(0) == "km.lock_my(0)\r\n");

    {   // bare mask byte
        cb::makcu::ButtonMaskParser p; uint8_t m = 0;
        const uint8_t in[1] = {0x03};
        p.Feed(in, 1); CHECK(p.Pop(m) && m == 0x03);
        CHECK(!p.Pop(m));
    }
    {   // km-prefixed frame with echo noise around it
        cb::makcu::ButtonMaskParser p; uint8_t m = 0;
        const char* noise = "km.buttons(1,10)\r\n>>> km.";
        p.Feed((const uint8_t*)noise, std::strlen(noise));
        const uint8_t tail[3] = {0x02, 0x0D, 0x0A};
        p.Feed(tail, 3);
        CHECK(p.Pop(m) && m == 0x02);
    }
    {   // mask split across two reads
        cb::makcu::ButtonMaskParser p; uint8_t m = 0;
        const uint8_t a[4] = {'k','m','.', 0x01};
        const uint8_t b[2] = {0x0D, 0x0A};
        p.Feed(a, 4); CHECK(!p.Pop(m));
        p.Feed(b, 2); CHECK(p.Pop(m) && m == 0x01);
    }
    {   // two masks in one read, printable echo ignored
        cb::makcu::ButtonMaskParser p; uint8_t m = 0;
        const char* s = ">>> km.";
        p.Feed((const uint8_t*)s, std::strlen(s));
        const uint8_t mid[5] = {0x00, 0x0D, 0x0A, 0x05, 0x0D};
        p.Feed(mid, 5);
        const uint8_t last[1] = {0x0A};
        p.Feed(last, 1);
        CHECK(p.Pop(m) && m == 0x00);
        CHECK(p.Pop(m) && m == 0x05);
        CHECK(!p.Pop(m));
    }

    bool down = false;
    CHECK(cb::makcu::ParseIsDownReply("km.isdown(1)\r\n>>> ", &down) && down);
    CHECK(cb::makcu::ParseIsDownReply("km.isdown(0)\r\n>>> ", &down) && !down);
    CHECK(!cb::makcu::ParseIsDownReply("noise", &down));

    {   // V4 with echo off answers a bare result line: "1\r\n>>>" or "0\r\n>>>".
        bool d = false;
        CHECK(cb::makcu::ParseIsDownReply("1\r\n>>> ", &d) && d);
        CHECK(cb::makcu::ParseIsDownReply("0", &d) && !d);
        CHECK(!cb::makcu::ParseIsDownReply("km.isdown(\"a\")\r\n", &d));   // command echo
        CHECK(!cb::makcu::ParseIsDownReply("", &d));
        CHECK(!cb::makcu::ParseIsDownReply(">>>", &d));
    }
    {   // Masks 0x0A / 0x0D are real states in the framed stream (mode 1/2).
        cb::makcu::ButtonMaskParser p; uint8_t m = 0;
        const uint8_t first[8] = { 'k', 'm', '.', 0x0A, 0x0D, 0x0A, 'k', 'm' };
        p.Feed(first, 8);
        CHECK(p.Pop(m) && m == 0x0A);
        const uint8_t second[4] = { '.', 0x0D, 0x0D, 0x0A };
        p.Feed(second, 4);
        CHECK(p.Pop(m) && m == 0x0D);
        CHECK(!p.Pop(m));
    }
    {   // Text replies must never turn their CR/LF into button masks.
        cb::makcu::ButtonMaskParser p; uint8_t m = 0;
        const char* text = "km.echo(0)\r\n1\r\n>>> ";
        p.Feed(reinterpret_cast<const uint8_t*>(text), std::strlen(text));
        CHECK(!p.Pop(m));
    }
    {   // isdown gate: one reply per query, a timed-out query drains its late reply.
        cb::makcu::IsDownGate g; bool d = false;
        CHECK(g.Ready(0));
        g.OnSend(100);
        CHECK(g.Accept(true, &d) && d);
        CHECK(!g.Accept(false, &d));          // unsolicited extra reply ignored
        g.OnSend(200);
        g.OnTimeout(200, 12);
        CHECK(!g.Ready(205));                 // drain window
        CHECK(g.Ready(212));
        CHECK(!g.Accept(false, &d));          // late reply consumed, not attributed
        g.OnSend(220);
        CHECK(g.Accept(true, &d) && d);       // next real reply is accepted
    }
}
