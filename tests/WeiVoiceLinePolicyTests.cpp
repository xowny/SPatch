#include "WeiVoiceLinePolicyTests.h"

#include "../src/WeiVoiceLinePolicy.h"

#include <cstdint>
#include <iostream>

namespace spatch::tests {
namespace {

using namespace spatch::wei_voice_line;

bool Expect(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "WeiVoiceLinePolicyTests: " << message << '\n';
  }
  return condition;
}

bool RunTests() {
  bool passed = true;
  const auto check = [&passed](bool condition, const char *message) {
    passed = Expect(condition, message) && passed;
  };

  {
    // Combat entry: the not-in-combat -> in-combat flip wins over any
    // other classification on the same event, attacker or not.
    check(SelectAction(true, true, true, false, 0, 0) ==
              Action::CombatPrePosture,
          "combat entry without a player attack should fire the entry line");
    check(SelectAction(true, true, true, true, 7, 0) ==
              Action::CombatPrePosture,
          "combat entry must outrank a taunt on the same event");
    check(SelectAction(true, false, false, false, 0, 0) == Action::None,
          "combat entry requires a known in-combat state");
  }

  {
    // Taunts: player attacker, known combat, damage > 0; the counter
    // alternates cold and angry.
    check(SelectAction(false, true, true, true, 7, 0) ==
              Action::CombatTauntCold,
          "even counter must pick the cold taunt");
    check(SelectAction(false, true, true, true, 7, 1) ==
              Action::CombatTauntAngry,
          "odd counter must pick the angry taunt");
    check(SelectAction(false, true, true, true, 7, 2) ==
              Action::CombatTauntCold,
          "the alternation must wrap back to cold");
    check(SelectAction(false, true, true, false, 7, 0) == Action::None,
          "an NPC attacker must not fire a taunt");
    check(SelectAction(false, true, true, true, 0, 0) == Action::None,
          "zero damage must not fire a taunt (that is the push line's event)");
    check(SelectAction(false, false, true, true, 7, 0) == Action::None,
          "unknown combat state must not fire a taunt");
    check(SelectAction(false, true, false, true, 7, 0) == Action::None,
          "damage outside combat above the threshold must stay silent");
  }

  {
    // Apologies: player attacker, KNOWN not-in-combat, light damage only.
    check(SelectAction(false, true, false, true, 1, 0) == Action::HitApology,
          "the lightest damage should fire the apology");
    check(SelectAction(false, true, false, true, kHitApologyMaxDamage, 0) ==
              Action::HitApology,
          "damage at the threshold should fire the apology");
    check(SelectAction(false, true, false, true, kHitApologyMaxDamage + 1, 0) ==
              Action::None,
          "damage above the threshold must stay silent (v1 scope)");
    check(SelectAction(false, true, false, false, 1, 0) == Action::None,
          "an NPC-dealt light hit must not apologize for the player");
    check(SelectAction(false, true, false, true, 0, 0) == Action::None,
          "zero damage is the push line's event, not an apology");
    check(SelectAction(false, false, false, true, 1, 0) == Action::None,
          "unknown combat state must not apologize (a mid-fight light hit "
          "would masquerade as an apology)");
  }

  {
    // Threshold contract: a single named constant, documented as a
    // heuristic, so live tuning has exactly one knob.
    static_assert(kHitApologyMaxDamage == 5,
                  "the apology threshold is a labeled heuristic default");
  }

  {
    // Taunt pacing contract: the user asked for taunts "a tiny bit less
    // often" in active combat (2026-08-29, first live session), so the
    // minimum gap is pinned here the same way the push gate's pacing is.
    static_assert(kTauntCooldownMs == 4'000,
                  "the taunt gap is a user-facing pacing contract");
    check(TauntReady(1'000'000, 0),
          "a never-fired taunt must be ready");
    check(TauntReady(1'004'000, 1'000'000),
          "a taunt exactly at the gap expiry must be ready");
    check(!TauntReady(1'003'999, 1'000'000),
          "a taunt one millisecond inside the gap must wait");
    check(TauntReady(2'000'000, 1'000'000),
          "a long-quiet taunt must be ready");
  }

  return passed;
}

} // namespace

bool RunWeiVoiceLinePolicyTests() { return RunTests(); }

} // namespace spatch::tests
