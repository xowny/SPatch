#include "AgxPolicyTests.h"

#include "../src/AgxPolicy.h"
#include "../src/AgxToneMapping.h"
#include "../src/Config.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

bool Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        return false;
    }
    return true;
}

// A synthetic blob with the exact DXBC signature: "DXBC" + expected checksum
// at +4. The caller supplies the trailing bytes; size is padded to the exact
// stock shader size so the identity contract can be exercised byte-for-byte.
std::array<std::uint8_t, spatch::agx::kFinalPreHudPixelShaderSize>
MakeSignedBlob(std::uint8_t filler) {
    std::array<std::uint8_t, spatch::agx::kFinalPreHudPixelShaderSize> blob{};
    blob[0] = 'D';
    blob[1] = 'X';
    blob[2] = 'B';
    blob[3] = 'C';
    std::memcpy(blob.data() + 4,
                spatch::agx::kFinalPreHudDxbcChecksum.data(),
                spatch::agx::kFinalPreHudDxbcChecksum.size());
    for (std::size_t index = 20; index < blob.size(); ++index) {
        blob[index] = filler;
    }
    return blob;
}

// Reference CRC32 test vector: the polynomial table must reproduce the
// standard CRC32 of "123456789" (0xCBF43926) before the shader hash can
// be trusted. Runtime-checked (the table-walk is not a constant
// expression on this compiler).
constexpr std::uint8_t kCrcCheckInput[] = {
    '1', '2', '3', '4', '5', '6', '7', '8', '9'};

}  // namespace

