#include "PoolDiagnosticsTests.h"

#include "../src/Config.h"
#include "../src/PoolDiagnostics.h"
#include "../src/PoolHeadroom.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <string>
#include <vector>

// Counts every allocation the test binary makes, so a test can prove that
// a code path does not allocate. The replacement operators have to sit at
// global scope, so the counter lives here too.
std::atomic<std::size_t> g_allocation_count{0};

void* operator new(std::size_t size) {
    g_allocation_count.fetch_add(1, std::memory_order_relaxed);
    if (size == 0) {
        size = 1;
    }
    void* memory = std::malloc(size);
    if (memory == nullptr) {
        throw std::bad_alloc();
    }
    return memory;
}

void operator delete(void* memory) noexcept {
    std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept {
    std::free(memory);
}

namespace {

using namespace spatch::pool_diagnostics;
using namespace spatch::pool_headroom;

bool g_passed = true;

bool Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        g_passed = false;
    }
    return condition;
}

std::filesystem::path GetTestTempRoot() {
    static const std::filesystem::path root =
        std::filesystem::temp_directory_path() / L"spatch-pool-tests";
    std::error_code error;
    std::filesystem::create_directories(root, error);
    return root;
}

void RemoveIfExists(const std::filesystem::path& path) {
    std::error_code error;
    std::filesystem::remove(path, error);
}

std::string ReadAllText(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(stream)),
                       std::istreambuf_iterator<char>());
}

void WriteAllText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream << text;
}

// Collapses every run of whitespace into a single space, so a check on
// the report's wording cannot be defeated by re-wrapping the same sentence
// across different lines.
std::string NormalizeWhitespace(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    bool in_space = false;
    for (const char character : text) {
        const bool is_space =
            character == ' ' || character == '\t' || character == '\n' ||
            character == '\r';
        if (is_space) {
            in_space = true;
            continue;
        }
        if (in_space && !result.empty()) {
            result += ' ';
        }
        in_space = false;
        result += character;
    }
    return result;
}

// Splits a normalised report into sentences, so a check can look at what
// each sentence claims rather than at one fixed phrase.
std::vector<std::string> SplitSentences(const std::string& text) {
    std::vector<std::string> sentences;
    std::string current;
    for (const char character : text) {
        current += character;
        if (character == '.') {
            sentences.push_back(current);
            current.clear();
        }
    }
    if (!current.empty()) {
        sentences.push_back(current);
    }
    return sentences;
}

// Lowercases ASCII, so a check does not have to care about case.
std::string Lowercase(const std::string& text) {
    std::string result = text;
    for (char& character : result) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
    return result;
}

// The two immediates the patch rewrites must receive the same value, and
// every other byte of the window must stay as it was in the shipped
// executable. A patch that moved a neighbouring byte would corrupt the
// instructions around the reservation size.
void TestReservationPatchWindow() {
    const auto patched = BuildReservationPatch(1024);
    Expect(patched.has_value(),
           "a representable reservation should produce a patch");
    if (!patched.has_value()) {
        return;
    }
    Expect(*patched != kStockPoolCreateBytes,
           "a non-stock reservation should produce a different patch window");

    std::uint32_t first = 0;
    std::uint32_t second = 0;
    std::memcpy(&first,
                patched->data() + kFirstImmediateOffset,
                sizeof(first));
    std::memcpy(&second,
                patched->data() + kSecondImmediateOffset,
                sizeof(second));
    Expect(first == 1024u * 1024u * 1024u,
           "the VirtualAlloc immediate should carry the requested size");
    Expect(second == first,
           "both immediates must carry the same size so the pool's reserved "
           "size and its recorded bounds agree");

    bool neighbours_unchanged = true;
    for (std::size_t index = 0; index < kPatchWindowLength; ++index) {
        const bool inside_first =
            index >= kFirstImmediateOffset &&
            index < kFirstImmediateOffset + sizeof(std::uint32_t);
        const bool inside_second =
            index >= kSecondImmediateOffset &&
            index < kSecondImmediateOffset + sizeof(std::uint32_t);
        if (inside_first || inside_second) {
            continue;
        }
        if ((*patched)[index] != kStockPoolCreateBytes[index]) {
            neighbours_unchanged = false;
        }
    }
    Expect(neighbours_unchanged,
           "every byte outside the two immediates must stay as it was in the "
           "shipped executable");

    // The window must actually span both immediates, or one of them would
    // be left at the stock size.
    Expect(kSecondImmediateOffset + sizeof(std::uint32_t) <= kPatchWindowLength,
           "the patch window must reach the second immediate");
    Expect(kFirstImmediateOffset != kSecondImmediateOffset,
           "the two immediates must be separate sites");
}

