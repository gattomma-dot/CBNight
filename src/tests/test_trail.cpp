#include "../aim_trail.hpp"

#include <cmath>

#include "test_util.hpp"

void RunAimTrailTests() {
    {   // A rightward report shifts old points left; the head stays at (0,0).
        cb::AimTrail trail;
        CHECK(trail.Count() == 0);

        trail.AddCounts(10, 0, 1.0f, 1000);
        CHECK(trail.Count() == 1);
        CHECK(trail.Points()[0].x == 0.0f);
        CHECK(trail.Points()[0].y == 0.0f);

        trail.AddCounts(10, 0, 1.0f, 1016);
        CHECK(trail.Count() == 2);
        CHECK(std::fabs(trail.Points()[0].x + 10.0f) < 0.001f);
        CHECK(std::fabs(trail.Points()[1].x) < 0.001f);
    }

    {   // Native Y is screen-down here: an upward report shifts the trail down.
        cb::AimTrail trail;
        trail.AddCounts(0, -5, 1.0f, 0);
        trail.AddCounts(0, -5, 1.0f, 16);
        CHECK(trail.Count() == 2);
        CHECK(std::fabs(trail.Points()[0].y - 5.0f) < 0.001f);
        CHECK(std::fabs(trail.Points()[1].y) < 0.001f);
    }

    {   // The 16 ms sampler absorbs slow movement; a fast jump is kept.
        cb::AimTrail trail;
        trail.AddCounts(1, 0, 0.1f, 0);
        for (int i = 1; i < 16; ++i) trail.AddCounts(1, 0, 0.1f, i);
        CHECK(trail.Count() == 1);
        trail.AddCounts(1, 0, 0.1f, 16);
        CHECK(trail.Count() == 2);

        trail.AddCounts(20, 0, 1.0f, 17);
        CHECK(trail.Count() == 3);
    }

    {   // Expired points are pruned from the head.
        cb::AimTrail trail;
        trail.AddCounts(1, 0, 1.0f, 0);
        trail.AddCounts(1, 0, 1.0f, 16);
        CHECK(trail.Count() == 2);
        trail.Prune(cb::AimTrail::kLifetimeMs + 1);
        CHECK(trail.Count() == 1);   // the 16 ms point is still young
        trail.Prune(cb::AimTrail::kLifetimeMs + 17);
        CHECK(trail.Count() == 0);
    }

    {   // The buffer never exceeds its fixed capacity.
        cb::AimTrail trail;
        for (int i = 0; i < cb::AimTrail::kMaxPoints * 4; ++i)
            trail.AddCounts(8, 0, 1.0f, i * cb::AimTrail::kSampleMs);
        CHECK(trail.Count() == cb::AimTrail::kMaxPoints);
    }

    {   // Zero movement and a zero scale are no-ops.
        cb::AimTrail trail;
        trail.AddCounts(0, 0, 1.0f, 0);
        trail.AddCounts(5, 0, 0.0f, 16);
        CHECK(trail.Count() == 0);
    }

    {   // Signed cumulative totals: left/up is a genuine negative delta.
        cb::AimTrailCursor cursor;
        cursor.Reset(1, 100, 100);
        cb::AimTrailCursor::Delta d = cursor.Consume(1, 90, 95);
        CHECK(d.dx == -10);
        CHECK(d.dy == -5);

        // The same snapshot is consumed once, not replayed every frame.
        d = cursor.Consume(1, 90, 95);
        CHECK(d.dx == 0);
        CHECK(d.dy == 0);
    }

    {   // A restarted AimStream changes generation; old totals must not look
        // like a giant negative movement (or a giant jump after a wrap).
        cb::AimTrailCursor cursor;
        cursor.Reset(1, 5000, -4000);
        cb::AimTrailCursor::Delta d = cursor.Consume(2, 10, -5);
        CHECK(d.dx == 0);
        CHECK(d.dy == 0);
        d = cursor.Consume(2, 12, -3);
        CHECK(d.dx == 2);
        CHECK(d.dy == 2);
    }

    {   // Mixed movement: a negative cumulative total does not hide later
        // positive delta, and vice versa.
        cb::AimTrailCursor cursor;
        cursor.Reset(7, -50, 20);
        cb::AimTrailCursor::Delta d = cursor.Consume(7, -45, 18);
        CHECK(d.dx == 5);
        CHECK(d.dy == -2);
        d = cursor.Consume(7, -60, 30);
        CHECK(d.dx == -15);
        CHECK(d.dy == 12);
    }
}
