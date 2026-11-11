#include "CutsceneTimingTests.h"

#include "CutsceneTiming.h"

#include <cmath>
#include <cstdio>

namespace spatch::tests {
namespace {

constexpr float kRenderDt = 1.0f / 60.0f;

bool Expect(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "cutscene timing test failed: %s\n", message);
    }
    return condition;
}

bool Near(float a, float b) {
    return std::fabs(a - b) <= 0.000001f;
}

}  // namespace

bool RunCutsceneTimingTests() {
    using spatch::hooks::CutscenePauseState;
    using spatch::hooks::ResolveCutsceneFrameflowDelta;
    using spatch::hooks::ResolveCutsceneSceneTime;

    bool ok = true;

    // --- frame flow: the repair exists for a zero frame on a live clock -----
    {
        const auto live = ResolveCutsceneFrameflowDelta(
            true, CutscenePauseState{}, true, 0, 0.0f, kRenderDt);
        ok = Expect(live.applied_zero_dt_fix, "a zero frame on a live clock must be repaired") && ok;
        ok = Expect(Near(live.forwarded_dt, kRenderDt),
                    "the repaired frame must forward one live render tick") && ok;
    }

    // --- frame flow: a real frame is never rewritten ------------------------
    {
        const float real_dt = 0.0125f;
        const auto real = ResolveCutsceneFrameflowDelta(
            true, CutscenePauseState{}, true, 0, real_dt, real_dt);
        ok = Expect(!real.applied_zero_dt_fix, "a real frame must not be repaired") && ok;
        ok = Expect(Near(real.forwarded_dt, real_dt), "a real frame must pass through") && ok;
    }

    // --- frame flow: paused means frozen, not duplicated --------------------
    {
        CutscenePauseState ui_paused{};
        ui_paused.ui_paused = true;
        const auto paused = ResolveCutsceneFrameflowDelta(
            true, ui_paused, true, 0, 0.0f, kRenderDt);
        ok = Expect(!paused.applied_zero_dt_fix, "a paused frame must not be repaired") && ok;
        ok = Expect(Near(paused.forwarded_dt, 0.0f), "a paused frame must forward zero") && ok;

        CutscenePauseState sim_paused{};
        sim_paused.simtime_paused = true;
        const auto stopped = ResolveCutsceneFrameflowDelta(
            true, sim_paused, true, 0, 0.0f, kRenderDt);
        ok = Expect(!stopped.applied_zero_dt_fix,
                    "a frame with the simulation clock stopped must not be repaired") && ok;

        // Positive control: the identical sample with a running clock is
        // repaired, so the two assertions above are testing the gate and not
        // an unrelated early-out.
        const auto running = ResolveCutsceneFrameflowDelta(
            true, CutscenePauseState{}, true, 0, 0.0f, kRenderDt);
        ok = Expect(running.applied_zero_dt_fix,
                    "the same sample with a running clock must be repaired") && ok;
    }

    // --- frame flow: outside cutscene scope nothing is touched --------------
    {
        const auto outside = ResolveCutsceneFrameflowDelta(
            false, CutscenePauseState{}, true, 0, 0.0f, kRenderDt);
        ok = Expect(!outside.applied_zero_dt_fix, "gameplay frames must not be repaired") && ok;
    }

    // --- scene time: a duplicated step is filled with a live tick -----------
    {
        const auto dup = ResolveCutsceneSceneTime(
            true, false, true, false, 1.000f, 1.000f, 1.000f, kRenderDt, 0);
        ok = Expect(dup.repaired_timing, "a duplicated scene step must be repaired") && ok;
        ok = Expect(Near(dup.applied_scene_time, 1.000f + kRenderDt),
                    "the duplicated step must advance by one live tick") && ok;
    }

    // --- scene time: a real step is preserved ------------------------------
    {
        // Recalibrated 2026-10-24: a 21 ms step at a 60 Hz base is now an
        // INTENDED repair target (the scene-time-drift capture: the engine
        // steps the scene timeline at ~21 ms while rendering at 60 Hz, which
        // is the drift FixCutsceneSceneTime exists to remove), so 0.021 can no
        // longer stand for "a real step". A jittered single tick - 8% above
        // the live cadence, below the 1.25x anomaly gate, outside the
        // 20.5-23.5 ms short-step band and not a cadence multiple - is the
        // real-step shape that must pass through.
        const float step = 0.018f;
        const auto real = ResolveCutsceneSceneTime(
            true, false, true, false, 1.000f, 1.000f, 1.000f + step, kRenderDt, 0);
        ok = Expect(!real.repaired_timing, "a real scene step must not be repaired") && ok;
        ok = Expect(Near(real.applied_scene_time, 1.000f + step),
                    "a real scene step must pass through unchanged") && ok;
    }

    // --- scene time: the captured 21 ms drift step is repaired -------------
    {
        // Positive control for the recalibrated case above: the same shape
        // with a 21 ms step (inside the observed 20.5-23.5 ms short-step band
        // at a 60 Hz base) must be pulled back onto the live cadence.
        const auto drift = ResolveCutsceneSceneTime(
            true, false, true, false, 1.000f, 1.000f, 1.021f, kRenderDt, 0);
        ok = Expect(drift.repaired_timing,
                    "a captured 21 ms drift step must be repaired") && ok;
        ok = Expect(Near(drift.applied_scene_time, 1.000f + kRenderDt),
                    "the repaired step must advance by one live tick") && ok;
    }

    // --- scene time: paused or syncing timelines are left alone ------------
    {
        const auto paused = ResolveCutsceneSceneTime(
            true, true, true, false, 1.000f, 1.000f, 1.000f, kRenderDt, 0);
        ok = Expect(!paused.repaired_timing, "a paused scene timeline must not be advanced") && ok;
        ok = Expect(Near(paused.applied_scene_time, 1.000f),
                    "a paused scene timeline must forward the raw value") && ok;

        const auto sync = ResolveCutsceneSceneTime(
            true, false, true, true, 1.000f, 1.000f, 1.000f, kRenderDt, 0);
        ok = Expect(!sync.repaired_timing, "a syncing timeline must not be repaired") && ok;
    }

    // --- scene time: disabled leaves everything alone ----------------------
    {
        const auto off = ResolveCutsceneSceneTime(
            true, false, false, false, 1.000f, 1.000f, 1.000f, kRenderDt, 0);
        ok = Expect(!off.repaired_timing, "a disabled repair must not fire") && ok;
    }

    // --- cadence tracker: a fast timeline does not fall back on one sample --
    {
        spatch::hooks::CutsceneCadenceTracker tracker{};
        spatch::hooks::TrackCutsceneBaseDelta(tracker, 1.0f / 144.0f, 0);
        const float after_one_30hz = spatch::hooks::TrackCutsceneBaseDelta(
            tracker, 1.0f / 30.0f, 0);
        ok = Expect(after_one_30hz < 0.02f,
                    "one 30 Hz sample must not replace an established 144 Hz cadence") && ok;
    }

    return ok;
}

}  // namespace spatch::tests
