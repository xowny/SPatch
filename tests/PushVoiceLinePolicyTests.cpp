#include "PushVoiceLinePolicyTests.h"

#include "../src/PushVoiceLinePolicy.h"

#include <cstdint>
#include <iostream>

namespace spatch::tests {
namespace {

using namespace spatch::push_voice_line;

bool Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "PushVoiceLinePolicyTests: " << message << '\n';
    }
    return condition;
}

constexpr std::uint64_t kMinuteMs = 60'000;
constexpr std::uint64_t kCooldownMs = static_cast<std::uint64_t>(kCooldownSeconds * 1000.0);

bool RunTests() {
    bool passed = true;
    const auto check = [&passed](bool condition, const char* message) {
        passed = Expect(condition, message) && passed;
    };

    // Contract constants: the restored line must stay infrequent and never
    // fire in combat. These bounds are part of the user-facing behavior
    // contract (tuned 2026-08-29 on user feedback: 3 s/8 -> 2 s/12 -> 1.5 s/15).
    static_assert(kCooldownSeconds == 1.5);
    static_assert(kMaximumLinesPerMinute == 15);
    static_assert(kHistoryLength == kMaximumLinesPerMinute);

    {
        PushVoiceLineGate gate;
        const Decision first = gate.Evaluate(1'000, false);
        check(first.fire, "first push outside combat should fire");
        check(!first.suppressed_by_cooldown && !first.suppressed_by_budget &&
                  !first.suppressed_by_combat,
              "first fire must not report suppression");
    }

    {
        PushVoiceLineGate gate;
        check(gate.Evaluate(10'000, false).fire, "prime the gate");
        const Decision early = gate.Evaluate(10'000 + kCooldownMs - 1, false);
        check(!early.fire && early.suppressed_by_cooldown,
              "push inside the cooldown must be suppressed by cooldown");
        const Decision ready = gate.Evaluate(10'000 + kCooldownMs, false);
        check(ready.fire, "push exactly at cooldown expiry should fire");
    }

    {
        PushVoiceLineGate gate;
        check(gate.Evaluate(5'000, true).fire == false,
              "combat must suppress the line");
        const Decision combat = gate.Evaluate(5'000, true);
        check(combat.suppressed_by_combat, "combat suppression must be reported");
        check(gate.recent_count() == 0,
              "combat suppression must not consume budget");
        check(gate.Evaluate(5'000, false).fire,
              "leaving combat should allow the next push to fire");
    }

    {
        PushVoiceLineGate gate;
        std::uint64_t now = 1'000;
        std::uint32_t fired = 0;
        for (std::uint32_t i = 0; i < kMaximumLinesPerMinute; ++i) {
            const Decision decision = gate.Evaluate(now, false);
            check(decision.fire, "budget-phase push should fire");
            ++fired;
            now += kCooldownMs;
        }
        check(fired == kMaximumLinesPerMinute, "budget phase should fire all");
        const Decision over = gate.Evaluate(now, false);
        check(!over.fire && over.suppressed_by_budget,
              "lines beyond the per-minute budget must be suppressed");
    }

    {
        PushVoiceLineGate gate;
        std::uint64_t now = 1'000;
        for (std::uint32_t i = 0; i < kMaximumLinesPerMinute; ++i) {
            check(gate.Evaluate(now, false).fire, "fill the budget");
            now += kCooldownMs;
        }
        check(!gate.Evaluate(now, false).fire, "budget exhausted");
        // Two minutes of quiet time must fully recharge the budget.
        now += 2 * kMinuteMs;
        const Decision recovered = gate.Evaluate(now, false);
        check(recovered.fire, "long quiet period must recharge the budget");
    }
    {
        // Refill each slot only after that exact event ages out. A compacted
        // count must never be reused as an array index because partial expiry
        // leaves holes while newer events remain live. The spacing must keep
        // every event inside the 60 s window at the over-budget attempt
        // (15 events x 3'000 = 45'000 < 60'000); wider spacing would expire
        // the first slot on that attempt and assert the wrong thing.
        PushVoiceLineGate gate;
        std::uint64_t now = 1'000;
        for (std::uint32_t i = 0; i < kMaximumLinesPerMinute; ++i) {
            check(gate.Evaluate(now, false).fire,
                  "fill the rolling budget with spaced events");
            now += 3'000;
        }
        check(!gate.Evaluate(now, false).fire,
              "rolling budget should initially be exhausted");
        check(gate.Evaluate(61'000, false).fire,
              "the first slot should recharge exactly at one minute");
        check(gate.recent_count() == kMaximumLinesPerMinute,
              "partial expiry replacement must retain all live events");
        const Decision still_full = gate.Evaluate(62'500, false);
        check(!still_full.fire && still_full.suppressed_by_budget,
              "a live replacement must not be overwritten through a count index");
        check(gate.Evaluate(64'000, false).fire,
              "the second slot should recharge when its own event expires");
    }

    {
        PushVoiceLineGate gate;
        check(gate.Evaluate(10'000, false).fire, "prime");
        gate.Reset();
        check(gate.recent_count() == 0, "reset must clear the budget window");
        check(gate.Evaluate(10'000, false).fire,
              "reset must clear the cooldown so the same timestamp fires");
    }

    {
        // Zero time must be safe (boot-time events before any tick advance).
        PushVoiceLineGate gate;
        const Decision at_zero = gate.Evaluate(0, false);
        check(at_zero.fire, "evaluation at time zero should fire");
        check(gate.recent_count() == 1,
              "time-zero event must occupy one real history slot");
        check(gate.Evaluate(kCooldownMs, false).fire,
              "time-zero event should retain normal cooldown semantics");
        check(gate.recent_count() == 2,
              "time-zero history must survive the next budget recount");
    }

    {
        PushVoiceLineGate driving;
        check(driving.Evaluate(10'000, false, 6'000).fire,
              "first driving event should fire");
        const Decision early = driving.Evaluate(12'000, false, 6'000);
        check(!early.fire && early.suppressed_by_cooldown,
              "driving must use its six-second cooldown, not the default");
        check(!driving.Evaluate(15'999, false, 6'000).fire,
              "driving cooldown must last the full six seconds");
        check(driving.recent_count() == 1,
              "suppressed driving events must not consume budget");
        check(driving.Evaluate(16'000, false, 6'000).fire,
              "driving should fire exactly at its cooldown boundary");
    }

    return passed;
}

}  // namespace

bool RunPushVoiceLinePolicyTests() {
    return RunTests();
}

}  // namespace spatch::tests