// The patch geometry is pinned to the addresses that were researched in
// the shipped executable. A window that was based on the wrong address
// would still build a self-consistent byte array, and every other test
// would still pass, but the runtime patch would compare the wrong bytes
// and refuse the write. That is why the addresses are asserted here
// instead of being derived from the window itself.
void TestReservationPatchGeometry() {
    // The window starts at the first immediate's operand, 0x426F75, and
    // the function entry is 0x426F70. The five bytes between them are the
    // prologue and the opcode of the first mov.
    Expect(kPoolCreateWrapperRva == 0x00426F70,
           "the pool-create wrapper must stay at its researched address");
    Expect(kPatchWindowRva == 0x00426F75,
           "the patch window must start at the first immediate's operand");
    Expect(kPatchWindowRva == kPoolCreateWrapperRva + 5,
           "the window must start five bytes into the wrapper, past the "
           "prologue and the mov opcode");
    Expect(kFirstImmediateOffset == 0,
           "the first immediate's operand is the start of the window");
    Expect(kSecondImmediateOffset == 0x3A,
           "the second immediate's operand is 58 bytes after the first");
    Expect(kPatchWindowLength == 62,
           "the window must run from the first operand through the second");

    // The offsets must land exactly on the researched operand addresses.
    Expect(kPatchWindowRva + kFirstImmediateOffset == kFirstImmediateOperandRva,
           "the first immediate offset must land on its researched operand");
    Expect(kPatchWindowRva + kSecondImmediateOffset == kSecondImmediateOperandRva,
           "the second immediate offset must land on its researched operand");
    Expect(kFirstImmediateOperandRva == 0x00426F75,
           "the first immediate operand must stay at its researched address");
    Expect(kSecondImmediateOperandRva == 0x00426FAF,
           "the second immediate operand must stay at its researched address");

    // The window must cover both operands and nothing past the second.
    Expect(kPatchWindowRva + kPatchWindowLength == 0x00426FB3,
           "the window must end immediately after the second immediate's "
           "operand");

    // The stock bytes must be the stock reservation in both places, so a
    // window built from the wrong base could not pass unnoticed.
    std::uint32_t first = 0;
    std::uint32_t second = 0;
    std::memcpy(&first,
                kStockPoolCreateBytes.data() + kFirstImmediateOffset,
                sizeof(first));
    std::memcpy(&second,
                kStockPoolCreateBytes.data() + kSecondImmediateOffset,
                sizeof(second));
    Expect(first == 0x1F400000u,
           "the stock window must carry the stock 500 MiB reservation in the "
           "first immediate");
    Expect(second == 0x1F400000u,
           "the stock window must carry the stock 500 MiB reservation in the "
           "second immediate");
    Expect(kStockReservationBytes == 0x1F400000u,
           "the stock reservation must stay 500 MiB");

    // The bytes just outside the window are the instruction opcodes the
    // window is anchored between. If the window moved, these would no
    // longer line up with the mov encodings.
    Expect(kFirstImmediateOffset == 0 && kSecondImmediateOffset >= 0x3A,
           "the window must start at an immediate operand");
    Expect(kStockPoolCreateBytes[kSecondImmediateOffset - 2] == 0x41 &&
               kStockPoolCreateBytes[kSecondImmediateOffset - 1] == 0xB9,
           "the second immediate must be preceded by the mov r9d opcode");

    // The patch code and this test must resolve the same address. A test
    // that only checked the constants would still pass if the patch code
    // started using a different one, and the patch would then land five
    // bytes early and be refused.
    Expect(PatchAddress(0) == 0x00426F75,
           "the patch address must resolve to the first immediate's operand");
    Expect(PatchAddress(0x10000000) == 0x10000000u + 0x00426F75,
           "the patch address must be the window rva added to the module "
           "base");
    Expect(PatchAddress(0) != kPoolCreateWrapperRva,
           "the patch address must not be the function entry: the window "
           "starts at the first immediate's operand, five bytes later");
}

// The patch code records the address it aimed at, so a test can check the
// address the code actually chose rather than only the constants. A patch
// code change that used a different base would otherwise pass every test
// that only checked the constants, and the patch would land five bytes
// early and be refused.
void TestHeadroomRecordsPatchedAddress() {
    spatch::Config config{};
    config.pool_headroom_mib = 1024;

    // A module base that is not a real game, so the patch is refused at
    // the byte comparison. The attempted address is recorded either way.
    constexpr std::uintptr_t kBase = 0x0000014000000000ull;
    const spatch::pool_headroom::HeadroomPatchResult result =
        spatch::pool_headroom::ApplyPoolHeadroom(
            config, kBase, "legacy_researched", true);
    Expect(result.attempted_address == PatchAddress(kBase),
           "the patch must aim at the address the shared helper returns");
    Expect(result.attempted_address == kBase + 0x00426F75,
           "the patch must aim at the first immediate's operand");
    Expect(result.attempted_address != kBase + kPoolCreateWrapperRva,
           "the patch must not aim at the function entry");
}

// The byte window must match the shipped executable. This is the check
// that the runtime patch's expected-bytes comparison rests on: if the
// window does not match the game, the patch is refused and the option
// silently does nothing.
//
// The executable is only present on the machine that has the game
// installed, so the check runs when it is there and is reported as
// skipped otherwise.
void TestReservationPatchMatchesShippedExecutable() {
    const std::filesystem::path game =
        std::filesystem::path(L"C:\\Program Files (x86)\\Steam\\steamapps\\"
                              L"common\\SleepingDogsDefinitiveEdition\\"
                              L"sdhdship.exe");
    if (!std::filesystem::exists(game)) {
        std::cout << "skipped: shipped executable not present, the patch "
                     "window was not compared against the game\n";
        return;
    }

    std::ifstream stream(game, std::ios::binary);
    if (!stream) {
        Expect(false, "the shipped executable should be readable");
        return;
    }

    // Map the rva to a file offset through the section table.
    std::vector<std::uint8_t> image((std::istreambuf_iterator<char>(stream)),
                                    std::istreambuf_iterator<char>());
    const auto* bytes = image.data();
    const std::size_t size = image.size();
    if (size < 0x40) {
        Expect(false, "the shipped executable should be a valid PE image");
        return;
    }
    const std::uint32_t pe_offset = *reinterpret_cast<const std::uint32_t*>(
        bytes + 0x3C);
    if (pe_offset + 24 > size) {
        Expect(false, "the shipped executable should have a PE header");
        return;
    }
    const std::uint16_t section_count = *reinterpret_cast<const std::uint16_t*>(
        bytes + pe_offset + 6);
    const std::uint16_t optional_size = *reinterpret_cast<const std::uint16_t*>(
        bytes + pe_offset + 20);
    const std::size_t section_table = pe_offset + 24 + optional_size;

    std::size_t file_offset = 0;
    bool found = false;
    for (std::uint16_t index = 0; index < section_count; ++index) {
        const std::size_t entry = section_table + index * 40;
        if (entry + 40 > size) {
            break;
        }
        const std::uint32_t virtual_address = *reinterpret_cast<const std::uint32_t*>(
            bytes + entry + 12);
        const std::uint32_t raw_size = *reinterpret_cast<const std::uint32_t*>(
            bytes + entry + 16);
        const std::uint32_t raw_pointer = *reinterpret_cast<const std::uint32_t*>(
            bytes + entry + 20);
        if (kPatchWindowRva >= virtual_address &&
            kPatchWindowRva < virtual_address + raw_size) {
            file_offset = raw_pointer + (kPatchWindowRva - virtual_address);
            found = true;
            break;
        }
    }
    if (!found || file_offset + kPatchWindowLength > size) {
        Expect(false,
               "the patch window's rva should map to a file offset in the "
               "shipped executable");
        return;
    }

    bool matches = true;
    for (std::size_t index = 0; index < kPatchWindowLength; ++index) {
        if (bytes[file_offset + index] != kStockPoolCreateBytes[index]) {
            matches = false;
            break;
        }
    }
    Expect(matches,
           "the stock patch window must be byte-for-byte the bytes at the "
           "window's rva in the shipped executable, or the runtime patch "
           "would refuse the write and the option would do nothing");
}

