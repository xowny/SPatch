#include "NpcEffectsGuardTests.h"

#include "../src/CharacterHookPolicy.h"

#include <cstdint>
#include <iostream>

namespace spatch::tests {
namespace {

using namespace spatch::character_hooks;

bool Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "NpcEffectsGuardTests: " << message << '\n';
    }
    return condition;
}

bool RunTests() {
    bool passed = true;
    const auto check = [&passed](bool condition, const char* message) {
        passed = Expect(condition, message) && passed;
    };

    // Layout contract: these must match the SimComponent base fields read by
    // ReadSimObjectFromComponent in Hooks.cpp (m_TypeUID, m_pSimObject).
    static_assert(kSimComponentTypeUidOffset == 0x18);
    static_assert(kSimComponentSimObjectOffset == 0x28);
    static_assert(kPhysicsComponentTypeUid == 0x7A000001u);
    static_assert(kCharacterLookComponentTypeUid == 0xCC000001u);
    static_assert(kPhysicsComponentTypeUid != kCharacterLookComponentTypeUid);

    // The validator must be usable in constant expressions so call sites can
    // rely on it without runtime cost.
    static_assert(IsComponentBindingValid(0xCC000001u, 0xCC000001u, 0x1000u, 0x1000u));
    static_assert(!IsComponentBindingValid(0x7A000001u, 0xCC000001u, 0x1000u, 0x1000u));
    static_assert(!IsComponentBindingValid(0xCC000001u, 0xCC000001u, 0x2000u, 0x1000u));
    static_assert(!IsComponentBindingValid(0xCC000001u, 0xCC000001u, 0x0u, 0x0u));

    // A healthy cached binding (same type UID, same owner) stays trusted.
    check(IsComponentBindingValid(kCharacterLookComponentTypeUid,
                                  kCharacterLookComponentTypeUid, 0x1000u, 0x1000u),
          "matching look binding should be valid");
    check(IsComponentBindingValid(kPhysicsComponentTypeUid,
                                  kPhysicsComponentTypeUid, 0x2000u, 0x2000u),
          "matching physics binding should be valid");

    // A pooled component recycled for another SimObject must be re-resolved.
    // This is the fight-club pre-fight shape: opponent spawn/teardown bursts
    // reuse component memory between effects ticks.
    check(!IsComponentBindingValid(kCharacterLookComponentTypeUid,
                                   kCharacterLookComponentTypeUid, 0x3000u, 0x1000u),
          "look component recycled for another SimObject must be invalid");
    check(!IsComponentBindingValid(kPhysicsComponentTypeUid,
                                   kPhysicsComponentTypeUid, 0x4000u, 0x2000u),
          "physics component recycled for another SimObject must be invalid");

    // A component of the wrong class at the cached address must be rejected.
    check(!IsComponentBindingValid(kPhysicsComponentTypeUid,
                                   kCharacterLookComponentTypeUid, 0x1000u, 0x1000u),
          "physics component in a look slot must be invalid");
    check(!IsComponentBindingValid(kCharacterLookComponentTypeUid,
                                   kPhysicsComponentTypeUid, 0x2000u, 0x2000u),
          "look component in a physics slot must be invalid");

    // Unknown bindings are never filled in with a guess.
    check(!IsComponentBindingValid(kCharacterLookComponentTypeUid,
                                   kCharacterLookComponentTypeUid, 0x0u, 0x0u),
          "zero SimObject on both sides must be invalid");
    check(!IsComponentBindingValid(0x0u, kCharacterLookComponentTypeUid, 0x0u, 0x1000u),
          "unreadable component must be invalid");
    check(!IsComponentBindingValid(kCharacterLookComponentTypeUid,
                                   kCharacterLookComponentTypeUid, 0x0u, 0x1000u),
          "torn owner must be invalid");

    return passed;
}

}  // namespace

bool RunNpcEffectsGuardTests() {
    return RunTests();
}

}  // namespace spatch::tests
