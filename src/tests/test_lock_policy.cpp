#include "../lock_policy.hpp"
#include "test_util.hpp"

void RunLockPolicyTests() {
    cb::LockPolicy p;

    CHECK(!p.Update(1000, false, 0));       // not wanted, no motion
    CHECK(!p.Locked());

    CHECK(!p.Update(1000, true, 0));        // wanted but nothing has moved yet
    CHECK(!p.Locked());

    CHECK(p.Update(1000, true, 1000));      // fresh report -> acquire
    CHECK(p.Locked());
    CHECK(p.Update(1050, true, 1000));      // short gap inside the tail
    CHECK(p.Locked());

    CHECK(!p.Update(1081, true, 1000));     // no report for > 80 ms -> release
    CHECK(!p.Locked());

    CHECK(p.Update(1100, true, 1100));      // motion resumes -> acquire at once
    CHECK(p.Locked());

    // Continuous ownership is capped at 600 ms even if reports keep flowing.
    CHECK(p.Update(1699, true, 1699));
    CHECK(p.Locked());
    CHECK(!p.Update(1700, true, 1700));
    CHECK(!p.Locked());

    // After the cap, stay unlocked for the 150 ms cooldown.
    CHECK(!p.Update(1750, true, 1750));
    CHECK(!p.Update(1849, true, 1849));
    CHECK(p.Update(1850, true, 1850));
    CHECK(p.Locked());

    // Releasing the aim bind releases immediately; a new engagement can lock
    // again once no forced cooldown is pending.
    CHECK(!p.Update(1900, false, 1900));
    CHECK(!p.Locked());
    CHECK(p.Update(1901, true, 1901));
    CHECK(p.Locked());

    // Reset is a hard safety clear.
    p.Reset();
    CHECK(!p.Locked());
    CHECK(p.Update(2000, true, 2000));
    CHECK(p.Locked());
}