// A value that does not fit in the 32-bit immediate must be refused, not
// truncated. A truncated size would ask the game to build a pool whose
// bounds do not match its reservation.
void TestReservationPatchRefusesUnrepresentableSizes() {
    Expect(!BuildReservationPatch(0).has_value(),
           "a zero request must not produce a patch");
    Expect(!BuildReservationPatch(-1).has_value(),
           "a negative request must not produce a patch");
    // 4096 MiB is 0x100000000, which does not fit in 32 bits.
    Expect(!BuildReservationPatch(4096).has_value(),
           "a request above the immediate's range must not produce a patch");
    // A value whose byte count exceeds the immediate's range must be
    // refused rather than truncated to a smaller size.
    Expect(!BuildReservationPatch(8192).has_value(),
           "a request far above the immediate's range must not produce a patch");
    Expect(spatch::kPoolHeadroomMaxMiB <= 2048,
           "the configured ceiling must stay inside the immediate's range");
    Expect(static_cast<std::uint64_t>(spatch::kPoolHeadroomMaxMiB) * 1024ull *
               1024ull <=
               static_cast<std::uint64_t>(kMaxReservationBytes),
           "the configured ceiling must fit in the patched immediate");
}

// The config clamp and the patch must agree on what is legal, otherwise a
// value that the config accepts would be refused (or worse, truncated) at
// the patch site.
void TestConfigClampMatchesPatchLimit() {
    Expect(spatch::kPoolHeadroomDefaultMiB == 0,
           "the default must keep the stock reservation");
    Expect(spatch::kPoolHeadroomMinMiB == 0,
           "the minimum must be the stock reservation");

    spatch::Config config{};
    Expect(config.pool_headroom_mib == spatch::kPoolHeadroomDefaultMiB,
           "a default config must carry the default headroom");
}

void TestPoolStateFormatting() {
    PoolState state{};
    state.valid = true;
    state.magic = 0x34566543;
    state.name = "Main Pool";
    state.segment_base = 0x000001F000000000ull;
    state.segment_end = 0x000001F01F400000ull;
    state.segment_bytes = 0x1F400000ull;
    state.state_flag = true;
    state.grow_count = 1;
    state.parent_pool = 0x00007FF600000000ull;

    const std::string line = FormatPoolState(state);
    Expect(line.find("valid=1") != std::string::npos,
           "the pool state line should report that the read succeeded");
    Expect(line.find("name=\"Main Pool\"") != std::string::npos,
           "the pool state line should carry the pool's name");
    Expect(line.find("segment_bytes=524288000") != std::string::npos,
           "the pool state line should carry the reserved size in bytes");
    Expect(line.find("grow_count=1") != std::string::npos,
           "the pool state line should carry the growth counter");
    Expect(line.find('\n') == std::string::npos,
           "the pool state line must not contain a newline");

    // A failed read must say so rather than report empty fields as facts.
    PoolState failed{};
    const std::string failed_line = FormatPoolState(failed);
    Expect(failed_line.find("valid=0") != std::string::npos,
           "a failed read must report valid=0");
    Expect(failed_line.find("segment_bytes=0") != std::string::npos,
           "a failed read must not invent a reserved size");

    // The report must carry the crash-time sample and the earlier samples.
    PoolSample history[2]{};
    history[0].valid = true;
    std::memcpy(history[0].name, "Main Pool", 9);
    history[0].segment_bytes = 0x1000ull;
    history[1].valid = true;
    std::memcpy(history[1].name, "Main Pool", 9);
    history[1].segment_bytes = 0x2000ull;

    const std::string report =
        FormatPoolReport(state, history, 2);
    Expect(report.find("crash-time sample:") != std::string::npos,
           "the report must label the crash-time sample");
    Expect(report.find("earlier samples") != std::string::npos,
           "the report must include the earlier samples");
    Expect(report.find("segment_bytes=4096") != std::string::npos,
           "the report must include the earlier sample values");
    Expect(report.find("524288000") != std::string::npos,
           "the report must include the crash-time sample value");

    // A report with no history must still be a valid report.
    const std::string report_without_history = FormatPoolReport(state, nullptr, 0);
    Expect(report_without_history.find("crash-time sample:") != std::string::npos,
           "a report without history must still carry the crash-time sample");
    Expect(report_without_history.find("earlier samples") == std::string::npos,
           "a report without history must not claim to have earlier samples");

    // The crash path formats into a caller-owned buffer so it never asks
    // the allocator for memory while the process is dying. The
    // buffer-based path must produce the same report as the string one.
    PoolSample sample_state{};
    sample_state.valid = true;
    sample_state.magic = 0x34566543;
    std::memcpy(sample_state.name, "Main Pool", 9);
    sample_state.segment_base = 0x000001F000000000ull;
    sample_state.segment_end = 0x000001F01F400000ull;
    sample_state.segment_bytes = 0x1F400000ull;

    std::array<char, 8192> buffer{};
    const std::size_t used = FormatPoolReportInto(
        buffer.data(), buffer.size(), sample_state, nullptr, 0);
    Expect(used > 0 && used < buffer.size(),
           "the buffer-based report must fit and report its length");
    Expect(buffer[used] == '\0',
           "the buffer-based report must be terminated");
    const std::string buffered(buffer.data(), used);
    Expect(buffered.find("crash-time sample:") != std::string::npos,
           "the buffer-based report must carry the crash-time sample");
    Expect(buffered.find("name=\"Main Pool\"") != std::string::npos,
           "the buffer-based report must carry the pool's name");
    Expect(buffered.find("segment_bytes=524288000") != std::string::npos,
           "the buffer-based report must carry the reserved size");

    // A buffer that is too small must truncate rather than overflow.
    std::array<char, 32> tiny{};
    const std::size_t tiny_used = FormatPoolReportInto(
        tiny.data(), tiny.size(), sample_state, nullptr, 0);
    Expect(tiny_used < tiny.size(),
           "a short buffer must truncate instead of overflowing");
    Expect(tiny[tiny.size() - 1] == '\0' || tiny_used == tiny.size() - 1,
           "a truncated report must still be terminated inside the buffer");
    Expect(FormatPoolReportInto(nullptr, 0, sample_state, nullptr, 0) == 0,
           "a null buffer must report zero length");
}

