#include "VehicleBeamLightPolicyTests.h"

#include "../src/VehicleBeamLightPolicy.h"

#include <cstring>
#include <iostream>

namespace spatch::tests {
namespace {

using namespace spatch::vehicle_beam_light;

bool Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "VehicleBeamLightPolicyTests: " << message << '\n';
    }
    return condition;
}

float ReadFloatAt(const std::uint8_t* record, std::size_t offset) {
    float value = 0.0f;
    std::memcpy(&value, record + offset, sizeof(value));
    return value;
}

bool RunTests() {
    bool passed = true;
    const auto check = [&passed](bool condition, const char* message) {
        passed = Expect(condition, message) && passed;
    };

    static_assert(kRecordTableBuilderSignature.size() == 12);
    static_assert(kRecordTableBuilderSignature[0] == 0x48 &&
                      kRecordTableBuilderSignature[1] == 0x8B &&
                      kRecordTableBuilderSignature[2] == 0xC4 &&
                      kRecordTableBuilderSignature[3] == 0x55,
                  "signature must keep the mov rax,rsp / push rbp prologue");
    static_assert(kRecordTypeOffset == 0x68 && kRecordSpecularOffset == 0x6A &&
                      kRecordRadiusOffset == 0x4C &&
                      kRecordPositionOffset == 0x30,
                  "record offsets must match the round75/76 layout");
    static_assert(kRecordOffsetInComponent == 0x50,
                  "the renderer record is component + 0x50");
    // The record map and the component map are the same fields seen from two
    // addresses; these two independent derivations must agree.
    static_assert(kRecordOffsetInComponent + kRecordPositionOffset ==
                      kComponentPositionOffset,
                  "record position must land on component + 0x80");
    static_assert(kRecordOffsetInComponent + kRecordColorOffset ==
                      kComponentColorOffset,
                  "record color must land on component + 0x90");
    static_assert(kRecordOffsetInComponent + kRecordRadiusOffset ==
                      kComponentRadiusOffset,
                  "record radius must land on component + 0x9C");
    static_assert(kRecordOffsetInComponent + kRecordFovInnerOffset ==
                      kComponentFovInnerOffset,
                  "record fov must land on component + 0xA0");
    static_assert(kRecordOffsetInComponent + kRecordShadowNearOffset ==
                      kComponentShadowNearOffset,
                  "record shadow near must land on component + 0xA8");
    static_assert(kRecordOffsetInComponent + kRecordTextureUidOffset ==
                      kComponentTextureUidOffset,
                  "record texture uid must land on component + 0xAC");
    static_assert(kRecordOffsetInComponent + kRecordTypeOffset ==
                      kComponentTypeOffset,
                  "record type must land on component + 0xB8");
    static_assert(kRecordOffsetInComponent + kRecordShadowFlagsOffset ==
                      kComponentShadowFlagsOffset,
                  "record shadow flags must land on component + 0xB9");
    static_assert(kRecordOffsetInComponent + kRecordSpecularOffset ==
                      kComponentSpecularOffset,
                  "record specular must land on component + 0xBA");
    static_assert(kComponentSize == 0xF0,
                  "component size comes from the FUN_140073080 allocation");
    // The RVAs are VA - image base. Getting this wrong is silent: the SEH
    // guards turn a bad address into "no template" and the feature does
    // nothing (which is exactly what the first round78 boot did).
    static_assert(kImageBase == 0x140000000,
                  "image base of the researched legacy build");
    static_assert(kLightListSentinelRva == 0x2024678,
                  "sentinel RVA: 0x142024678 - 0x140000000");
    static_assert(kComponentVftableRva == 0x167AEE8,
                  "vftable RVA: 0x14167AEE8 - 0x140000000");
    // The collector detour reads the camera out of the job's context. These
    // offsets come straight from the decompile: param_3[0x28..0x2a] is the
    // camera position and param_3[0x2c..0x2e] its forward vector, which is
    // 0xA0 and 0xB0 in bytes. The six frustum planes occupy 0x40..0x9F, so
    // the block ends exactly where the camera position begins.
    static_assert(kCtxPlanesOffset + 6 * 16 == kCtxCameraPosOffset,
                  "planes must end where the camera position starts");
    static_assert(kCtxCameraForwardOffset == kCtxCameraPosOffset + 0x10,
                  "forward follows the position");
    static_assert(kCollectorRva == 0x7DD40,
                  "collector RVA: 0x14007DD40 - 0x140000000");
    static_assert(kCollectorSignature.size() == 13,
                  "signature covers the two stores and three pushes");
    static_assert(kRecordClipPlaneCountOffset == 0x6B,
                  "clip-plane count sits immediately after specular");
    static_assert(kRecordClipPlaneCountOffset < kComponentSize,
                  "the clip count is inside the 0xF0 bytes copied from the "
                  "template, so it must be reset explicitly or it arrives "
                  "from the lamp we cloned");
    static_assert(kBeamSpecular == 0,
                  "specular != 0 makes the selector override the shadow "
                  "technique with 0xB3DD445F");

    check(ShouldSpawnBeam(true, true, true), "armed with a template spawns");
    check(!ShouldSpawnBeam(false, true, true), "disarmed never spawns");
    check(!ShouldSpawnBeam(true, false, true), "no template, no spawn");
    check(!ShouldSpawnBeam(true, true, false), "no hero light, no spawn");

    check(IsSpotTemplate(kLightTypeSpot), "type 1 is a spot template");
    check(!IsSpotTemplate(kLightTypeHero), "the hero light is not a template");

    std::uint8_t component[kComponentSize]{};
    std::uint8_t* record = component + kRecordOffsetInComponent;
    check(IsOwnRecord(record, component), "our own record block is recognised");
    check(!IsOwnRecord(component, component),
          "the component base is not the record");
    check(!IsOwnRecord(record, nullptr), "a null component owns nothing");

    BeamTracker tracker;
    tracker.ObserveHeroPosition(0.0f, 0.0f, 0.0f);
    tracker.ObserveHeroPosition(10.0f, 0.0f, 0.0f);
    check(tracker.have_forward, "movement establishes forward");
    check(tracker.forward_x > 0.99f, "forward follows +x movement");

    const float before_x = tracker.last_hero_x;
    tracker.ObserveHeroPosition(before_x - 3.0f, 0.0f, 0.0f);
    check(tracker.forward_x > 0.99f,
          "reversing must not flip the stored forward");

    tracker.ObserveHeroPosition(before_x, 0.0f, 0.0f);
    const float frozen_x = tracker.forward_x;
    tracker.ObserveHeroPosition(before_x, 0.0f, 0.0f);
    check(tracker.forward_x == frozen_x,
          "stationary frames keep the last forward");

    std::memset(component, 0xEE, sizeof(component));
    const BeamTuning tuning{20.0f, 1.0f, 0.9f, 0.7f};
    BeamTracker patch_tracker;
    patch_tracker.ObserveHeroPosition(100.0f, 50.0f, 2.0f);
    patch_tracker.ObserveHeroPosition(110.0f, 50.0f, 2.0f);
    PatchBeamRecord(record, 110.0f, 50.0f, 2.0f, tuning, patch_tracker);

    check(ReadFloatAt(record, kRecordPositionOffset) - 112.5f < 0.01f,
          "beam position sits forward of the hero along x");
    check(ReadFloatAt(record, kRecordPositionOffset + 4) - 50.0f < 0.01f,
          "beam position keeps the hero y");
    check(ReadFloatAt(record, kRecordPositionOffset + 8) -
                  (2.0f - kBeamDropMeters) <
              0.01f,
          "beam position is dropped towards the road");
    check(ReadFloatAt(record, kRecordColorOffset) == 1.0f &&
              ReadFloatAt(record, kRecordColorOffset + 4) == 0.9f &&
              ReadFloatAt(record, kRecordColorOffset + 8) == 0.7f,
          "beam color comes from the tuning");
    check(ReadFloatAt(record, kRecordRadiusOffset) == 20.0f,
          "beam radius comes from the tuning");
    check(ReadFloatAt(record, kRecordOnTimeOffset) == 0.0f &&
              ReadFloatAt(record, kRecordOffTimeOffset) == 0.0f,
          "beam is always on");
    check(record[kRecordTypeOffset] == kLightTypeSpot,
          "beam record is a spot light");
    check(record[kRecordShadowFlagsOffset] == kBeamShadowFlags,
          "beam record carries the shadow flag");
    check(record[kRecordSpecularOffset] == kBeamSpecular,
          "beam is not specular (specular would override the shadow "
          "technique in the selector)");
    // The record was memset to 0xEE, so this byte arrives as 238 - the same
    // shape as a clone inheriting a live lamp's clip-plane count. The
    // collector rejects any type-1 light whose clip planes exclude the camera,
    // so a non-zero count here means the light silently disappears as soon as
    // the player leaves the template lamp's shadow volume. This is the check
    // that would have caught the session where the beam was placed correctly
    // and still submitted zero frames.
    check(record[kRecordClipPlaneCountOffset] == 0,
          "the clone must not inherit the template's shadow-clip planes");
    std::uint32_t texture_uid = 0;
    std::memcpy(&texture_uid, record + kRecordTextureUidOffset,
                sizeof(texture_uid));
    check(texture_uid == kNoTextureUid,
          "beam has no projector cookie (raw -1 bit pattern)");
    // Untouched clone regions keep the source filler so it is obvious the
    // patch only writes the documented fields.
    check(record[kRecordBasisOffset] == 0xEE,
          "the cloned basis is preserved (v1 keeps the template orientation)");
    check(component[0x00] == 0xEE,
          "the patch never writes the component header (vtable lives there)");

    // The aim basis is what keeps the beam out of the frustum gate's reject
    // path: both collector gates read the third row as the cone axis and step
    // BACKWARDS along it, so that row has to be the direction the light
    // travels, not whatever axis a street lamp happened to have.
    std::memset(component, 0, sizeof(component));
    WriteAimBasis(record, 0.0f, 2.0f, 0.0f);  // +y, unnormalised on purpose
    const float row2_x = ReadFloatAt(record, kRecordBasisOffset + 0x20);
    const float row2_y = ReadFloatAt(record, kRecordBasisOffset + 0x24);
    const float row2_z = ReadFloatAt(record, kRecordBasisOffset + 0x28);
    check(std::fabs(row2_x) < 1e-4f && std::fabs(row2_y - 1.0f) < 1e-4f &&
              std::fabs(row2_z) < 1e-4f,
          "aim basis row 3 is the normalised travel direction");
    const float row0_x = ReadFloatAt(record, kRecordBasisOffset);
    const float row0_y = ReadFloatAt(record, kRecordBasisOffset + 4);
    const float row0_z = ReadFloatAt(record, kRecordBasisOffset + 8);
    const float row1_x = ReadFloatAt(record, kRecordBasisOffset + 0x10);
    const float row1_y = ReadFloatAt(record, kRecordBasisOffset + 0x14);
    const float row1_z = ReadFloatAt(record, kRecordBasisOffset + 0x18);
    const auto dot = [](float ax, float ay, float az, float bx, float by,
                        float bz) { return ax * bx + ay * by + az * bz; };
    check(std::fabs(dot(row0_x, row0_y, row0_z, row0_x, row0_y, row0_z) - 1.0f) <
              1e-3f,
          "aim basis row 1 is unit length");
    check(std::fabs(dot(row1_x, row1_y, row1_z, row1_x, row1_y, row1_z) - 1.0f) <
              1e-3f,
          "aim basis row 2 is unit length");
    check(std::fabs(dot(row0_x, row0_y, row0_z, row2_x, row2_y, row2_z)) <
              1e-3f,
          "aim basis rows 1 and 3 are perpendicular");
    check(std::fabs(dot(row0_x, row0_y, row0_z, row1_x, row1_y, row1_z)) <
              1e-3f,
          "aim basis rows 1 and 2 are perpendicular");
    check(ReadFloatAt(record, kRecordBasisOffset + 0xC) == 0.0f &&
              ReadFloatAt(record, kRecordBasisOffset + 0x1C) == 0.0f &&
              ReadFloatAt(record, kRecordBasisOffset + 0x2C) == 0.0f,
          "aim basis pads each row with zero, like the stock records");
    // A degenerate direction must leave the cloned basis untouched rather than
    // writing a NaN frame that the renderer would propagate.
    std::memset(component, 0x5A, sizeof(component));
    WriteAimBasis(record, 0.0f, 0.0f, 0.0f);
    check(record[kRecordBasisOffset] == 0x5A,
          "a zero direction leaves the cloned basis alone");

    // Two headlights, placed either side of the centre line. The right vector
    // is cross(heading, +Z): for a heading of +Y it must give +X, so slot 0 and
    // slot 1 land on opposite sides rather than both on the same side.
    static_assert(kBeamLightCount == 2, "a car has two headlights");
    {
        float right[2] = {0.0f, 0.0f};
        BeamRightVector(0.0f, 1.0f, right);  // heading north
        check(std::fabs(right[0] - 1.0f) < 1e-5f &&
                  std::fabs(right[1]) < 1e-5f,
              "heading +Y gives a +X right vector");
        BeamRightVector(1.0f, 0.0f, right);  // heading east
        check(std::fabs(right[1] + 1.0f) < 1e-5f,
              "heading +X gives a -Y right vector");
        // The two lamps must be mirrored about the centre line.
        float left[2] = {0.0f, 0.0f};
        float right_side[2] = {0.0f, 0.0f};
        BeamRightVector(0.0f, 1.0f, right);
        left[0] = -1.0f * kBeamHeadlightLateralMeters * right[0];
        left[1] = -1.0f * kBeamHeadlightLateralMeters * right[1];
        right_side[0] = 1.0f * kBeamHeadlightLateralMeters * right[0];
        right_side[1] = 1.0f * kBeamHeadlightLateralMeters * right[1];
        check(std::fabs(left[0] + right_side[0]) < 1e-5f &&
                  std::fabs(left[1] + right_side[1]) < 1e-5f,
              "the two headlights are mirrored about the centre line");
        check(kBeamHeadlightLateralMeters > 0.3f &&
                  kBeamHeadlightLateralMeters < 1.2f,
              "headlight track offset is a plausible half-track width");
    }

    // Cone placement. The record is the cone's BASE and the cone runs
    // BACKWARDS from it, so the record must be placed a full cone height
    // beyond where the beam should start.
    //
    // A cone of base radius R and half-angle fov has height R / tan(fov). The
    // first version used R * cos(fov), which at R=14 / fov=0.436 is 12.7 m
    // instead of 30.0 m - and that 17 m error is why the beam kept appearing
    // behind the car however far forward the record was moved.
    {
        const float fov = 0.436f;
        const float radius = 14.0f;
        const float height = BeamConeHeight(radius, fov);
        check(std::fabs(height - radius / std::tan(fov)) < 1e-3f,
              "cone height is radius / tan(fov)");
        check(height > 29.0f && height < 31.0f,
              "a 14 m radius at a 0.436 rad half-angle is a ~30 m cone");
        check(height > radius * std::cos(fov) * 2.0f,
              "R/tan(fov) is more than twice R*cos(fov) here - the two are not "
              "interchangeable and the shorter one buried the beam");
        const float ahead = BeamRecordAheadOffset(radius, fov);
        check(std::fabs(ahead - (height + kBeamApexForwardMeters)) < 1e-4f,
              "the record sits one cone height plus the apex offset ahead");
        const float apex = ahead - height;
        check(std::fabs(apex - kBeamApexForwardMeters) < 1e-4f,
              "the cone apex lands at the car's nose, not behind it");
        check(ahead > 30.0f,
              "a 30 m cone must be placed more than 30 m ahead; a 14 m offset "
              "still leaves half the cone behind the car");
        // A nonsense fov must not produce a NaN or infinite placement. The
        // guard falls back to the radius as the cone height - finite and
        // conservative - rather than propagating a NaN into the transform.
        const float fallback = BeamRecordAheadOffset(radius, std::nanf(""));
        check(std::isfinite(fallback),
              "a NaN fov must not produce a NaN position");
        check(std::fabs(fallback - (radius + kBeamApexForwardMeters)) < 1e-4f,
              "a NaN fov falls back to the radius as the cone height");
        // 90 degrees would divide by zero; the guard must return the radius.
        check(std::isfinite(BeamConeHeight(radius, 1.5707f)),
              "a 90-degree half-angle does not produce an infinite height");
        check(std::isfinite(BeamConeHeight(radius, 0.0f)),
              "a zero half-angle does not produce an infinite height");
    }

    // Heading resolution.
    //
    // The direction is ALWAYS the camera's forward. The anchor contributes a
    // distance and nothing else. That is deliberate: deriving the direction
    // from the anchor failed twice, and both times the tell was identical -
    // growing the offset pushed the beam further BEHIND the car. These tests
    // pin the property that makes that impossible: the heading does not depend
    // on where the anchor is.
    {
        // Camera looking down +X. An anchor 6 m ahead.
        const BeamHeading h = ResolveBeamHeading(1.0f, 0.0f, 6.0f, true);
        check(h.dir_x > 0.99f && std::fabs(h.dir_y) < 1e-4f,
              "heading is the camera forward");
        check(std::fabs(h.lead - 6.0f) < 1e-4f,
              "the lead is the camera-to-anchor distance");
        check(h.from_anchor, "a sane anchor distance is used as the lead");

        // THE REGRESSION, as a property: the direction must be identical for
        // EVERY anchor distance. The previous versions derived it from the
        // anchor, so a distant or behind-the-camera anchor flipped the beam -
        // and the failure got worse as the offset grew. Sweeping the distance
        // is what makes that impossible to reintroduce.
        bool direction_is_invariant = true;
        const float distances[] = {0.0f, 0.5f, 2.0f, 6.0f, 19.9f, 20.0f, 250.0f};
        for (float distance : distances) {
            for (int anchored_flag = 0; anchored_flag < 2; ++anchored_flag) {
                const BeamHeading probe = ResolveBeamHeading(
                    1.0f, 0.0f, distance, anchored_flag != 0);
                if (std::fabs(probe.dir_x - h.dir_x) > 1e-6f ||
                    std::fabs(probe.dir_y - h.dir_y) > 1e-6f) {
                    direction_is_invariant = false;
                }
            }
        }
        check(direction_is_invariant,
              "the heading is invariant across every anchor distance - no "
              "anchor can ever invert the beam");

        // A pitched camera vector must be flattened: the offset is tens of
        // metres, so following the pitch would drive the light underground.
        const BeamHeading pitched = ResolveBeamHeading(0.6f, 0.8f, 5.0f, true);
        check(std::fabs(std::sqrt(pitched.dir_x * pitched.dir_x +
                                  pitched.dir_y * pitched.dir_y) - 1.0f) <
                  1e-4f,
              "the heading is a unit vector on the ground plane");

        // Camera pointing straight down: no horizontal heading exists, so a
        // fixed unit axis is used rather than a zero vector.
        const BeamHeading vertical = ResolveBeamHeading(0.0f, 0.0f, 5.0f, true);
        check(std::fabs(std::sqrt(vertical.dir_x * vertical.dir_x +
                                  vertical.dir_y * vertical.dir_y) - 1.0f) <
                  1e-4f,
              "a vertical camera still yields a unit horizontal heading");

        // Anchor coincident with the camera: no usable distance.
        const BeamHeading same = ResolveBeamHeading(1.0f, 0.0f, 0.0f, true);
        check(!same.from_anchor && std::fabs(same.lead - kAnchorMinLeadMeters) < 1e-4f,
              "a zero anchor distance falls back to the minimum standoff");

        // Not anchored at all.
        const BeamHeading none = ResolveBeamHeading(1.0f, 0.0f, 0.0f, false);
        check(!none.from_anchor && std::fabs(none.lead - kAnchorMinLeadMeters) < 1e-4f,
              "an unanchored frame uses the minimum standoff");

        // A stale anchor far away must not be trusted for the lead either.
        const BeamHeading stale = ResolveBeamHeading(1.0f, 0.0f, 500.0f, true);
        check(!stale.from_anchor,
              "an anchor beyond the chase radius is rejected as stale");
        check(std::fabs(stale.lead - kAnchorMinLeadMeters) < 1e-4f,
              "a stale anchor falls back to the minimum standoff");
    }

    return passed;
}

}  // namespace

bool RunVehicleBeamLightPolicyTests() {
    return RunTests();
}

}  // namespace spatch::tests
