#pragma once
// Atlas code comparison (READ-ONLY research aid). Fingerprints functions of the running Fallout4.exe so they can be
// compared with the same byte ranges of the GOG Fallout4.exe that FERS analysed (atlas/tools/code-compare).
//
// Why: the B6/B9 research (RL-0025 to RL-0034) located the load-order code in the GOG file, which is readable on
// disk. The Steam file is SteamStub-encrypted on disk, so its code can only be read once the game has decrypted
// itself in memory. Identical bytes at the same RVA are the evidence needed before a GOG address may be treated as a
// Steam address. Nothing is called, hooked or written; results never change what the plugin does, and promoting an
// address stays a reviewed, manual edit of the address database.
//
// Range rule (the GOG script hashes exactly the range the log names, so the rule lives only here):
//   - an exact target (the whole default list): the length it gives;
//   - a RUNTIME_FUNCTION in .pdata that begins exactly at the RVA and is not a chained fragment: its range;
//   - otherwise (leaf functions have no .pdata entry): a fixed window of the target's length, or 0x40 bytes.
//   Ranges are capped at kMaxCompareBytes.

#include "atlas/f4se/address_probe.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace atlas::f4se
{
    inline constexpr std::uint32_t kMaxCompareBytes = 0x2000;
    inline constexpr std::uint32_t kDefaultCompareWindow = 0x40;
    inline constexpr std::size_t kMaxCompareTargets = 48;

    struct CodeTarget
    {
        std::uint32_t rva = 0;
        std::uint32_t window = 0;   ///< bytes to hash when there is no .pdata entry; 0 = kDefaultCompareWindow
        std::string name;           ///< research label, e.g. "local->runtime ID (RL-0025)"
        bool exact = false;         ///< hash exactly `window` bytes from the RVA, whatever .pdata says
    };

    struct CodeFingerprint
    {
        CodeTarget target;
        bool ok = false;
        std::string problem;        ///< why no fingerprint was taken
        std::uint32_t begin = 0, end = 0;
        std::string source;         ///< ".pdata" or "fixed window (no .pdata entry)"
        std::string sha256;         ///< uppercase hex
        std::vector<std::uint8_t> bytes;
    };

    /// The research candidates from RL-0025 to RL-0049 (GOG 1.10.163.0 addresses), whole functions, plus two controls that are
    /// already known to match Steam (LookupByID 0x152C90, and 0x119D70 from RL-0029).
    [[nodiscard]] const std::vector<CodeTarget>& DefaultCodeTargets();

    /// Whether the MediumMasters mod (1.0.0 beta 13) patches the function at `rva` (RL-0051). With the mod installed, a
    /// difference from the plain game is expected there.
    [[nodiscard]] bool PatchedByMediumMod(std::uint32_t rva);

    /// Parses "0x131FA0:55, 0x1549F0, 132740" (hex RVA, optional ':' window in decimal or 0x hex). Invalid items are
    /// reported in `warnings` and skipped; at most kMaxCompareTargets are kept.
    [[nodiscard]] std::vector<CodeTarget> ParseCodeTargets(const std::string& text, std::vector<std::string>& warnings);

    [[nodiscard]] CodeFingerprint FingerprintCode(const pluginmanager::MemoryReader& memory, std::uint64_t imageBase,
                                                  const ImageInfo& image, const CodeTarget& target);

    /// A published fingerprint of a byte range of the plain 1.10.163 code.
    struct KnownCodeHash
    {
        std::uint32_t rva = 0;
        std::uint32_t size = 0;
        std::string sha256;   ///< hex, any case
    };

    /// The f4_decomp project's own image check (`build/image_check.json`, commit 5269ab4 and later): 16 ranges of the
    /// plain 1.10.163 code with their SHA-256, of which it requires 15 to match. Hashes of game code are facts, not
    /// the decomp's source. In the running game they confirm, without the GOG file, that the code Atlas reads is the
    /// code the decomp (and so RL-0044 to RL-0047) describes.
    [[nodiscard]] const std::vector<KnownCodeHash>& DecompImageProbes();
    inline constexpr std::size_t kDecompImageProbesNeeded = 15;

    struct CodeIdentity
    {
        std::size_t total = 0, read = 0, matched = 0;
        std::vector<std::string> mismatches;   ///< "0x0002B110: expected …, got …" or "…: unreadable"
    };

    /// Hashes each known range in the running image and compares it with the published hash. Read-only.
    [[nodiscard]] CodeIdentity CheckCodeIdentity(const pluginmanager::MemoryReader& memory, std::uint64_t imageBase,
                                                 const ImageInfo& image, const std::vector<KnownCodeHash>& known);

    /// SHA-256 as uppercase hex (FIPS 180-4). Portable, so the log and the PowerShell script agree.
    [[nodiscard]] std::string Sha256Hex(std::span<const std::uint8_t> data);
}