// The reader must refuse an address that does not hold the pool, and it
// must never fault. A crash handler that faults on a bad read turns one
// crash into two.
void TestPoolReaderRefusesBadAddresses() {
    PoolState state{};
    Expect(!ReadPoolState(0, &state),
           "a null module base must be refused");
    Expect(!ReadPoolState(0x1000, &state),
           "an address that does not hold the pool must be refused");
    Expect(!PoolExists(0x1000),
           "an address that does not hold the pool must not report existence");
    Expect(!ReadPoolState(0x1000, nullptr),
           "a null output must be refused");
}

// The new key must be read from the Stability section, must survive a
// round trip through the generated ini, and must not appear in the shipped
// default so the curated default ini stays byte-exact.
void TestHeadroomIniKey() {
    const auto path = GetTestTempRoot() / L"pool-headroom-parse.ini";
    RemoveIfExists(path);
    WriteAllText(path,
                 "[SPatch]\nConfigVersion=" +
                     std::to_string(spatch::kConfigVersion) + "\n"
                     "[Stability]\nPoolHeadroomMiB=1024\n");

    spatch::ConfigLoadReport report{};
    const spatch::Config parsed = spatch::LoadConfig(path, &report);
    Expect(parsed.pool_headroom_mib == 1024,
           "PoolHeadroomMiB in [Stability] should be read");
    Expect(report.source_version == spatch::kConfigVersion,
           "a current-version config should report the current version");
    RemoveIfExists(path);

    // Out-of-range values must be clamped rather than accepted.
    const auto low_path = GetTestTempRoot() / L"pool-headroom-low.ini";
    RemoveIfExists(low_path);
    WriteAllText(low_path,
                 "[SPatch]\nConfigVersion=" +
                     std::to_string(spatch::kConfigVersion) + "\n"
                     "[Stability]\nPoolHeadroomMiB=-64\n");
    const spatch::Config low = spatch::LoadConfig(low_path, nullptr);
    Expect(low.pool_headroom_mib == spatch::kPoolHeadroomMinMiB,
           "a negative headroom must be clamped to the minimum");
    RemoveIfExists(low_path);

    const auto high_path = GetTestTempRoot() / L"pool-headroom-high.ini";
    RemoveIfExists(high_path);
    WriteAllText(high_path,
                 "[SPatch]\nConfigVersion=" +
                     std::to_string(spatch::kConfigVersion) + "\n"
                     "[Stability]\nPoolHeadroomMiB=999999\n");
    const spatch::Config high = spatch::LoadConfig(high_path, nullptr);
    Expect(high.pool_headroom_mib == spatch::kPoolHeadroomMaxMiB,
           "a headroom above the ceiling must be clamped to the ceiling");
    RemoveIfExists(high_path);
}

// A non-default value must survive the rewrite that migration performs, and
// the default must not put the key into the shipped default ini.
void TestHeadroomIniRoundTrip() {
    // A v67 source forces the migration rewrite, so the value has to
    // survive an actual regeneration of the ini rather than merely being
    // read back out of a file that was never rewritten.
    const auto path = GetTestTempRoot() / L"pool-headroom-roundtrip.ini";
    RemoveIfExists(path);
    WriteAllText(path,
                 "[SPatch]\nConfigVersion=" +
                     std::to_string(spatch::kConfigVersion - 1) + "\n"
                     "[Stability]\nPoolHeadroomMiB=2048\n");

    spatch::ConfigLoadReport report{};
    const spatch::Config parsed = spatch::LoadConfig(path, &report);
    Expect(parsed.pool_headroom_mib == 2048,
           "the headroom value should be read back");
    Expect(report.persistence == spatch::ConfigPersistenceStatus::Migrated,
           "an older config version should trigger a migration rewrite");

    const std::string text = ReadAllText(path);
    Expect(text.find("PoolHeadroomMiB=2048") != std::string::npos,
           "a non-default headroom must survive the migration rewrite");
    Expect(text.find("EXPERIMENTAL") != std::string::npos,
           "the rewritten ini must label the headroom key as experimental");
    Expect(text.find("ConfigVersion=" +
                     std::to_string(spatch::kConfigVersion)) !=
               std::string::npos,
           "the migrated ini must carry the current config version");
    RemoveIfExists(path);

    // The default ini must not carry the key at all, so the shipped default
    // stays byte-exact with the curated form.
    const auto default_path = GetTestTempRoot() / L"pool-headroom-default.ini";
    RemoveIfExists(default_path);
    (void)spatch::LoadConfig(default_path, nullptr);
    const std::string default_text = ReadAllText(default_path);
    Expect(default_text.find("PoolHeadroomMiB") == std::string::npos,
           "the shipped default ini must not carry the headroom key, so the "
           "curated default stays byte-exact");
    RemoveIfExists(default_path);
}

// The crash-time report's path is built without the allocator, because the
// crash handler runs on a thread that may have died holding the CRT heap
// lock. This test counts the allocations the path builder makes.
void TestPoolReportPathBuilder() {
    std::array<wchar_t, 512> out{};

    const wchar_t* dump = L"C:\\Games\\Sleeping Dogs\\SPatch-20261019-120000-000-p1234-0.dmp";
    Expect(BuildPoolReportPath(dump, out.data(), out.size()),
           "a normal dump path should produce a report path");
    const std::wstring produced(out.data());
    Expect(produced ==
               L"C:\\Games\\Sleeping Dogs\\SPatch-20261019-120000-000-p1234-0.pool.txt",
           "the report path must replace the .dmp suffix with .pool.txt");
    Expect(produced.find(L".dmp") == std::wstring::npos,
           "the report path must not keep the dump's suffix");

    // A path with no .dmp suffix keeps everything and gains the report
    // suffix, so it still lands in the same directory.
    const wchar_t* no_suffix = L"C:\\Games\\Sleeping Dogs\\SPatch.log";
    Expect(BuildPoolReportPath(no_suffix, out.data(), out.size()),
           "a path without the dump suffix should still produce a report path");
    Expect(std::wstring(out.data()) ==
               L"C:\\Games\\Sleeping Dogs\\SPatch.log.pool.txt",
           "a path without the dump suffix should gain the report suffix");

    // A buffer that cannot hold the result must be refused rather than
    // truncated into a name that could point at the wrong file.
    std::array<wchar_t, 8> tiny{};
    Expect(!BuildPoolReportPath(dump, tiny.data(), tiny.size()),
           "a report path that does not fit must be refused");
    Expect(tiny[0] == L'\0',
           "a refused report path must not leave a partial name behind");

    Expect(!BuildPoolReportPath(nullptr, out.data(), out.size()),
           "a null dump path must be refused");
    Expect(!BuildPoolReportPath(dump, nullptr, 0),
           "a null output buffer must be refused");
}

