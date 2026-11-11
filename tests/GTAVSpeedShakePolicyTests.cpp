#include "GTAVSpeedShakePolicyTests.h"

#include "../src/GTAVSpeedShakePolicy.h"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>

namespace {

using namespace spatch::gtav_speed_shake;

constexpr std::array<SineOscillator, 3> kExpectedRelativeX{{
    {0.04f, 1.2444f, 0.0f},
    {0.07f, 0.8712f, 0.0f},
    {0.03f, 2.0568f, 0.0f},
}};
constexpr std::array<SineOscillator, 6> kExpectedRelativeZ{{
    {0.10f, 0.9768f, 0.75f},
    {0.15f, 0.528f, 0.75f},
    {0.07f, 1.2f, 0.75f},
    {0.03f, 6.76f, 0.0f},
    {0.02f, 3.36f, 0.0f},
    {0.02f, 4.63968f, 0.0f},
}};
constexpr std::array<SineOscillator, 2> kExpectedRotationX{{
    {0.01f, 2.111f, 0.0f},
    {0.01f, 1.333f, 0.0f},
}};
constexpr std::array<SineOscillator, 1> kExpectedRotationY{{
    {0.00666f, 3.111f, 0.0f},
}};

static_assert(kMinimumForwardSpeedMetersPerSecond == 25.0f);
static_assert(kMaximumForwardSpeedMetersPerSecond == 45.0f);
static_assert(kStockStrength == 1.0f);
static_assert(kDefaultStrength == 1.85f);
static_assert(kMinimumStrength == 0.0f);
static_assert(kMaximumStrength == 3.0f);
static_assert(kDefaultTuning == Tuning{1.85f, 25.0f, 45.0f});
static_assert(kStockTuning == Tuning{1.0f, 25.0f, 45.0f});
static_assert(kSpeedResponseSpringConstant == 10.0f);
static_assert(kAttackDurationSeconds == 1.0f);
static_assert(kSustainEnvelope == 0.225f);
static_assert(kRelativeXOscillators == kExpectedRelativeX);
static_assert(kRelativeZOscillators == kExpectedRelativeZ);
static_assert(kRotationXOscillators == kExpectedRotationX);
static_assert(kRotationYOscillators == kExpectedRotationY);
static_assert(!kHasRelativeYTranslation);
static_assert(!kHasYawRotation);
static_assert(!kHasFovEffect);
static_assert(!kHasMotionBlurEffect);
static_assert(!kHasControllerRumble);
static_assert(!ShouldPreserveRuntimeStateWithoutAdvance(1, 1.0f / 60.0f));
static_assert(ShouldPreserveRuntimeStateWithoutAdvance(2, 0.0f));
static_assert(ShouldPreserveRuntimeStateWithoutAdvance(1, 0.0f));
static_assert(ShouldPreserveRuntimeStateWithoutAdvance(1, -1.0f));

bool Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "GTAVSpeedShakePolicyTests: " << message << '\n';
    }
    return condition;
}

bool NearlyEqual(float actual,
                 float expected,
                 float tolerance = 0.000001f) {
    return std::isfinite(actual) && std::isfinite(expected) &&
           std::abs(actual - expected) <= tolerance;
}

bool OffsetsAreFinite(const Offsets& offsets) {
    return std::isfinite(offsets.relative_x_meters) &&
           std::isfinite(offsets.relative_z_meters) &&
           std::isfinite(offsets.rotation_x_radians) &&
           std::isfinite(offsets.rotation_y_radians);
}

bool OffsetsNearlyScaled(const Offsets& actual,
                         const Offsets& stock,
                         float strength,
                         float tolerance = 0.0000001f) {
    return NearlyEqual(actual.relative_x_meters,
                       stock.relative_x_meters * strength,
                       tolerance) &&
           NearlyEqual(actual.relative_z_meters,
                       stock.relative_z_meters * strength,
                       tolerance) &&
           NearlyEqual(actual.rotation_x_radians,
                       stock.rotation_x_radians * strength,
                       tolerance) &&
           NearlyEqual(actual.rotation_y_radians,
                       stock.rotation_y_radians * strength,
                       tolerance);
}

