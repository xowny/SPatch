#include "FrameLimiterPolicyTests.h"

// The SHIPPED policy header, included directly - the same file the runtime
// uses. A second copy of the rules here would pass whether or not the
// runtime implements them.
#include "../src/FrameLimiterPolicy.h"

#include <limits>

#include <iostream>

namespace {

bool Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        return false;
    }
    return true;
}

constexpr double kEps = 1e-9;

}  // namespace

namespace spatch::tests {

bool RunFrameLimiterPolicyTests() {
    using namespace spatch::frame_limiter;
    bool ok = true;

    // Clamp: off values collapse to exactly 0, in-range values survive,
    // out-of-range values pin to the ceiling, garbage becomes off.
    ok = Expect(ClampCustomFrameLimiterFps(0.0f) == 0.0f, "clamp 0 stays off");
    ok = Expect(ClampCustomFrameLimiterFps(-5.0f) == 0.0f, "clamp negative -> off");
    ok = Expect(ClampCustomFrameLimiterFps(29.9f) == 0.0f, "clamp below 30 -> off");
    ok = Expect(ClampCustomFrameLimiterFps(30.0f) == 30.0f, "clamp 30 survives");
    ok = Expect(ClampCustomFrameLimiterFps(144.0f) == 144.0f, "clamp 144 survives");
    ok = Expect(ClampCustomFrameLimiterFps(1000.0f) == 1000.0f, "clamp 1000 survives");
    ok = Expect(ClampCustomFrameLimiterFps(1500.0f) == 1000.0f, "clamp 1500 -> 1000");
    ok = Expect(ClampCustomFrameLimiterFps(std::numeric_limits<float>::infinity()) == 0.0f,
                "clamp infinity -> off");
    ok = Expect(ClampCustomFrameLimiterFps(std::numeric_limits<float>::quiet_NaN()) == 0.0f,
                "clamp NaN -> off");

    // Active predicate mirrors the runtime gate.
    ok = Expect(FrameLimiterActive(true, 60.0f), "active: on + 60");
    ok = Expect(!FrameLimiterActive(false, 60.0f), "inactive when disabled");
    ok = Expect(!FrameLimiterActive(true, 0.0f), "inactive at 0 fps");

    // Interval math.
    ok = Expect(FrameLimiterIntervalSeconds(60.0f) - 1.0 / 60.0 < kEps,
                "interval 60fps");
    ok = Expect(FrameLimiterIntervalSeconds(0.0f) == 0.0, "interval off = 0");

    // Plan: first frame passes through and anchors the schedule.
    {
        const FrameLimiterPlan plan = PlanFrame(10.0, 0.0, false, 1.0 / 60.0);
        ok = Expect(!plan.paced && plan.wait_seconds == 0.0,
                    "first frame passes");
        ok = Expect(plan.next_previous == 10.0, "first frame anchors schedule");
    }
    // Plan: early frame waits the remainder minus the spin tail.
    {
        const double interval = 1.0 / 60.0;
        const FrameLimiterPlan plan = PlanFrame(10.0, 10.0 - 0.005, true, interval);
        const double target = 10.0 - 0.005 + interval;
        ok = Expect(plan.paced, "early frame paced");
        ok = Expect(std::abs(plan.wait_seconds -
                             (target - 10.0 - kSpinTailSeconds)) < 1e-12,
                    "wait = remainder minus spin tail");
        ok = Expect(std::abs(plan.next_previous - target) < kEps,
                    "anchor advances to target");
    }
    // Plan: a frame right on target submits immediately without a wait.
    {
        const double interval = 1.0 / 60.0;
        const double target = 10.0 + interval;
        const FrameLimiterPlan plan = PlanFrame(target, 10.0, true, interval);
        ok = Expect(!plan.paced && plan.wait_seconds == 0.0,
                    "on-target frame submits now");
        ok = Expect(std::abs(plan.next_previous - target) < kEps,
                    "on-target anchor holds");
    }
    // Plan: a frame at most one interval late does not accumulate debt or
    // shift the schedule - the next target stays one interval after the
    // missed one, so a one-time stall recovers onto the even cadence. All
    // values are exactly representable: interval 1.0, anchor 10.0, now 11.0
    // (exactly the missed target, not a full interval past it).
    {
        const FrameLimiterPlan plan = PlanFrame(11.0, 10.0, true, 1.0);
        ok = Expect(!plan.paced, "on-target frame not paced");
        ok = Expect(plan.next_previous == 11.0,
                    "boundary-late frame keeps the even schedule");
    }
    // Plan: a full interval past the missed target resyncs to now instead of
    // bursting, exactly representable: now 12.5 is 1.5 intervals after 10.0.
    {
        const FrameLimiterPlan plan = PlanFrame(12.5, 10.0, true, 1.0);
        ok = Expect(!plan.paced, "stalled frame not paced");
        ok = Expect(plan.next_previous == 12.5,
                    "stall resyncs the schedule to now");
    }
    // Plan: a stall of a full interval resyncs instead of bursting.
    {
        const double interval = 1.0 / 60.0;
        const double now = 10.0 + interval * 2.0 + 0.01;
        const FrameLimiterPlan plan = PlanFrame(now, 10.0, true, interval);
        ok = Expect(!plan.paced, "stalled frame not paced");
        ok = Expect(std::abs(plan.next_previous - now) < kEps,
                    "stall resyncs to now");
    }
    // Plan: tiny intervals (1000 fps) still pace, not pass through - here
    // the frame is early (target 1.0004 vs now 1.0) but the remainder is
    // inside the spin tail, so the timer is skipped and only the spin runs.
    {
        const FrameLimiterPlan plan = PlanFrame(1.0, 0.9994, true, 0.001);
        ok = Expect(plan.paced && plan.wait_seconds == 0.0,
                    "1000fps within spin tail: paced, timer skipped");
        ok = Expect(std::abs(plan.next_previous - 1.0004) < kEps,
                    "1000fps anchor advances to target");
    }
    // Plan: degenerate interval never paces and never traps.
    {
        const FrameLimiterPlan plan = PlanFrame(5.0, 4.0, true, 0.0);
        ok = Expect(!plan.paced && plan.next_previous == 5.0,
                    "zero interval is inert");
    }

    if (ok) {
        std::cout << "FrameLimiterPolicy tests passed" << '\n';
    }
    return ok;
}

}  // namespace spatch::tests