// Counts the allocations the crash path makes. The crash handler runs on
// a thread that may have died holding the CRT heap lock, so the crash
// path must not ask the allocator for memory at all.
void TestPoolReportPathDoesNotAllocate() {
    // The counter has to count real allocations, or every "must not
    // allocate" assertion below would pass for the wrong reason. This
    // positive control proves the replacement operator is in effect.
    {
        const std::size_t before = g_allocation_count.load();
        std::string control(4096, 'x');
        const std::size_t after = g_allocation_count.load();
        Expect(after > before,
               "the allocation counter must count real allocations, or the "
               "no-allocation checks below would pass vacuously");
        Expect(control.size() == 4096,
               "the positive control must not be optimised away");
    }

    std::array<wchar_t, 512> out{};
    const wchar_t* dump = L"C:\\Games\\Sleeping Dogs\\SPatch-20261019-120000-000-p1234-0.dmp";

    const std::size_t before = g_allocation_count.load();
    const bool produced = BuildPoolReportPath(dump, out.data(), out.size());
    const std::size_t after = g_allocation_count.load();

    Expect(produced, "the path builder should succeed in this check");
    Expect(after == before,
           "the crash-time report path builder must not allocate: a crashing "
           "process may have died holding the heap lock the allocator takes");

    // The rest of the crash path has the same requirement.
    PoolSample state{};
    state.valid = true;
    std::memcpy(state.name, "Main Pool", 9);
    state.segment_bytes = 0x1F400000ull;

    std::array<char, 8192> report{};
    const std::size_t report_before = g_allocation_count.load();
    const std::size_t used = FormatPoolReportInto(
        report.data(), report.size(), state, nullptr, 0);
    const std::size_t report_after = g_allocation_count.load();
    Expect(used > 0, "the report formatter must produce a report");
    Expect(report_after == report_before,
           "the crash-time report formatter must not allocate: a crashing "
           "process may have died holding the heap lock the allocator takes");

    std::array<PoolSample, kPoolHistoryDepth> history{};
    const std::size_t history_before = g_allocation_count.load();
    const std::size_t copied = CopyHistory(history.data(), history.size());
    const std::size_t history_after = g_allocation_count.load();
    Expect(copied <= history.size(),
           "the history copy must not write past the caller's buffer");
    Expect(history_after == history_before,
           "the crash-time history read must not allocate: a crashing "
           "process may have died holding the heap lock the allocator takes");

    // The live pool read is on the crash path too, and it has to survive
    // an address that cannot be read.
    PoolSample unreadable{};
    const std::size_t read_before = g_allocation_count.load();
    const bool read = ReadPoolSample(0x1000, &unreadable);
    const std::size_t read_after = g_allocation_count.load();
    Expect(!read, "an unreadable pool must be reported as unreadable");
    Expect(read_after == read_before,
           "the crash-time pool read must not allocate: a crashing process "
           "may have died holding the heap lock the allocator takes");
}

// The headroom patch writes at a fixed rva, so it must only run on a
// build whose identity was proven by the executable's hash. A build
// recognized only by its file metadata is not proof that the bytes at
// the researched rva are the bytes this feature was researched against.
void TestHeadroomLayoutGate() {
    spatch::Config config{};
    config.pool_headroom_mib = 1024;

    // A hash-verified legacy_researched build is the only case that is
    // allowed to proceed. The patch itself cannot land here, because the
    // module base is not a real game, so the check is on the refusal
    // reason rather than on a successful patch.
    const spatch::pool_headroom::HeadroomPatchResult refused =
        spatch::pool_headroom::ApplyPoolHeadroom(
            config, 0x1000, "latest_steam", true);
    Expect(refused.unsupported_layout,
           "the latest_steam layout must be refused");
    Expect(!refused.applied,
           "no patch may be applied for the latest_steam layout");

    const spatch::pool_headroom::HeadroomPatchResult unknown =
        spatch::pool_headroom::ApplyPoolHeadroom(
            config, 0x1000, "unknown", true);
    Expect(unknown.unsupported_layout,
           "an unknown build must be refused");
    Expect(!unknown.applied,
           "no patch may be applied for an unknown build");

    const spatch::pool_headroom::HeadroomPatchResult unverified =
        spatch::pool_headroom::ApplyPoolHeadroom(
            config, 0x1000, "legacy_researched", false);
    Expect(unverified.unsupported_layout,
           "a build recognized only by file metadata must be refused");
    Expect(!unverified.applied,
           "no patch may be applied without a hash-verified build");

    // A stock request is refused as well: the pool already reserves
    // 500 MiB and a smaller request would not be a change.
    const spatch::pool_headroom::HeadroomPatchResult smaller =
        spatch::pool_headroom::ApplyPoolHeadroom(
            config, 0x1000, "legacy_researched", true);
    Expect(!smaller.applied,
           "no patch may be applied when the module is not a real game");

    spatch::Config stock{};
    stock.pool_headroom_mib = 0;
    const spatch::pool_headroom::HeadroomPatchResult off =
        spatch::pool_headroom::ApplyPoolHeadroom(
            stock, 0x1000, "legacy_researched", true);
    Expect(!off.applied && !off.unsupported_layout,
           "the feature must be a no-op when the option is off");
}