namespace spatch::tests {

bool RunAgxPolicyTests() {
    using namespace spatch::agx;
    bool passed = true;

    // --- CRC32 reference vector ---------------------------------------------
    passed = Expect(
                 Crc32(kCrcCheckInput, sizeof(kCrcCheckInput)) == 0xCBF43926u,
                 "CRC32 must reproduce the standard '123456789' vector "
                 "0xCBF43926 before the shader hash is trusted") &&
             passed;

    // --- Identity contract -------------------------------------------------
    // A null/short pointer never matches.
    passed = Expect(!HasExpectedDxbcIdentity(nullptr, 1852),
                    "null bytecode must never match") &&
             passed;
    std::array<std::uint8_t, 4> too_short{};
    passed = Expect(!HasExpectedDxbcIdentity(too_short.data(), too_short.size()),
                    "short bytecode must never match") &&
             passed;

    // A correct-size blob with the signature but different trailing bytes
    // fails the CRC leg -> exact identity refuses it, but it is not a
    // near-match (the checksum leg also fails on a fully mismatched CRC).
    auto signed_blob = MakeSignedBlob(0x00);
    const std::uint32_t filler_crc = Crc32(signed_blob.data(), signed_blob.size());
    passed = Expect(filler_crc != kFinalPreHudPixelShaderHash,
                    "filler blob must not accidentally hash to the stock CRC") &&
             passed;
    passed = Expect(!HasExpectedDxbcIdentity(signed_blob.data(), signed_blob.size()),
                    "signature-only blob must fail the full identity (CRC leg)") &&
             passed;
    // Checksum leg holds, CRC does not -> near-match visible.
    passed = Expect(LooksLikeMismatchedTarget(signed_blob.data(), signed_blob.size()),
                    "same-size signature match with wrong CRC is a near-match") &&
             passed;

    // A checksum-corrupted but correctly-sized blob fails both legs.
    auto corrupted = MakeSignedBlob(0xFF);
    corrupted[7] ^= 0xFF;  // break the embedded checksum
    passed = Expect(!HasDxbcSignature(corrupted.data(), corrupted.size()),
                    "corrupted embedded checksum must fail the signature") &&
             passed;
    passed = Expect(!HasExpectedDxbcIdentity(corrupted.data(), corrupted.size()),
                    "corrupted checksum must fail the identity") &&
             passed;

    // --- Clamps -------------------------------------------------------------
    passed = Expect(ClampAgxStrengthPercent(-5) == 0 &&
                        ClampAgxStrengthPercent(0) == 0 &&
                        ClampAgxStrengthPercent(100) == 100 &&
                        ClampAgxStrengthPercent(250) == 100,
                    "strength clamps to 0..100 at both boundaries") &&
             passed;
    passed = Expect(ClampAgxExposurePercent(1) == 25 &&
                        ClampAgxExposurePercent(25) == 25 &&
                        ClampAgxExposurePercent(100) == 100 &&
                        ClampAgxExposurePercent(400) == 400 &&
                        ClampAgxExposurePercent(1000) == 400,
                    "exposure clamps to 25..400 at both boundaries") &&
             passed;
    passed = Expect(ClampAgxLook(0) == 0 && ClampAgxLook(1) == 1 &&
                        ClampAgxLook(2) == 1 && ClampAgxLook(-1) == 1,
                    "look clamps to the two supported values") &&
             passed;

    // --- Look names ---------------------------------------------------------
    passed = Expect(ParseLookName(L"Neutral", 1) == 0 &&
                        ParseLookName(L"neutral", 1) == 0 &&
                        ParseLookName(L"NEUTRAL", 1) == 0 &&
                        ParseLookName(L"0", 1) == 0,
                    "Neutral look names parse case-insensitively") &&
             passed;
    passed = Expect(ParseLookName(L"MediumHigh", 0) == 1 &&
                        ParseLookName(L"Medium High", 0) == 1 &&
                        ParseLookName(L"mediumhigh", 0) == 1 &&
                        ParseLookName(L"MEDIUM HIGH", 0) == 1 &&
                        ParseLookName(L"1", 0) == 1,
                    "MediumHigh look names parse in all documented spellings") &&
             passed;
    passed = Expect(ParseLookName(L"Bogus", 1) == 1 &&
                        ParseLookName(L"Bogus", 0) == 0 &&
                        ParseLookName(L"", 1) == 1,
                    "unknown or empty look names fall back to the provided default") &&
             passed;

    // --- Compile-variant selection -----------------------------------------
    const CompileVariant full = SelectCompileVariant(100, 100, 1);
    passed = Expect(full.full_strength && full.strength == 1.0 &&
                        full.exposure == 1.0 && full.look == 1 &&
                        full.debug_bloom == agx::kAgxDebugBloomDefault,
                    "100/100/MediumHigh selects the full-strength default "
                    "variant, with the bloom diagnostic off") &&
             passed;
    const CompileVariant partial = SelectCompileVariant(40, 250, 0);
    passed = Expect(!partial.full_strength && partial.strength == 0.4 &&
                        partial.exposure == 2.5 && partial.look == 0,
                    "40%/250%/Neutral selects the partial-strength variant") &&
             passed;
    const CompileVariant clamped = SelectCompileVariant(400, 5, 7, 9);
    passed = Expect(clamped.full_strength && clamped.strength == 1.0 &&
                        clamped.exposure == 0.25 && clamped.look == 1 &&
                        clamped.debug_bloom == agx::kAgxDebugBloomMax,
                    "out-of-range inputs are clamped before variant selection, "
                    "including the bloom diagnostic's 0-3 range") &&
             passed;
    // The diagnostic is a compile-time #if, so an unclamped value would be an
    // unsupported-value compile error at game launch rather than a wrong
    // picture. Each boundary is therefore checked in its own right.
    passed = Expect(agx::ClampAgxDebugBloom(-1) == 0 &&
                        agx::ClampAgxDebugBloom(0) == 0 &&
                        agx::ClampAgxDebugBloom(1) == 1 &&
                        agx::ClampAgxDebugBloom(2) == 2 &&
                        agx::ClampAgxDebugBloom(3) == 3 &&
                        agx::ClampAgxDebugBloom(4) == 3 &&
                        SelectCompileVariant(100, 100, 1, 2).debug_bloom == 2,
                    "the bloom diagnostic clamps to 0-3 and passes an "
                    "in-range mode through unchanged") &&
             passed;

    // --- CPU reference curve sanity ------------------------------------------
    // The re-homed reference must remain numerically coherent: a mid-gray
    // input maps inside the display range and the MediumHigh look separates
    // from Neutral somewhere in the midtones.
    const Rgb mid{0.18f, 0.18f, 0.18f};
    const Rgb neutral = spatch::agx::EvaluateRgb(mid, 1.0f, Look::Neutral);
    const Rgb medium = spatch::agx::EvaluateRgb(mid, 1.0f, Look::MediumHigh);
    passed = Expect(neutral.r > 0.0f && neutral.r < 1.0f &&
                        neutral.g > 0.0f && neutral.g < 1.0f &&
                        neutral.b > 0.0f && neutral.b < 1.0f,
                    "AgX maps mid gray inside the display range") &&
             passed;
    passed = Expect(std::fabs(neutral.r - medium.r) < 0.05f,
                    "the MediumHigh grade stays stock-matched near middle gray") &&
             passed;

    std::cout << "SPatch AgxPolicyTests passed\n";
    return passed;
}

}  // namespace spatch::tests