bool OffsetsAreWithin(const Offsets& offsets, const Offsets& bounds) {
    return OffsetsAreFinite(offsets) && OffsetsAreFinite(bounds) &&
           std::abs(offsets.relative_x_meters) <=
               bounds.relative_x_meters &&
           std::abs(offsets.relative_z_meters) <=
               bounds.relative_z_meters &&
           std::abs(offsets.rotation_x_radians) <=
               bounds.rotation_x_radians &&
           std::abs(offsets.rotation_y_radians) <=
               bounds.rotation_y_radians;
}

Offsets LegacyStockSampleProfile(double phase_time_seconds,
                                 float speed_factor,
                                 float envelope) {
    const double scale =
        static_cast<double>(ClampUnitFinite(speed_factor)) *
        static_cast<double>(std::clamp(
            std::isfinite(envelope) ? envelope : 0.0f,
            0.0f,
            kSustainEnvelope));
    if (!(scale > 0.0)) {
        return {};
    }

    return Offsets{
        ClampOffset(
            SampleOscillators(kRelativeXOscillators, phase_time_seconds) *
                scale,
            kMaximumRelativeXMeters),
        ClampOffset(
            SampleOscillators(kRelativeZOscillators, phase_time_seconds) *
                scale,
            kMaximumRelativeZMeters),
        ClampOffset(
            SampleOscillators(kRotationXOscillators, phase_time_seconds) *
                scale,
            kMaximumRotationXRadians),
        ClampOffset(
            SampleOscillators(kRotationYOscillators, phase_time_seconds) *
                scale,
            kMaximumRotationYRadians),
    };
}

float Length(const Vec3& value) {
    return static_cast<float>(std::sqrt(Dot(value, value)));
}

float IntegrateResponse(int step_count) {
    float value = 0.0f;
    const float delta_seconds = 1.0f / static_cast<float>(step_count);
    for (int index = 0; index < step_count; ++index) {
        value = StepSpeedResponse(value, 1.0f, delta_seconds);
    }
    return value;
}

}  // namespace