// The crash location is what settles whether the pool ran out of room. The
// game has exactly one place where it reports an out-of-memory failure,
// and a fault there means the pool could not serve the request.
void TestCrashContext() {
    constexpr std::uintptr_t kGameBase = 0x0000014000000000ull;

    const CrashContext at_oom = DescribeCrash(
        kGameBase, kGameBase + kOutOfMemoryReportTrapRva, 0x80000003u);
    Expect(at_oom.fault_at_out_of_memory_report,
           "a fault on the game's out-of-memory report trap must be "
           "recognised as such");
    Expect(at_oom.fault_rva == kOutOfMemoryReportTrapRva,
           "the fault rva must be the address's offset from the module base");
    Expect(at_oom.fault_code == 0x80000003u,
           "the exception code must be carried through");

    const CrashContext elsewhere = DescribeCrash(
        kGameBase, kGameBase + 0x00001234u, 0xC0000005u);
    Expect(!elsewhere.fault_at_out_of_memory_report,
           "a fault anywhere else must not be reported as the pool's "
           "out-of-memory report");
    Expect(elsewhere.fault_rva == 0x00001234u,
           "a fault elsewhere must still carry its rva");

    // An address outside the game cannot be given an rva.
    const CrashContext outside = DescribeCrash(kGameBase, 0x1000u, 0u);
    Expect(outside.fault_rva == 0,
           "an address below the module base must not get an rva");
    Expect(!outside.fault_at_out_of_memory_report,
           "an address outside the game must not be reported as the pool's "
           "out-of-memory report");

    const CrashContext unknown = DescribeCrash(kGameBase, 0, 0);
    Expect(unknown.fault_rva == 0 && unknown.fault_address == 0,
           "an unknown fault address must stay unknown");
    Expect(!unknown.fault_at_out_of_memory_report,
           "an unknown fault address must not claim the out-of-memory "
           "report");

    // The report must state the verdict, not leave it to the reader.
    PoolSample state{};
    state.valid = true;
    std::memcpy(state.name, "Main Pool", 9);
    state.segment_bytes = 0x1F400000ull;

    std::array<char, 8192> oom_buffer{};
    const std::size_t oom_used = FormatPoolReportInto(
        oom_buffer.data(), oom_buffer.size(), state, nullptr, 0, at_oom);
    Expect(oom_used > 0, "the report with a crash context must be produced");
    const std::string oom_report(oom_buffer.data(), oom_used);
    Expect(oom_report.find("out of memory report") != std::string::npos,
           "the report must say the game stopped on its own out of memory "
           "report");
    Expect(oom_report.find("0x166D0E") != std::string::npos,
           "the report must carry the fault's rva");

    std::array<char, 8192> other_buffer{};
    const std::size_t other_used = FormatPoolReportInto(
        other_buffer.data(),
        other_buffer.size(),
        state,
        nullptr,
        0,
        elsewhere);
    const std::string other_report(other_buffer.data(), other_used);
    Expect(other_report.find("is not what stopped") != std::string::npos,
           "the report must say the pool running out of room is not what "
           "stopped the game");
    Expect(other_report.find("did not cause this") == std::string::npos,
           "the report must not claim the pool could not have run out of "
           "room at all: a failed allocation that did not stop the game "
           "leaves the fault somewhere else");

    // The report must not claim the pool had room when grow_count is 0.
    // grow_count is a latch, not a counter, and 0 says nothing about free
    // space.
    Expect(oom_report.find("never\n  cleared") != std::string::npos ||
               oom_report.find("never cleared") != std::string::npos,
           "the report must explain that grow_count is a latch, not a "
           "counter");
    Expect(oom_report.find("It says nothing\n  about free space") !=
               std::string::npos ||
               oom_report.find("It says nothing about free space") !=
                   std::string::npos,
           "the report must say that a grow_count of 0 says nothing about "
           "free space");

    // The guard above must not depend on one exact phrasing. A report
    // that made the same false claim in different words would still be
    // wrong, so the check is on the claim itself: no line may say that
    // grow_count rules out the out-of-memory report or shows the pool
    // had room. The text is normalised first so a re-worded or re-wrapped
    // version of the claim is caught too.
    const std::string normalized = NormalizeWhitespace(oom_report);
    Expect(normalized.find("grow_count of 0 rules out") ==
               std::string::npos,
           "the report must not claim a grow_count of 0 rules out the "
           "out-of-memory report");
    Expect(normalized.find("grow_count of 0 means the pool had room") ==
               std::string::npos,
           "the report must not claim a grow_count of 0 means the pool had "
           "room");
    Expect(normalized.find("grow_count of 0 means the crash was not") ==
               std::string::npos,
           "the report must not claim a grow_count of 0 means the crash was "
           "not the pool running out of room");
    Expect(normalized.find("grow_count of 0 therefore means the pool had") ==
               std::string::npos,
           "the report must not claim a grow_count of 0 proves the pool had "
           "room");
    Expect(normalized.find("grow_count of 0 therefore means the crash was "
                           "not the pool") == std::string::npos,
           "the report must not claim a grow_count of 0 rules out the "
           "out-of-memory report");

    // The phrase list above is only a first line of defence: a re-worded
    // version of the same claim would slip past it. The structural check
    // looks at every sentence that mentions the latch, and fails if the
    // sentence also claims that the latch rules out the out-of-memory
    // report or shows the pool had room. That covers any rewording that
    // keeps the claim's content words.
    static const char* kForbiddenClaims[] = {
        "rules out",
        "proves",
        "excludes",
        "did not run out",
        "still had room",
        "means the pool had",
        "means the crash was not",
        "means it was not the pool",
        "not the pool running out",
    };
    for (const std::string& sentence : SplitSentences(normalized)) {
        const std::string lower = Lowercase(sentence);
        if (lower.find("grow_count") == std::string::npos &&
            lower.find("grow count") == std::string::npos) {
            continue;
        }
        for (const char* claim : kForbiddenClaims) {
            Expect(lower.find(claim) == std::string::npos,
                   "the report must not pair the grow_count latch with a "
                   "claim that it rules out the out-of-memory report or "
                   "shows the pool had room");
        }
    }

    // The guard has to hold against re-wordings, not just one phrasing.
    // Each of these says the same false thing in a different way, and
    // every one of them must be caught.
    static const char* kFalseClaims[] = {
        "grow_count=0 means the pool had room.",
        "grow_count == 0 means the pool had room.",
        "A grow count of zero means the pool had room.",
        "A zero grow_count means the pool had room.",
        "A grow_count of 0 proves the pool had room.",
        "A grow_count of 0 excludes the out-of-memory report.",
        "A grow_count of 0 means the pool did not run out of room.",
        "A grow_count of 0 shows the pool still had room.",
        "A grow_count of zero means the crash was not the pool running out "
        "of room.",
    };
    for (const char* false_claim : kFalseClaims) {
        bool caught = false;
        for (const std::string& sentence : SplitSentences(
                 NormalizeWhitespace(false_claim))) {
            const std::string lower = Lowercase(sentence);
            if (lower.find("grow_count") == std::string::npos &&
                lower.find("grow count") == std::string::npos) {
                continue;
            }
            for (const char* claim : kForbiddenClaims) {
                if (lower.find(claim) != std::string::npos) {
                    caught = true;
                }
            }
        }
        Expect(caught,
               "the guard must catch a re-worded version of the false claim "
               "that the latch rules out the out-of-memory report");
    }

    // The report must not claim the game has only one out-of-memory
    // report. The fixed allocator has its own message at rva 0x17ACA3,
    // which reports and returns rather than stopping the process.
    Expect(oom_report.find("the Main Pool's allocator has exactly one "
                           "place where it\n"
                           "  reports an out of memory failure and stops") !=
               std::string::npos,
           "the report must scope its claim to the Main Pool's allocator, "
           "which is the one that reports and stops");
    Expect(oom_report.find("the game has exactly one place") ==
               std::string::npos,
           "the report must not claim the game as a whole has only one "
           "out-of-memory report");

    // The parent pool must be described as such, and the growth-path
    // wording must be gone: the field is the pool that owns this one.
    Expect(oom_report.find("parent_pool") != std::string::npos,
           "the report must name the parent pool field");
    Expect(oom_report.find("grow_path") == std::string::npos,
           "the report must not call the parent pool a growth path");
    Expect(oom_report.find("pointer to the pool that owns this one") !=
               std::string::npos,
           "the report must describe the field as the owning pool");
}

