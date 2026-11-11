#pragma once

namespace spatch::tests {

// Pins the cutscene timing repair contract: a zero frame is repaired only
// while the simulation clock is running, and the scene-time rewrite fills
// duplicated NIS steps without displacing a live timeline.
bool RunCutsceneTimingTests();

}  // namespace spatch::tests
