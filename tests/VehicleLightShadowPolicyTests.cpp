#include "VehicleLightShadowPolicyTests.h"

#include "../src/VehicleLightShadowPolicy.h"

#include <cstdint>
#include <iostream>

namespace spatch::tests {
namespace {

using namespace spatch::vehicle_light_shadow;

bool Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "VehicleLightShadowPolicyTests: " << message << '\n';
    }
    return condition;
}

bool RunTests() {
    bool passed = true;
    const auto check = [&passed](bool condition, const char* message) {
        passed = Expect(condition, message) && passed;
    };

    // The signature pins the exact prologue observed on the researched build;
    // ValidateHookSignature refuses to attach when the game bytes differ.
    static_assert(kLightSubmitSelectorSignature.size() == 24);
    static_assert(kLightSubmitSelectorSignature[16] == 0x80 &&
                      kLightSubmitSelectorSignature[17] == 0x7A &&
                      kLightSubmitSelectorSignature[18] == 0x6A,
                  "signature must keep the cmp byte [rdx+0x6A] specular check");
    static_assert(kLightSubmitSelectorSignature[20] == 0x4D &&
                      kLightSubmitSelectorSignature[21] == 0x8B &&
                      kLightSubmitSelectorSignature[22] == 0xF8,
                  "signature must keep the mov r15, r8 packed-entry read");

    static_assert(kPackedFlagByteOffset == 2 && kPackedTextureSlotOffset == 3 &&
                      kPackedScaleOffset == 4 && kPackedEntryStride == 0x10,
                  "packed entry layout must match the round75 gather layout");
    static_assert(kLightTypeOffset == 0x68 && kLightSpecularOffset == 0x6A &&
                      kLightFovOffset == 0x88,
                  "light record offsets must match the round75 parser layout");
    static_assert(kShadowEligibleMask == 0x02,
                  "the selector gates on the packed flag byte with & 2");
    static_assert(kDeferredShadowTechniqueId == 0x70960186u,
                  "DRSPOTLIGHTSHADOWS id, verified by CRC reimplementation");
    static_assert(kVehicleShadowLightTypeDefault == 5,
                  "type 5 is the observed dedicated vehicle-effect family");

    check(ShouldForceShadow(5, 5), "type 5 matches the default filter");
    check(!ShouldForceShadow(1, 5), "type 1 must not match the default filter");
    check(!ShouldForceShadow(5, 4), "filter 4 must not match type 5");
    check(ShouldForceShadow(0, 0), "filter 0 matches type 0");
    check(!ShouldForceShadow(0, -1), "negative filter must never match");
    check(!ShouldForceShadow(0, 256), "filter above the byte range must never match");

    static_assert(kShadowEligibleMask == 0x02,
                  "the selector tests the packed flag byte with & 2");
    static_assert(kRenderDirtyFlagPointerOffset == 0x78 &&
                      kRenderDirtyFlag == 0x20,
                  "stock dirty-bit re-bind shape must stay pinned");
    check(ShouldRewriteTechnique(0x45E50D78u),
          "the plain spot technique gets rewritten to the shadow family");
    check(ShouldRewriteTechnique(0x36ACE9F8u),
          "the query-declined technique gets rewritten");
    check(!ShouldRewriteTechnique(0x70960186u),
          "the shadow technique itself is left alone");

    return passed;
}

}  // namespace

bool RunVehicleLightShadowPolicyTests() {
    return RunTests();
}

}  // namespace spatch::tests