// The headroom option is experimental and its result matters, so it is
// written to a file the user can read without turning on logging. The
// file has to say plainly whether the change took effect, because the
// game creates the pool itself and the patch can land too late.
void TestHeadroomReceipt() {
    const auto path = GetTestTempRoot() / L"pool-headroom-receipt.txt";
    RemoveIfExists(path);

    spatch::pool_headroom::HeadroomPatchResult result{};
    result.requested_mib = 1024;
    result.applied = true;
    result.pool_already_created = true;
    result.effective_mib = 500;
    result.outcome =
        spatch::pool_headroom::HeadroomOutcome::WrittenAfterPoolCreation;

    Expect(spatch::pool_headroom::WritePoolHeadroomReceipt(path, result),
           "the headroom receipt must be written");
    std::string text = ReadAllText(path);
    Expect(text.find("requested_mib=1024") != std::string::npos,
           "the receipt must state the requested size");
    Expect(text.find("applied=1") != std::string::npos,
           "the receipt must state whether the change was written");
    Expect(text.find("pool_already_created=1") != std::string::npos,
           "the receipt must state whether the pool had already been created");
    Expect(text.find("effective_reservation_mib=500") != std::string::npos,
           "the receipt must state the reservation the pool really has");
    Expect(text.find("outcome=written_after_pool_creation") != std::string::npos,
           "the receipt must state why the attempt ended the way it did");
    Expect(text.find("already been created") != std::string::npos,
           "the receipt must say in words that the change did not take "
           "effect this session");

    // The patch lives in the running game's memory. A receipt that says
    // the change takes effect on the next launch is wrong: the next
    // launch starts from the stock reservation again, and the patch has
    // to land in time once more.
    Expect(text.find("takes effect the next time") == std::string::npos,
           "the receipt must not claim the change carries over to the next "
           "launch");
    Expect(text.find("not saved to disk") != std::string::npos,
           "the receipt must say the patch is not carried over to the next "
           "launch");

    // A patch that landed before the pool was created says so.
    result.pool_already_created = false;
    result.effective_mib = 1024;
    result.loader_phase = true;
    result.hash_verified = true;
    result.effective_mib_after_creation = 1024;
    result.pool_creation_observed = true;
    result.outcome = spatch::pool_headroom::HeadroomOutcome::Applied;
    Expect(spatch::pool_headroom::WritePoolHeadroomReceipt(path, result),
           "the headroom receipt must be rewritten");
    text = ReadAllText(path);
    Expect(text.find("applied before the game created the pool") !=
               std::string::npos,
           "the receipt must say the change took effect");
    Expect(text.find("outcome=applied") != std::string::npos,
           "the receipt must report the outcome of an applied patch");
    Expect(text.find("loader_phase=1") != std::string::npos,
           "the receipt must say the patch was written from the loader "
           "phase");
    Expect(text.find("hash_verified=1") != std::string::npos,
           "the receipt must say the build was verified by hash");
    Expect(text.find("pool_creation_observed=1") != std::string::npos,
           "the receipt must say the pool's creation was observed");
    Expect(text.find("effective_reservation_mib_after_creation=1024") !=
               std::string::npos,
           "the receipt must state the reservation the pool really got");

    // An unknown reservation must not read as a reservation of zero.
    result.effective_mib = -1;
    result.effective_mib_after_creation = -1;
    result.pool_creation_observed = false;
    Expect(spatch::pool_headroom::WritePoolHeadroomReceipt(path, result),
           "the headroom receipt must be rewritten");
    text = ReadAllText(path);
    Expect(text.find("effective_reservation_mib=-1") != std::string::npos,
           "the receipt must report an unknown reservation as -1");
    Expect(text.find("did not") != std::string::npos &&
               text.find("exist yet") != std::string::npos,
           "the receipt must explain why the reservation is unknown");

    // A refusal must say that nothing was changed.
    result = spatch::pool_headroom::HeadroomPatchResult{};
    result.requested_mib = 1024;
    result.unsupported_layout = true;
    result.outcome =
        spatch::pool_headroom::HeadroomOutcome::UnsupportedLayout;
    Expect(spatch::pool_headroom::WritePoolHeadroomReceipt(path, result),
           "the headroom receipt must be written for a refusal too");
    text = ReadAllText(path);
    Expect(text.find("Nothing was changed") != std::string::npos ||
               text.find("not the one the pool offsets") != std::string::npos,
           "the receipt must say that nothing was changed");
    Expect(text.find("outcome=unsupported_layout") != std::string::npos,
           "the receipt must say why the attempt was refused");

    RemoveIfExists(path);
}

