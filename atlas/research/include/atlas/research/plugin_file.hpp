#pragma once
// Atlas.Research: read-only Fallout 4 plugin file (ESM/ESP/ESL) reader.
//
// Reads record and group HEADERS only (24 bytes each) and the TES4 header's subrecords. It walks into
// every GRUP: records in a plugin always live inside groups, and a group's size field includes its own
// 24-byte header (this is what the original aSWMultiplexer scanner and csvbuilder got wrong; see
// docs/atlas/REPOSITORY_ASSESSMENT.md). Validated against LOOT's esplugin parser (tests/test_research.cpp).
//
// The file is streamed with seeks, so Fallout4.esm-sized files are fine. Nothing is ever written.

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace atlas::research
{
    /// TES4 record flags. ESL = 0x200 matches F4SE ModInfo::kRecordFlags_ESL (1 << 9) and esplugin.
    inline constexpr std::uint32_t kFlagMaster = 0x00000001;
    inline constexpr std::uint32_t kFlagLocalized = 0x00000080;
    inline constexpr std::uint32_t kFlagLight = 0x00000200;
    inline constexpr std::uint32_t kFlagCompressed = 0x00040000;   // on ordinary records

    struct PluginHeader
    {
        std::uint32_t flags = 0;
        std::uint16_t formVersion = 0;
        float version = 0;
        std::uint32_t numRecords = 0;      ///< HEDR record+group count as stored by the authoring tool
        std::uint32_t nextObjectId = 0;
        std::vector<std::string> masters;  ///< MAST subrecords, in order: file FormID high byte indexes this list

        [[nodiscard]] bool IsMasterFlagged() const noexcept { return (flags & kFlagMaster) != 0; }
        [[nodiscard]] bool IsLightFlagged() const noexcept { return (flags & kFlagLight) != 0; }
    };

    struct PluginSummary
    {
        std::filesystem::path path;
        std::string fileName;
        PluginHeader header;

        std::uint64_t records = 0;
        std::uint64_t groups = 0;
        std::uint64_t compressedRecords = 0;
        std::uint64_t newRecords = 0;        ///< high byte == master count: defined by this plugin
        std::uint64_t overrideRecords = 0;   ///< high byte < master count: edits a master's record
        std::uint64_t malformedFormIds = 0;  ///< high byte > master count
        std::uint32_t minNewLocalId = 0xFFFFFFFF;
        std::uint32_t maxNewLocalId = 0;
        std::uint64_t newRecordsAboveLightRange = 0;   ///< local ID > 0xFFF: cannot be addressed if light
        std::uint64_t newRecordsBelow0x800 = 0;        ///< informational, see COMPATIBILITY.md (ESL range)
        std::map<std::string, std::uint64_t> recordsByType;
        bool touchesWorldData = false;   ///< WRLD/CELL/LAND/NAVM/REFR/ACHR/PGRE/PMIS/PHZD present

        /// Light per header flag or .esl extension (documented engine behaviour, unverified by Atlas).
        [[nodiscard]] bool IsLight() const;
        /// Master per header flag or .esm/.esl extension (documented engine behaviour, unverified by Atlas).
        [[nodiscard]] bool IsMaster() const;
    };

    struct ReadResult
    {
        std::optional<PluginSummary> summary;
        std::vector<std::string> problems;   ///< structural issues; non-empty with a summary = partially read
    };

    /// Reads a plugin. `headerOnly` stops after the TES4 record (fast load-order projection).
    [[nodiscard]] ReadResult ReadPlugin(const std::filesystem::path& path, bool headerOnly = false);

    [[nodiscard]] std::string FourCC(std::uint32_t value);
}
