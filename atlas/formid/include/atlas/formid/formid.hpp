#pragma once
// Atlas.FormID: Fallout 4 FormID encoding, decoding and file-to-runtime translation.
//
// EVIDENCE STATUS (see docs/atlas/STRUCTURE_DATABASE.md, entries FID-001..FID-005):
//   The layouts below are DOCUMENTED by two independent community sources for runtime 1.10.163:
//     - F4SE 0.6.23  f4se/GameData.h  ModInfo::GetFormID / GetPartialIndex, f4se/Serialization.cpp ResolveFormId
//     - CommonLibF4  RE/Bethesda/TESFile.h  compileIndex (uint8) / smallFileCompileIndex (uint16)
//   They have NOT yet been verified against the 1.10.163 executable by Atlas. This library encodes the
//   documented model so tools and tests share one definition; it makes no claim about engine internals
//   beyond that model, and it never touches the game.
//
// Pure functions, no dependencies, no allocation except where a std::string is returned.

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace atlas::formid
{
    using FormId = std::uint32_t;

    /// High byte reserved for light (ESL) plugins: 0xFE | 12-bit light index | 12-bit local ID. [documented]
    inline constexpr std::uint8_t kLightPrefix = 0xFE;
    /// High byte of runtime-created (dynamic) forms; never remapped by F4SE's co-save. [documented]
    inline constexpr std::uint8_t kRuntimePrefix = 0xFF;
    /// Highest full-plugin index under the documented model (0xFE and 0xFF are reserved) => 254 full plugins.
    inline constexpr std::uint8_t kMaxFullIndex = 0xFD;
    inline constexpr std::uint32_t kFullPluginCapacity = kMaxFullIndex + 1u;      // 254
    /// A usable full index, but the previs culling map (BSPreCulledObjects) also registers the engine's runtime
    /// precombined meshes under 0xFD | cell | counter, and its readers never try 0xFD for other IDs (RL-0045). A full
    /// plugin at 0xFD shares that ID space. [CONFIRMED in code, effect in game UNVERIFIED]
    inline constexpr std::uint8_t kPrevisCombinedPrefix = 0xFD;
    inline constexpr std::uint16_t kMaxLightIndex = 0xFFF;
    inline constexpr std::uint32_t kLightPluginCapacity = kMaxLightIndex + 1u;    // 4096
    inline constexpr std::uint32_t kMaxFullLocalId = 0x00FFFFFF;
    inline constexpr std::uint32_t kMaxLightLocalId = 0x00000FFF;

    enum class Space : std::uint8_t
    {
        Full,     ///< 0x00..0xFD: plugin index in the high byte, 24-bit local ID
        Light,    ///< 0xFE: 12-bit light index, 12-bit local ID
        Runtime   ///< 0xFF: created at runtime (e.g. placed references, saved dynamic forms)
    };

    struct Decoded
    {
        FormId raw = 0;
        Space space = Space::Full;
        std::uint8_t fullIndex = 0;     ///< valid for Space::Full
        std::uint16_t lightIndex = 0;   ///< valid for Space::Light
        std::uint32_t localId = 0;      ///< 24 bits (Full/Runtime) or 12 bits (Light)

        /// Index in F4SE's "partial index" notation: full index, or 0xFE000 | lightIndex.
        [[nodiscard]] std::uint32_t PartialIndex() const noexcept;
    };

    [[nodiscard]] Decoded Decode(FormId id) noexcept;

    /// Builds a full-plugin FormID. Fails for indices above kMaxFullIndex or local IDs wider than 24 bits.
    [[nodiscard]] std::optional<FormId> EncodeFull(std::uint32_t fullIndex, std::uint32_t localId) noexcept;

    /// Builds a light-plugin FormID. Fails for light indices above 0xFFF or local IDs wider than 12 bits.
    [[nodiscard]] std::optional<FormId> EncodeLight(std::uint32_t lightIndex, std::uint32_t localId) noexcept;

    /// "FE:012:0800", "05:001234", "FF:000ABC". For logs and reports.
    [[nodiscard]] std::string Describe(FormId id);

    /// Where a plugin sits at runtime: a full index, or a light index.
    struct RuntimeSlot
    {
        bool light = false;
        std::uint32_t index = 0;   ///< full index (<= 0xFD) or light index (<= 0xFFF)
    };

    enum class TranslateError : std::uint8_t
    {
        None,
        MasterIndexOutOfRange,     ///< high byte > number of masters: malformed reference in the file
        MasterNotLoaded,           ///< the referenced master has no runtime slot
        LocalIdTooWideForLight     ///< target is a light plugin but the local ID needs more than 12 bits
    };

    struct TranslateResult
    {
        std::optional<FormId> runtimeId;
        TranslateError error = TranslateError::None;
        bool isOverride = false;   ///< refers to a master's record rather than one the file defines
    };

    /// Translates a FormID as stored in a plugin FILE to the runtime FormID space.
    ///
    /// In a plugin file the high byte indexes the file's own master list (MAST order); a value equal to the
    /// master count means "this file". `masters` gives each master's runtime slot (nullopt = not loaded) and
    /// `self` is this file's runtime slot. This mirrors the documented engine behaviour; it is the
    /// translation boundary Atlas must reproduce or replace for wider plugin indices.
    [[nodiscard]] TranslateResult TranslateFileFormId(FormId fileFormId,
        std::span<const std::optional<RuntimeSlot>> masters, RuntimeSlot self) noexcept;

    [[nodiscard]] const char* ToString(TranslateError error) noexcept;
}