namespace spatch::tests {

bool RunGTAVSpeedShakePolicyTests() {
    bool passed = true;
    const auto check = [&passed](bool condition, const char* message) {
        passed = Expect(condition, message) && passed;
    };

    check(kRelativeXOscillators == kExpectedRelativeX &&
              kRelativeZOscillators == kExpectedRelativeZ &&
              kRotationXOscillators == kExpectedRotationX &&
              kRotationYOscillators == kExpectedRotationY,
          "shipped oscillator metadata changed");
    check(kMinimumForwardSpeedMetersPerSecond == 25.0f &&
              kMaximumForwardSpeedMetersPerSecond == 45.0f &&
              kDefaultTuning == Tuning{1.85f, 25.0f, 45.0f} &&
              kStockTuning == Tuning{1.0f, 25.0f, 45.0f} &&
              kMaximumStrength == 3.0f &&
              kSpeedResponseSpringConstant == 10.0f &&
              kAttackDurationSeconds == 1.0f &&
              kSustainEnvelope == 0.225f,
          "shipped ramp, spring, or envelope metadata changed");
    check(!kHasRelativeYTranslation && !kHasYawRotation &&
              !kHasFovEffect && !kHasMotionBlurEffect &&
              !kHasControllerRumble,
          "unsupported channels must remain absent");

    const Tuning invalid_non_finite{
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::quiet_NaN(),
    };
    check(NormalizeTuning(invalid_non_finite) == kDefaultTuning,
          "non-finite tuning should fall back to enabled defaults");
    check(NormalizeTuning(Tuning{-10.0f, 10.0f, 20.0f}) ==
              Tuning{0.0f, 10.0f, 20.0f} &&
              NormalizeTuning(Tuning{10.0f, 10.0f, 20.0f}) ==
                  Tuning{3.0f, 10.0f, 20.0f},
          "finite strength should clamp to the supported 0-300 percent range");
    check(NormalizeTuning(Tuning{1.0f, 45.0f, 25.0f}) ==
              kStockTuning &&
              NormalizeTuning(Tuning{1.0f, -1.0f, 45.0f}) ==
                  kStockTuning &&
              NormalizeTuning(Tuning{1.0f, 0.0f, 1.0f}) ==
                  Tuning{1.0f, 0.0f, 1.0f},
          "invalid threshold pairs should fall back without rejecting valid pairs");

    check(ResolveSpeedTarget(-100.0f) == 0.0f &&
              ResolveSpeedTarget(0.0f) == 0.0f &&
              ResolveSpeedTarget(25.0f) == 0.0f &&
              NearlyEqual(ResolveSpeedTarget(35.0f), 0.5f) &&
              ResolveSpeedTarget(45.0f) == 1.0f &&
              ResolveSpeedTarget(100.0f) == 1.0f,
          "signed speed ramp should clamp and reject reverse motion");
    const Tuning custom_thresholds{1.25f, 10.0f, 30.0f};
    check(ResolveSpeedTarget(10.0f, custom_thresholds) == 0.0f &&
              NearlyEqual(
                  ResolveSpeedTarget(20.0f, custom_thresholds), 0.5f) &&
              ResolveSpeedTarget(30.0f, custom_thresholds) == 1.0f &&
              NearlyEqual(
                  ResolveSpeedTarget(
                      35.0f, Tuning{1.0f, 45.0f, 25.0f}),
                  0.5f),
          "custom thresholds should drive the ramp and invalid pairs should fall back");
    State custom_threshold_state{};
    State invalid_tuning_state{};
    check(Advance(custom_threshold_state,
                  20.0f,
                  1.0f / 60.0f,
                  custom_thresholds) &&
              NearlyEqual(
                  custom_threshold_state.target_speed_factor, 0.5f) &&
              Advance(invalid_tuning_state,
                      35.0f,
                      1.0f / 60.0f,
                      invalid_non_finite) &&
              NearlyEqual(
                  invalid_tuning_state.target_speed_factor, 0.5f),
          "Advance should use custom thresholds and normalized fallback tuning");
    check(ResolveSpeedTarget(
              std::numeric_limits<float>::quiet_NaN()) == 0.0f &&
              ResolveSpeedTarget(
                  std::numeric_limits<float>::infinity()) == 0.0f,
          "non-finite speeds should fail closed");

    check(SlowInOut(-1.0f) == 0.0f && SlowInOut(0.0f) == 0.0f &&
              NearlyEqual(SlowInOut(0.25f), 0.14644661f) &&
              NearlyEqual(SlowInOut(0.5f), 0.5f) &&
              NearlyEqual(SlowInOut(0.75f), 0.85355339f) &&
              SlowInOut(1.0f) == 1.0f && SlowInOut(2.0f) == 1.0f,
          "cosine SlowInOut checkpoints should match the stock curve");

    const float one_step = StepSpeedResponse(0.0f, 1.0f, 1.0f);
    check(NearlyEqual(one_step, 0.95767078f),
          "one-second spring response should match exp(-sqrt(10) * dt)");
    check(NearlyEqual(IntegrateResponse(30), one_step, 0.000003f) &&
              NearlyEqual(IntegrateResponse(60), one_step, 0.000003f) &&
              NearlyEqual(IntegrateResponse(120), one_step, 0.000003f),
          "spring response should be stable across split frame deltas");
    check(StepSpeedResponse(0.75f, 0.0f, 0.0f) == 0.75f &&
              StepSpeedResponse(0.75f, 0.0f, -1.0f) == 0.75f &&
              StepSpeedResponse(
                  0.75f,
                  0.0f,
                  std::numeric_limits<float>::quiet_NaN()) == 0.75f,
          "invalid spring deltas should preserve the prior factor");

    check(ResolveAttackEnvelope(0.0f) == 0.0f &&
              NearlyEqual(ResolveAttackEnvelope(0.25f), 0.05625f) &&
              NearlyEqual(ResolveAttackEnvelope(0.5f), 0.1125f) &&
              ResolveAttackEnvelope(1.0f) == 0.225f &&
              ResolveAttackEnvelope(10.0f) == 0.225f,
          "attack should rise linearly for one second and then sustain");

    State below_threshold{};
    check(Advance(below_threshold, 0.0f, 0.125f),
          "positive delta should advance below the speed threshold");
    const Sample quiet_sample = CurrentSample(below_threshold);
    check(NearlyEqual(
              static_cast<float>(below_threshold.phase_time_seconds),
              0.125f) &&
              below_threshold.attack_started &&
              NearlyEqual(below_threshold.attack_elapsed_seconds, 0.0f) &&
              quiet_sample.target_speed_factor == 0.0f &&
              quiet_sample.speed_factor == 0.0f &&
              quiet_sample.envelope == 0.0f &&
              quiet_sample.offsets == Offsets{},
          "first frame should advance phase but start the attack at time zero");
    check(Advance(below_threshold, 0.0f, 0.125f) &&
              NearlyEqual(
                  static_cast<float>(below_threshold.phase_time_seconds),
                  0.25f) &&
              NearlyEqual(
                  below_threshold.attack_elapsed_seconds, 0.125f),
          "later frames should advance the stock one-second attack");
    below_threshold.target_speed_factor = 1.0f;
    below_threshold.speed_factor = 1.0f;
    const Sample resumed_sample = CurrentSample(below_threshold);
    const Offsets direct_phase_sample = SampleProfile(
        0.25,
        1.0f,
        ResolveAttackEnvelope(0.125f));
    check(resumed_sample.offsets == direct_phase_sample &&
              std::abs(resumed_sample.offsets.relative_x_meters) > 0.0f,
          "resuming amplitude should use the continuously advanced phase");

    State active_first_frame{};
    check(Advance(active_first_frame, 45.0f, 0.125f),
          "active first frame should advance successfully");
    const Sample active_first_sample = CurrentSample(active_first_frame);
    check(active_first_frame.attack_started &&
              active_first_frame.attack_elapsed_seconds == 0.0f &&
              active_first_sample.target_speed_factor == 1.0f &&
              active_first_sample.speed_factor > 0.0f &&
              active_first_sample.envelope == 0.0f &&
              active_first_sample.offsets == Offsets{},
          "first active frame should advance phase and spring at zero attack envelope");
    check(Advance(active_first_frame, 45.0f, 0.125f) &&
              NearlyEqual(active_first_frame.attack_elapsed_seconds, 0.125f) &&
              !IsEffectivelyZero(CurrentSample(active_first_frame).offsets),
          "second active frame should preserve attack timing and become visible");

    State zero_strength_state{};
    const Tuning zero_strength{0.0f, 25.0f, 45.0f};
    check(Advance(zero_strength_state, 45.0f, 0.125f, zero_strength) &&
              Advance(zero_strength_state, 45.0f, 0.125f, zero_strength),
          "zero strength should not disable persistent state updates");
    const Sample zero_strength_sample =
        CurrentSample(zero_strength_state, zero_strength);
    check(NearlyEqual(
              static_cast<float>(zero_strength_state.phase_time_seconds),
              0.25f) &&
              NearlyEqual(
                  zero_strength_state.attack_elapsed_seconds, 0.125f) &&
              zero_strength_sample.target_speed_factor == 1.0f &&
              zero_strength_sample.speed_factor > 0.0f &&
              zero_strength_sample.offsets == Offsets{},
          "zero strength should mute all channels without freezing phase, spring, or attack");

    const Offsets phase_zero =
        SampleProfile(0.0, 1.0f, 0.225f, kStockTuning);
    check(NearlyEqual(phase_zero.relative_x_meters, 0.0f) &&
              NearlyEqual(phase_zero.relative_z_meters, -0.072f) &&
              NearlyEqual(phase_zero.rotation_x_radians, 0.0f) &&
              NearlyEqual(phase_zero.rotation_y_radians, 0.0f),
          "phase-zero profile sample should match the verified phases");
    const Offsets phase_eighth =
        SampleProfile(0.125, 1.0f, 0.225f, kStockTuning);
    check(NearlyEqual(phase_eighth.relative_x_meters, 0.024159761f) &&
              NearlyEqual(phase_eighth.relative_z_meters, -0.061925955f) &&
              NearlyEqual(phase_eighth.rotation_x_radians, 0.004189718f) &&
              NearlyEqual(phase_eighth.rotation_y_radians, 0.000963317f),
          "deterministic mixed-frequency profile sample changed");

    for (const double phase : {0.0, 0.125, 12.345}) {
        for (const float factor : {0.25f, 1.0f}) {
            const Offsets legacy = LegacyStockSampleProfile(
                phase, factor, kSustainEnvelope);
            const Offsets tuned = SampleProfile(
                phase, factor, kSustainEnvelope, kStockTuning);
            check(tuned == legacy,
                  "100 percent strength must remain bit-equivalent to the stock profile math");
        }
    }
    const Offsets enabled_default =
        SampleProfile(0.125, 1.0f, kSustainEnvelope);
    const Offsets explicit_default = SampleProfile(
        0.125, 1.0f, kSustainEnvelope, kDefaultTuning);
    const Offsets maximum_strength = SampleProfile(
        0.125,
        1.0f,
        kSustainEnvelope,
        Tuning{kMaximumStrength, 25.0f, 45.0f});
    const Offsets clamped_maximum_strength = SampleProfile(
        0.125,
        1.0f,
        kSustainEnvelope,
        Tuning{100.0f, 25.0f, 45.0f});
    check(enabled_default == explicit_default &&
              OffsetsNearlyScaled(
                  enabled_default, phase_eighth, kDefaultStrength) &&
              OffsetsNearlyScaled(
                  maximum_strength, phase_eighth, kMaximumStrength) &&
              clamped_maximum_strength == maximum_strength &&
              SampleProfile(0.125,
                            1.0f,
                            kSustainEnvelope,
                            zero_strength) == Offsets{},
          "strength should scale all four channels at 0, 100, 185, and 300 percent");
    check(SampleProfile(0.125,
                        1.0f,
                        kSustainEnvelope,
                        invalid_non_finite) == enabled_default,
          "invalid profile tuning should normalize before sampling");
    const State fully_active_state{0.125, 1.0f, 1.0f, 1.0f, true};
    check(CurrentSample(fully_active_state, kStockTuning).offsets ==
              phase_eighth &&
              CurrentSample(fully_active_state).offsets ==
                  enabled_default &&
              CurrentSample(fully_active_state, zero_strength).offsets ==
                  Offsets{},
          "CurrentSample should apply stock, default, and zero-strength tuning without changing state semantics");

    const State valid_state{0.75, 0.5f, 0.25f, 0.4f};
    for (const float invalid_delta : {
             0.0f,
             -1.0f,
             std::numeric_limits<float>::quiet_NaN(),
             std::numeric_limits<float>::infinity()}) {
        State unchanged = valid_state;
        check(!Advance(unchanged, 45.0f, invalid_delta) &&
                  unchanged == valid_state,
              "invalid delta should leave all state unchanged");
    }

    State corrupted{
        std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::quiet_NaN(),
    };
    const Sample safe_corrupt_sample = CurrentSample(corrupted);
    check(OffsetsAreFinite(safe_corrupt_sample.offsets) &&
              safe_corrupt_sample.target_speed_factor == 0.0f &&
              safe_corrupt_sample.speed_factor == 0.0f &&
              safe_corrupt_sample.envelope == 0.0f,
          "sampling corrupt state should return finite, disabled values");
    check(Advance(corrupted,
                  std::numeric_limits<float>::quiet_NaN(),
                  1.0f / 60.0f),
          "valid delta should sanitize state even with an invalid speed");
    const Sample sanitized_sample = CurrentSample(corrupted);
    check(std::isfinite(corrupted.phase_time_seconds) &&
              std::isfinite(corrupted.attack_elapsed_seconds) &&
              std::isfinite(corrupted.target_speed_factor) &&
              std::isfinite(corrupted.speed_factor) &&
              OffsetsAreFinite(sanitized_sample.offsets),
          "a valid update should keep state and output finite");

    const Tuning supported_maximum{
        kMaximumStrength,
        kMinimumForwardSpeedMetersPerSecond,
        kMaximumForwardSpeedMetersPerSecond,
    };
    const Offsets maximum_bounds = MaximumChannelOffsets(supported_maximum);
    const Offsets clamped_sample =
        SampleProfile(12.345, 100.0f, 100.0f, supported_maximum);
    check(maximum_bounds ==
              Offsets{kMaximumSupportedRelativeXMeters,
                      kMaximumSupportedRelativeZMeters,
                      kMaximumSupportedRotationXRadians,
                      kMaximumSupportedRotationYRadians} &&
              OffsetsAreWithin(clamped_sample, maximum_bounds),
          "sample channels should remain finite and within profile bounds");

    const Pose stock_pose{
        {0.0f, 0.0f, 0.0f},
        {0.0f, 10.0f, 0.0f},
        {0.0f, 0.0f, 1.0f},
    };
    Pose translated_pose{};
    Sample translation_sample{};
    translation_sample.offsets.relative_x_meters = 1.0f;
    translation_sample.offsets.relative_z_meters = 2.0f;
    check(TryApplyToPose(stock_pose, translation_sample, translated_pose) &&
              translated_pose.eye == Vec3{1.0f, 0.0f, 2.0f} &&
              translated_pose.look == Vec3{1.0f, 10.0f, 2.0f} &&
              translated_pose.up == Vec3{0.0f, 0.0f, 1.0f},
          "translation should move eye and look along camera right and up");

    Pose pitched_pose{};
    Sample pitch_sample{};
    pitch_sample.offsets.rotation_x_radians =
        static_cast<float>(kPi * 0.5);
    check(TryApplyToPose(stock_pose, pitch_sample, pitched_pose) &&
              NearlyEqual(pitched_pose.look.x, 0.0f) &&
              NearlyEqual(pitched_pose.look.y, 0.0f, 0.000002f) &&
              NearlyEqual(pitched_pose.look.z, 10.0f, 0.000002f) &&
              NearlyEqual(pitched_pose.up.x, 0.0f) &&
              NearlyEqual(pitched_pose.up.y, -1.0f) &&
              NearlyEqual(pitched_pose.up.z, 0.0f, 0.000002f),
          "positive local-X rotation should pitch the view upward");

    Pose rolled_pose{};
    Sample roll_sample{};
    roll_sample.offsets.rotation_y_radians =
        static_cast<float>(kPi * 0.5);
    check(TryApplyToPose(stock_pose, roll_sample, rolled_pose) &&
              NearlyEqual(rolled_pose.look.x, 0.0f) &&
              NearlyEqual(rolled_pose.look.y, 10.0f) &&
              NearlyEqual(rolled_pose.look.z, 0.0f) &&
              NearlyEqual(rolled_pose.up.x, 1.0f) &&
              NearlyEqual(rolled_pose.up.y, 0.0f) &&
              NearlyEqual(rolled_pose.up.z, 0.0f, 0.000002f),
          "positive local-Y rotation should roll around post-pitch forward");

    Vec3 oblique_forward{};
    Vec3 oblique_up_seed{0.1f, -0.2f, 1.0f};
    check(TryNormalize(Vec3{0.5f, 0.7f, 0.5f}, oblique_forward),
          "oblique test forward should normalize");
    oblique_up_seed = Subtract(
        oblique_up_seed,
        Scale(oblique_forward,
              static_cast<float>(Dot(oblique_up_seed, oblique_forward))));
    Vec3 oblique_up{};
    check(TryNormalize(oblique_up_seed, oblique_up),
          "oblique test up should normalize");
    const Vec3 oblique_eye{2.0f, -3.0f, 1.0f};
    const Pose oblique_pose{
        oblique_eye,
        Add(oblique_eye, Scale(oblique_forward, 10.0f)),
        oblique_up,
    };
    Sample oblique_pitch_sample{};
    oblique_pitch_sample.offsets.rotation_x_radians = 0.2f;
    Pose oblique_pitched_pose{};
    check(TryApplyToPose(
              oblique_pose, oblique_pitch_sample, oblique_pitched_pose),
          "oblique pitch reference should produce a valid pose");
    Sample oblique_pitch_roll_sample = oblique_pitch_sample;
    oblique_pitch_roll_sample.offsets.rotation_y_radians = 0.3f;
    Pose oblique_pitch_roll_pose{};
    check(TryApplyToPose(oblique_pose,
                         oblique_pitch_roll_sample,
                         oblique_pitch_roll_pose),
          "oblique pitch-and-roll sample should produce a valid pose");
    Vec3 oblique_pitched_forward{};
    Vec3 oblique_pitched_up{};
    check(TryNormalize(
              Subtract(oblique_pitched_pose.look,
                       oblique_pitched_pose.eye),
              oblique_pitched_forward) &&
              TryNormalize(oblique_pitched_pose.up, oblique_pitched_up),
          "oblique pitched reference basis should remain valid");
    const Vec3 expected_oblique_rolled_up = Add(
        Scale(oblique_pitched_up, std::cos(0.3f)),
        Scale(Cross(oblique_pitched_forward, oblique_pitched_up),
              std::sin(0.3f)));
    const Vec3 actual_oblique_forward = Subtract(
        oblique_pitch_roll_pose.look, oblique_pitch_roll_pose.eye);
    check(NearlyEqual(Length(actual_oblique_forward), 10.0f, 0.000003f) &&
              NearlyEqual(
                  static_cast<float>(Dot(actual_oblique_forward,
                                         oblique_pitched_forward)),
                  10.0f,
                  0.000003f) &&
              NearlyEqual(oblique_pitch_roll_pose.up.x,
                          expected_oblique_rolled_up.x,
                          0.000003f) &&
              NearlyEqual(oblique_pitch_roll_pose.up.y,
                          expected_oblique_rolled_up.y,
                          0.000003f) &&
              NearlyEqual(oblique_pitch_roll_pose.up.z,
                          expected_oblique_rolled_up.z,
                          0.000003f),
          "roll should remain local to the post-pitch forward on an oblique basis");

    Pose combined_pose{};
    Sample combined_sample{};
    combined_sample.offsets = phase_eighth;
    check(TryApplyToPose(stock_pose, combined_sample, combined_pose),
          "verified profile sample should produce a valid pose");
    const Vec3 combined_forward =
        Subtract(combined_pose.look, combined_pose.eye);
    check(NearlyEqual(Length(combined_forward), 10.0f, 0.000002f) &&
              NearlyEqual(Length(combined_pose.up), 1.0f, 0.000002f) &&
              std::abs(Dot(combined_forward, combined_pose.up)) <= 0.000002,
          "pose application should preserve distance and an orthonormal up axis");

    Sample maximum_pose_sample{};
    maximum_pose_sample.offsets = clamped_sample;
    Pose maximum_pose{};
    check(TryApplyToPose(
              stock_pose, maximum_pose_sample, maximum_pose),
          "maximum supported sample should produce a valid pose");
    const Vec3 maximum_pose_translation =
        Subtract(maximum_pose.eye, stock_pose.eye);
    const Vec3 maximum_pose_forward =
        Subtract(maximum_pose.look, maximum_pose.eye);
    const float maximum_translation_length = static_cast<float>(std::hypot(
        maximum_bounds.relative_x_meters,
        maximum_bounds.relative_z_meters));
    check(Length(maximum_pose_translation) <=
              maximum_translation_length + 0.000001f &&
              NearlyEqual(Length(maximum_pose_forward), 10.0f, 0.000002f) &&
              NearlyEqual(Length(maximum_pose.up), 1.0f, 0.000002f) &&
              std::abs(Dot(maximum_pose_forward, maximum_pose.up)) <=
                  0.000002,
          "maximum-strength pose should remain within translation and basis bounds");

    const Pose sentinel_pose{
        {9.0f, 8.0f, 7.0f},
        {6.0f, 5.0f, 4.0f},
        {3.0f, 2.0f, 1.0f},
    };
    Pose unchanged_pose = sentinel_pose;
    check(!TryApplyToPose(stock_pose, Sample{}, unchanged_pose) &&
              unchanged_pose == sentinel_pose,
          "effectively-zero sample should not modify the output pose");
    const std::array<Pose, 3> degenerate_poses{{
        Pose{{0.0f, 0.0f, 0.0f},
             {0.0f, 0.0f, 0.0f},
             {0.0f, 0.0f, 1.0f}},
        Pose{{0.0f, 0.0f, 0.0f},
             {0.0f, 1.0f, 0.0f},
             {0.0f, 2.0f, 0.0f}},
        Pose{{std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f},
             {0.0f, 1.0f, 0.0f},
             {0.0f, 0.0f, 1.0f}},
    }};
    for (const Pose& degenerate_pose : degenerate_poses) {
        unchanged_pose = sentinel_pose;
        check(!TryApplyToPose(
                  degenerate_pose, combined_sample, unchanged_pose) &&
                  unchanged_pose == sentinel_pose,
              "degenerate pose basis should fail atomically");
    }
    Sample invalid_pose_sample = combined_sample;
    invalid_pose_sample.offsets.rotation_x_radians =
        std::numeric_limits<float>::infinity();
    unchanged_pose = sentinel_pose;
    check(!TryApplyToPose(stock_pose,
                          invalid_pose_sample,
                          unchanged_pose) &&
              unchanged_pose == sentinel_pose,
          "non-finite pose sample should fail atomically");

    State reset_state{2.0, 1.0f, 1.0f, 1.0f};
    Reset(reset_state);
    check(reset_state == State{}, "reset should clear all persistent state");

    return passed;
}

}  // namespace spatch::tests
