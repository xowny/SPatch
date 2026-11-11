#pragma once

namespace spatch::tests {

// Guards the stimulus opt-in probe's memory layout and accumulation semantics.
//
// Why this file exists: the probe reads m_StimulusRegistered at
// StimulusReceiverComponent + 0x60, gated on m_TypeUID at +0x18. Both offsets are
// silent in-game when wrong -- a wrong gate rejects every component, and the
// census then reports a confident "opt-in gap" from a probe that never worked.
// The first version of this coverage was a throwaway script, so nothing stopped
// the offset regressing; it is permanent for that reason.
[[nodiscard]] bool RunStimulusOptInLayoutTests();

}  // namespace spatch::tests