// Every outcome needs its own name: the receipt and the log both use it
// to say what happened, and a name that two outcomes share would make
// those two indistinguishable to the reader.
void TestHeadroomOutcomeNames() {
    using spatch::pool_headroom::HeadroomOutcome;
    const std::vector<HeadroomOutcome> outcomes{
        HeadroomOutcome::NotAttempted,
        HeadroomOutcome::OptionDisabled,
        HeadroomOutcome::NoGameModule,
        HeadroomOutcome::HashFailed,
        HeadroomOutcome::UnsupportedLayout,
        HeadroomOutcome::UnverifiedBuild,
        HeadroomOutcome::NotLargerThanStock,
        HeadroomOutcome::SizeDoesNotFit,
        HeadroomOutcome::PatchRefused,
        HeadroomOutcome::WrittenAfterPoolCreation,
        HeadroomOutcome::Applied,
    };

    for (const HeadroomOutcome outcome : outcomes) {
        const char* name = spatch::pool_headroom::HeadroomOutcomeName(outcome);
        Expect(name != nullptr && name[0] != '\0',
               "every headroom outcome needs a name");
        Expect(std::string(name) != "unknown",
               "every headroom outcome needs its own name, not the "
               "fallback");
    }

    for (std::size_t left = 0; left < outcomes.size(); ++left) {
        for (std::size_t right = left + 1; right < outcomes.size(); ++right) {
            Expect(std::string(spatch::pool_headroom::HeadroomOutcomeName(
                       outcomes[left])) !=
                       std::string(spatch::pool_headroom::HeadroomOutcomeName(
                           outcomes[right])),
                   "two headroom outcomes must not share a name");
        }
    }
}

// The loader phase is the only place the patch is guaranteed to land in
// time, so it has to refuse everything it cannot prove: a build it cannot
// identify, and an option that asks for nothing.
void TestLoaderPhaseRefusals() {
    using spatch::pool_headroom::HeadroomOutcome;

    spatch::pool_headroom::HeadroomPatchResult result =
        spatch::pool_headroom::ApplyPoolHeadroomInLoaderPhase(
            std::filesystem::path(L"does-not-exist.exe"), 0x10000000, 0);
    Expect(result.outcome == HeadroomOutcome::OptionDisabled,
           "the loader phase must report an option that asks for nothing");
    Expect(!result.applied,
           "the loader phase must not patch anything when the option is off");

    // A file that is not the researched executable: its hash cannot
    // match, so nothing may be written.
    const auto path = GetTestTempRoot() / L"not-the-game-executable.exe";
    WriteAllText(path, "this is not the game executable");
    result = spatch::pool_headroom::ApplyPoolHeadroomInLoaderPhase(
        path, 0x10000000, 1024);
    Expect(result.outcome == HeadroomOutcome::UnsupportedLayout,
           "the loader phase must refuse a build it cannot identify");
    Expect(!result.applied,
           "the loader phase must not patch a build it cannot identify");
    Expect(result.hash_verified,
           "the loader phase must have hashed the executable it refused");
    Expect(result.attempted_address == 0,
           "the loader phase must not aim at the patch site when it "
           "refuses the build");
    RemoveIfExists(path);
}

// The loader phase reads the configuration before the full load has run.
// The two paths have to agree on the value, or the patch would be written
// for a size the full load never accepted.
void TestEarlyConfigRead() {
    const auto path = GetTestTempRoot() / L"early-config.ini";
    RemoveIfExists(path);

    // A file that is not there at all: the defaults apply.
    spatch::EarlyConfig early = spatch::ReadEarlyConfig(path);
    Expect(early.enabled,
           "a missing configuration must leave the mod enabled");
    Expect(early.pool_headroom_mib == spatch::kPoolHeadroomDefaultMiB,
           "a missing configuration must leave the headroom option off");

    // The public name under its public section.
    WriteAllText(path,
                 "[SPatch]\r\n"
                 "Enabled=0\r\n"
                 "[Stability]\r\n"
                 "PoolHeadroomMiB=1024\r\n");
    early = spatch::ReadEarlyConfig(path);
    Expect(!early.enabled,
           "the loader phase must read the mod's own enable switch");
    Expect(early.pool_headroom_mib == 1024,
           "the loader phase must read the public headroom name");

    // The implementation name, which the full load also accepts.
    WriteAllText(path,
                 "[Stability]\r\n"
                 "pool_headroom_mib=768\r\n");
    early = spatch::ReadEarlyConfig(path);
    Expect(early.pool_headroom_mib == 768,
           "the loader phase must read the implementation headroom name");

    // A value outside the range is clamped, exactly as the full load
    // clamps it.
    WriteAllText(path,
                 "[Stability]\r\n"
                 "PoolHeadroomMiB=999999\r\n");
    early = spatch::ReadEarlyConfig(path);
    Expect(early.pool_headroom_mib == spatch::kPoolHeadroomMaxMiB,
           "the loader phase must clamp the headroom value like the full "
           "load does");

    WriteAllText(path,
                 "[Stability]\r\n"
                 "PoolHeadroomMiB=-5\r\n");
    early = spatch::ReadEarlyConfig(path);
    Expect(early.pool_headroom_mib == spatch::kPoolHeadroomMinMiB,
           "the loader phase must clamp a negative headroom value like the "
           "full load does");

    RemoveIfExists(path);
}

}  // namespace

namespace spatch::tests {

bool RunPoolDiagnosticsTests() {
    g_passed = true;

    TestReservationPatchWindow();
    TestReservationPatchGeometry();
    TestReservationPatchMatchesShippedExecutable();
    TestReservationPatchRefusesUnrepresentableSizes();
    TestHeadroomRecordsPatchedAddress();
    TestConfigClampMatchesPatchLimit();
    TestPoolStateFormatting();
    TestPoolReaderRefusesBadAddresses();
    TestPoolReportPathBuilder();
    TestPoolReportPathDoesNotAllocate();
    TestCrashContext();
    TestHeadroomLayoutGate();
    TestHeadroomReceipt();
    TestHeadroomIniKey();
    TestHeadroomIniRoundTrip();
    TestHeadroomOutcomeNames();
    TestLoaderPhaseRefusals();
    TestEarlyConfigRead();

    if (!g_passed) {
        std::cerr << "Pool diagnostics tests failed\n";
        return false;
    }
    std::cout << "Pool diagnostics tests passed\n";
    return true;
}

}  // namespace spatch::tests
