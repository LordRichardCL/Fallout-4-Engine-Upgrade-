#pragma once
// Atlas.Core: reviewed hook sites and the pure patch planner for a function-entry detour.
//
// A hook site records, per exact runtime, which whole instructions a 5-byte `jmp rel32` at a function entry
// overwrites ("stolen bytes"). Atlas never decodes instructions at runtime: the boundary is reviewed data.
//
// PlanEntryHook computes, without touching memory, everything an installer writes:
//   stub page   [0x00] jmp [rip+0] -> detour (absolute)       the entry's rel32 jump lands here
//               [0x10] stolen bytes; jmp [rip+0] -> entry+n   the "trampoline": calls the original function
//   entry word  E9 rel32(stub) | 0xCC for any rest of the stolen bytes | original bytes up to 8
// The entry word is written as ONE aligned 8-byte compare-exchange, so no thread can see half a patch.
// Gates on status and signature are EvaluateHook's job (hook_gate.hpp); this checks the geometry.

#include "atlas/core/runtime.hpp"
#include "atlas/core/signatures.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace atlas::core
{
    struct HookSite
    {
        RuntimeVersion runtime;
        std::string id;
        std::uint64_t rva = 0;
        std::vector<std::uint8_t> stolen;   ///< 5..8 bytes, whole instructions, position-independent (reviewed)
        std::string note;
    };

    class HookSiteDatabase
    {
    public:
        bool LoadText(const std::string& text, const std::string& origin, std::vector<std::string>& errors);
        bool LoadFile(const std::filesystem::path& path, std::vector<std::string>& errors);
        [[nodiscard]] const HookSite* Find(const RuntimeVersion& runtime, const std::string& id) const;
        [[nodiscard]] const std::vector<HookSite>& Entries() const noexcept { return m_entries; }

    private:
        std::vector<HookSite> m_entries;
    };

    inline constexpr std::size_t kStubTrampolineOffset = 0x10;   ///< trampoline position inside the stub
    inline constexpr std::size_t kStubSize = 0x40;

    struct HookPlan
    {
        bool ok = false;
        std::string refusal;
        std::uint64_t entry = 0;
        std::uint64_t stub = 0;
        std::uint64_t trampoline = 0;           ///< stub + kStubTrampolineOffset: call this to run the original
        std::uint64_t originalWord = 0;         ///< the 8 bytes at the entry before patching (little-endian)
        std::uint64_t patchedWord = 0;          ///< the 8 bytes after patching
        std::vector<std::uint8_t> stubBytes;    ///< kStubSize bytes to place at `stub`
    };

    /// `bytesAtEntry` must hold at least 8 bytes read from `entry` now. `pattern` is the recorded signature for the
    /// same id (it must pin every stolen byte). `stub` is a page the installer reserved near `entry`.
    [[nodiscard]] HookPlan PlanEntryHook(const HookSite& site, const BytePattern& pattern, std::uint64_t entry,
                                         std::span<const std::uint8_t> bytesAtEntry, std::uint64_t stub, std::uint64_t detour);

    /// Little-endian helpers for 8-byte words.
    [[nodiscard]] std::uint64_t LoadWord(std::span<const std::uint8_t> bytes) noexcept;
    [[nodiscard]] std::array<std::uint8_t, 8> StoreWord(std::uint64_t word) noexcept;
}
