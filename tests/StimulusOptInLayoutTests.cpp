#include "StimulusOptInLayoutTests.h"

#include "../src/StimulusTelemetry.h"
#include "../src/StimulusInitEmitterProbe.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>

namespace spatch::tests {
namespace {

// --- Layout literals, NOT the production constants. ------------------------
// Independently transcribed from the documented SimComponent layout so a
// production drift fails this test instead of silently agreeing with itself.
// This is the whole point: an earlier throwaway version of this coverage built
// its fixture FROM kSimComponentTypeUidOffset and then asserted the guard
// accepted it. That is self-consistency, not evidence, and it reported PASS
// while the constant was the wrong 0x10.
constexpr std::size_t kDocTypeUidOffset = 0x18;
constexpr std::size_t kDocOptInOffset = 0x60;
constexpr std::uint32_t kDocReceiverTypeUid = 0x54000001;
constexpr std::size_t kComponentBytes = 0x80;

using Component = std::array<std::uint8_t, kComponentBytes>;

int g_failures = 0;

bool Expect(bool condition, const char* message) {
    if (!condition) {
        std::cout << "  FAIL " << message << '\n';
        ++g_failures;
    }
    return condition;
}

// A synthetic StimulusReceiverComponent built to the documented layout.
Component MakeReceiver() {
    Component component{};
    const std::uint32_t uid = kDocReceiverTypeUid;
    std::memcpy(component.data() + kDocTypeUidOffset, &uid, sizeof(uid));
    return component;
}

void SetBit(Component& component, int type) {
    std::uint32_t word = 0;
    std::memcpy(&word, &component[kDocOptInOffset + (type >> 5) * 4], 4);
    word |= (1u << (type & 31));
    std::memcpy(&component[kDocOptInOffset + (type >> 5) * 4], &word, 4);
}

// The constants must equal the documented layout. Kept as a named case because
// it is the assertion that catches an offset regression on its own, before any
// behavioural case has to notice.
bool TestLayoutConstants() {
    using namespace stimulus;
    return Expect(kSimComponentTypeUidOffset == kDocTypeUidOffset,
                  "kSimComponentTypeUidOffset == 0x18") &&
           Expect(kStimulusReceiverTypeUid == kDocReceiverTypeUid,
                  "kStimulusReceiverTypeUid == 0x54000001") &&
           Expect(kOptInWords >= 1, "kOptInWords >= 1");
}

// The raw +0x60 read is the only unguarded dereference on a per-ped hot path.
// A component that is not a StimulusReceiverComponent must never be read.
bool TestTypeUidGate() {
    using namespace stimulus;

    auto impostor = MakeReceiver();
    SetBit(impostor, 13);
    std::uint32_t wrong = 0x0BADBAD0;
    std::memcpy(impostor.data() + kDocTypeUidOffset, &wrong, sizeof(wrong));
    Expect(!OptedIn(impostor.data(), 13), "wrong TypeUID is rejected");

    // Untagged memory. With a correct 0x18 offset this must be rejected; with
    // the old 0x10 it read inside the qList and could match spuriously.
    Component untagged{};
    SetBit(untagged, 13);
    Expect(!OptedIn(untagged.data(), 13), "untagged component is rejected");

    Expect(!OptedIn(nullptr, 13), "null component is rejected");
    Expect(!OptedIn(untagged.data(), -1), "negative type is rejected");
    Expect(!OptedIn(untagged.data(), kStimulusTypeCount),
           "type past the enum is rejected");

    const auto samples = OptInSamples();
    const auto rejected = OptInGuardRejections();
    SampleOptIn(untagged.data());
    SampleOptIn(nullptr);
    Expect(OptInSamples() == samples, "a rejected component does not count as a sample");
    Expect(OptInGuardRejections() == rejected + 2,
           "a rejected component is counted as a guard rejection");

    return g_failures == 0;
}

// Accumulation must be monotonic ACROSS peds. Ped A opts in, ped B does not:
// reporting only the last ped would read as "no ped opts in" and send the next
// session down the wrong branch on data already collected.
bool TestMonotonicAccumulation() {
    using namespace stimulus;

    auto ped_a = MakeReceiver();
    SetBit(ped_a, 13);  // DRAW_WEAPON
    SetBit(ped_a, 14);  // FIRE_WEAPON
    SampleOptIn(ped_a.data());
    Expect(EverOptedIn(13), "ped A DRAW_WEAPON is recorded");
    Expect(EverOptedIn(14), "ped A FIRE_WEAPON is recorded");

    auto ped_b = MakeReceiver();  // no bits set at all
    SampleOptIn(ped_b.data());
    Expect(EverOptedIn(13), "ped B does not erase ped A's DRAW_WEAPON");
    Expect(EverOptedIn(14), "ped B does not erase ped A's FIRE_WEAPON");

    auto ped_c = MakeReceiver();
    SetBit(ped_c, 24);
    SampleOptIn(ped_c.data());
    Expect(EverOptedIn(24), "ped C adds its own type");
    Expect(EverOptedIn(13), "ped C does not erase earlier bits");

    return g_failures == 0;
}

// Every declared type must round-trip through the accumulator, including the
// word boundaries where a stride or shift error would hide.
bool TestAllTypesRoundTrip() {
    using namespace stimulus;

    Component component = MakeReceiver();
    for (int type = 0; type < kStimulusTypeCount; ++type) {
        SetBit(component, type);
    }
    SampleOptIn(component.data());

    bool all = true;
    for (int type = 0; type < kStimulusTypeCount; ++type) {
        all = all && EverOptedIn(type);
    }
    Expect(all, "all declared stimulus types accumulate");

    Component boundary = MakeReceiver();
    SetBit(boundary, 31);
    SetBit(boundary, 32);
    Expect(OptedIn(boundary.data(), 31), "type 31 is word 0 bit 31");
    Expect(OptedIn(boundary.data(), 32), "type 32 is word 1 bit 0");

    return g_failures == 0;
}

// The four verdict arms are the property the whole probe exists for, and they
// used to live as an inline ternary in a log call. Asserted here because
// "a broken probe can never masquerade as a finding" is not a claim worth
// shipping untested.
bool TestVerdictArms() {
    using namespace stimulus;

    // The resolver is PURE, so the whole truth table is reachable in any order.
    // The earlier version read globals and could only be driven into whichever
    // arms happened to match the accumulator's final state: because the
    // monotonic OR cannot be rewound, kOptInGap shipped untested and was papered
    // over with NameOf(...) != nullptr, which asserts a string literal is not
    // null and never calls the resolver at all.

    // INVALID: the guard matched nothing, so nothing was measured. Arrivals are
    // supplied non-zero to prove the guard arm wins even when they exist.
    Expect(ResolveOptInVerdict(0, 0, 0) == OptInVerdict::kInvalidGuardNoMatch,
           "zero samples with no arrivals is INVALID");
    Expect(ResolveOptInVerdict(0, 5, 0) == OptInVerdict::kInvalidGuardNoMatch,
           "zero samples with opt-in bits is INVALID, not EMISSION");
    Expect(ResolveOptInVerdict(0, 5, 7) == OptInVerdict::kInvalidGuardNoMatch,
           "zero samples beats any arrival count: INVALID");

    // REACTION: the stimuli ARE arriving. Reporting an emission gap here would
    // send Phase E hunting an emitter for stimuli that demonstrably arrive.
    Expect(ResolveOptInVerdict(10, 0, 1) == OptInVerdict::kReactionGap,
           "arrivals with no opt-in is REACTION, not OPTIN");
    Expect(ResolveOptInVerdict(10, 5, 2) == OptInVerdict::kReactionGap,
           "arrivals with opt-in bits is REACTION, not EMISSION");

    // EMISSION: a working probe, peds asked, nothing arrived.
    Expect(ResolveOptInVerdict(10, 5, 0) == OptInVerdict::kEmissionGap,
           "samples with opt-in bits and no arrivals is EMISSION");

    // OPTIN: a working probe, samples landed, nobody ever asked.
    Expect(ResolveOptInVerdict(10, 0, 0) == OptInVerdict::kOptInGap,
           "samples with no opt-in bits and no arrivals is OPTIN");

    // Every arm needs a distinct non-empty name, since the name is what a reader
    // classifies from.
    Expect(std::strcmp(NameOf(OptInVerdict::kInvalidGuardNoMatch),
                       "INVALID_guard_no_match") == 0, "INVALID arm name");
    Expect(std::strcmp(NameOf(OptInVerdict::kReactionGap), "REACTION_gap") == 0,
           "REACTION arm name");
    Expect(std::strcmp(NameOf(OptInVerdict::kEmissionGap), "EMISSION_gap") == 0,
           "EMISSION arm name");
    Expect(std::strcmp(NameOf(OptInVerdict::kOptInGap), "OPTIN_gap") == 0,
           "OPTIN arm name");

    return g_failures == 0;
}

// The two counters must move independently: a rejected component is a rejection,
// never a sample.
bool TestRejectionIsNotASample() {
    using namespace stimulus;

    const auto samples_before = OptInSamples();
    const auto rejected_before = OptInGuardRejections();

    Component impostor = MakeReceiver();
    std::uint32_t wrong = 0x0BADBAD0;
    std::memcpy(impostor.data() + kDocTypeUidOffset, &wrong, sizeof(wrong));
    SampleOptIn(impostor.data());
    Expect(OptInSamples() == samples_before,
           "a rejected component never becomes a sample");
    Expect(OptInGuardRejections() == rejected_before + 1,
           "a rejected component is counted as a rejection");

    auto ped = MakeReceiver();
    SampleOptIn(ped.data());
    Expect(OptInSamples() == samples_before + 1, "a valid receiver is sampled");
    Expect(OptInGuardRejections() == rejected_before + 1,
           "a valid receiver does not increment rejections");

    return g_failures == 0;
}

// --- Stimulus::Init emitter-capture states ---------------------------------
// The emitter is a qNode<StimulusEmitterComponent, StimulusManagerUpdateList>,
// so it registers with the central manager list and never appears on a
// SimObject; RDX at Stimulus::Init is the only place it can be captured. These
// cases cover the four reportable states because the state column is what a
// reader classifies on, and the specific failure they exist to prevent is a
// broken probe producing a plausible-looking uid out of a component the engine
// never initialised.
bool TestInitEmitterStates() {
    using namespace stimulus;

    // Signature is (captures, readable, control_ok, uid). `control_ok` is the
    // vtable match against the known emitter vftable, and it is checked BEFORE
    // the uid, so a uid read off some other object can never be reported.

    // NOT_SEEN: the instrument never fired.
    Expect(ClassifyInitEmitter(0, 0, 0, 0) == InitEmitterState::kNotSeen,
           "zero captures is NOT_SEEN");
    Expect(ClassifyInitEmitter(0, 1, 1, 0x54000002u) == InitEmitterState::kNotSeen,
           "a non-zero uid cannot rescue a detector that never ran");
    Expect(ClassifyInitEmitter(0, 9, 9, kUnassignedTypeUid) ==
               InitEmitterState::kNotSeen,
           "NOT_SEEN wins over every other input");

    // UNREADABLE: the detour ran but nothing was ever read. This is the arm
    // that must never be reported as a negative finding about the engine.
    Expect(ClassifyInitEmitter(1, 0, 0, 0) == InitEmitterState::kUnreadable,
           "captures with no successful read is UNREADABLE");
    Expect(ClassifyInitEmitter(40000, 0, 9, 0x54000002u) ==
               InitEmitterState::kUnreadable,
           "a uid passed alongside zero readable reads is still UNREADABLE");

    // INVALID: THE regression case for the control. A completed dereference of
    // some NON-emitter object yields a perfectly readable +0x18. Reporting that
    // as a uid is exactly how the four earlier readings in this campaign looked
    // proven and were not, so a failed vtable control must outrank the uid.
    Expect(ClassifyInitEmitter(1, 1, 0, 0x54000002u) ==
               InitEmitterState::kInvalid,
           "a readable non-emitter object is INVALID, not VALID");
    Expect(ClassifyInitEmitter(64, 64, 0, 0x00000042u) ==
               InitEmitterState::kInvalid,
           "a saturated budget cannot turn a failed control into VALID");
    Expect(std::strcmp(NameOf(ClassifyInitEmitter(1, 1, 0, 0x54000002u)),
                       "INVALID") == 0,
           "a failed control is spelled INVALID");

    // UNINITIALISED: the engine's 0xFFFFFFFF sentinel must map here and can
    // never reach VALID, whatever the surrounding counts say.
    Expect(ClassifyInitEmitter(1, 1, 1, kUnassignedTypeUid) ==
               InitEmitterState::kUninitialised,
           "a controlled read of the unassigned sentinel is UNINITIALISED");
    Expect(std::strcmp(NameOf(ClassifyInitEmitter(1, 1, 1, 0xFFFFFFFFu)),
                       "UNINITIALISED") == 0,
           "0xFFFFFFFF is never spelled VALID");
    Expect(ClassifyInitEmitter(64, 64, 1, 0xFFFFFFFFu) ==
               InitEmitterState::kUninitialised,
           "a saturated budget still cannot turn the sentinel into VALID");

    // VALID: the control passed AND the uid is a real, non-sentinel value. The
    // boundary either side of the sentinel is checked so an off-by-one in the
    // comparison cannot slip through.
    Expect(ClassifyInitEmitter(1, 1, 1, 0x54000002u) == InitEmitterState::kValid,
           "a controlled non-sentinel uid is VALID");
    Expect(ClassifyInitEmitter(1, 1, 1, 0x00000000u) == InitEmitterState::kValid,
           "zero is not the sentinel, so it is not UNINITIALISED");
    Expect(ClassifyInitEmitter(1, 1, 1, 0xFFFFFFFEu) == InitEmitterState::kValid,
           "the value below the sentinel is VALID");

    // The state set is closed at exactly five spellings: a reader keys off this
    // column, and a sixth or renamed value would silently break that.
    Expect(std::strcmp(NameOf(InitEmitterState::kNotSeen), "NOT_SEEN") == 0,
           "NOT_SEEN name");
    Expect(std::strcmp(NameOf(InitEmitterState::kUnreadable), "UNREADABLE") == 0,
           "UNREADABLE name");
    Expect(std::strcmp(NameOf(InitEmitterState::kInvalid), "INVALID") == 0,
           "INVALID name");
    Expect(std::strcmp(NameOf(InitEmitterState::kUninitialised),
                       "UNINITIALISED") == 0,
           "UNINITIALISED name");
    Expect(std::strcmp(NameOf(InitEmitterState::kValid), "VALID") == 0,
           "VALID name");

    // Monotonicity: once a session has a genuine controlled uid, more captures
    // must not downgrade the verdict.
    Expect(ClassifyInitEmitter(9, 9, 9, 0x54000002u) ==
               ClassifyInitEmitter(1, 1, 1, 0x54000002u),
           "accumulating captures must not change the classified state");

    return g_failures == 0;
}

}  // namespace

bool RunStimulusOptInLayoutTests() {
    g_failures = 0;
    std::cout << "SPatch StimulusOptInLayoutTests\n";

    // TestVerdictArms and TestInitEmitterStates are pure and
    // order-independent. TestRejectionIsNotASample runs before the accumulation
    // tests because it asserts sample deltas against the counts it observes on
    // entry.
    TestVerdictArms();
    TestInitEmitterStates();
    TestLayoutConstants();
    TestRejectionIsNotASample();
    TestTypeUidGate();
    TestMonotonicAccumulation();
    TestAllTypesRoundTrip();

    if (g_failures != 0) {
        std::cout << "SPatch StimulusOptInLayoutTests FAILED ("
                  << g_failures << " assertion(s))\n";
        return false;
    }
    std::cout << "SPatch StimulusOptInLayoutTests passed\n";
    return true;
}

}  // namespace spatch::tests
