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
    /// Starfield's medium flag. The 1.10.163 engine ignores it; the MediumMasters mod gives it a meaning (RL-0050).
    inline constexpr std::uint32_t kFlagMedium = 0x00000400;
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
        [[nodiscard]] bool IsMediumFlagged() const noexcept { return (flags & kFlagMedium) != 0; }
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
        /// High byte > master count. The engine takes such a record as this plugin's own (an unknown byte means "this
        /// file", RL-0031), so it is in newRecordsByType and newLocalIds, but not in newRecords.
        std::uint64_t malformedFormIds = 0;
        /// The whole file was walked. False after a structural error: whatever follows it was not seen.
        bool complete = false;
        std::uint32_t minNewLocalId = 0xFFFFFFFF;
        std::uint32_t maxNewLocalId = 0;
        std::uint64_t newRecordsAboveLightRange = 0;   ///< local ID > 0xFFF: cannot be addressed if light
        std::uint64_t newRecordsBelow0x800 = 0;        ///< informational, see COMPATIBILITY.md (ESL range)
        std::map<std::string, std::uint64_t> recordsByType;
        std::map<std::string, std::uint64_t> newRecordsByType;   ///< records this plugin defines, by type
        /// Override records of placed references (REFR, ACHR, PGRE, PMIS, PARW, PBAR, PBEA, PCON, PFLA, PHZD), by the
        /// master index of the reference they edit (RL-0046 B).
        std::map<std::uint32_t, std::uint64_t> overrideRefsByMaster;
        bool touchesWorldData = false;   ///< WRLD/CELL/LAND/NAVM/REFR/ACHR/PGRE/PMIS/PHZD present

        // Filled only with ReadOptions::collectNewLocalIds / scanCells.
        std::vector<std::uint32_t> newLocalIds;   ///< local IDs (low 24 bits) of the new records, in file order
        /// The part of newLocalIds the engine finds files (or cell blocks) by: new NPC_, INFO and SCOL records and new
        /// interior CELLs (RL-0046 C). A CELL that could not be read is left out here; it counts in uncheckedCells.
        std::vector<std::uint32_t> newNamedLocalIds;
        std::vector<std::uint32_t> newReferenceLocalIds;   ///< the part that is placed references (previs lists, RL-0049)
        /// The part whose ID labels a group in the file: new WRLD, CELL, QUST and DIAL records. To read one of their
        /// children again, the engine compares that label with the form's local ID (0x1547E0, RL-0050).
        std::vector<std::uint32_t> newParentLocalIds;
        struct CellMarkers
        {
            std::uint64_t checked = 0;      ///< CELL records whose subrecords were read completely
            std::uint64_t precombine = 0;   ///< with PCMB (precombined timestamp) or XCRI (combined refs)
            std::uint64_t previs = 0;       ///< with VISI/RVIS (previs) or XPRI (previs refs)
            /// Interior cells: DATA flag bit 0 set, or no DATA subrecord (counted as interior, fail closed). The engine
            /// files an interior cell into its block by its local ID (RL-0046 C).
            std::uint64_t interior = 0;
            [[nodiscard]] bool Any() const noexcept { return precombine != 0 || previs != 0; }
        };
        CellMarkers newCells;        ///< cells this plugin defines (high byte == master count)
        CellMarkers overrideCells;   ///< edits of a master's cells (high byte < master count)
        /// The part of overrideCells that edits cells of the first master (high byte 0; Fallout4.esm in practice).
        /// Their precombine/previs files are named after that master (RL-0047 E).
        CellMarkers overrideCellsOfFirstMaster;
        std::uint64_t compressedCells = 0;   ///< compressed CELL records that were decompressed and checked
        std::uint64_t uncheckedCells = 0;    ///< CELL records not fully read (zlib error, malformed subrecords; see problems)

        /// Light per header flag or .esl extension (documented engine behaviour, unverified by Atlas).
        [[nodiscard]] bool IsLight() const;
        /// Has the medium flag and is not light, which wins (RL-0050). Says nothing about whether the game honours it.
        [[nodiscard]] bool IsMedium() const { return header.IsMediumFlagged() && !IsLight(); }
        /// Master per header flag or .esm/.esl extension (documented engine behaviour, unverified by Atlas).
        [[nodiscard]] bool IsMaster() const;
    };

    struct ReadResult
    {
        std::optional<PluginSummary> summary;
        std::vector<std::string> problems;   ///< structural issues; non-empty with a summary = partially read
    };

    struct ReadOptions
    {
        bool headerOnly = false;          ///< stop after the TES4 record (fast load-order projection)
        bool collectNewLocalIds = false;  ///< fill PluginSummary::newLocalIds
        /// Read the subrecords of CELL records (compressed ones are inflated with zlib) for the precombine/previs
        /// markers (PCMB, XCRI, VISI, RVIS, XPRI; xEdit wbDefinitionsFO4), counted for new and override cells.
        bool scanCells = false;
    };

    /// Reads a plugin. `headerOnly` stops after the TES4 record (fast load-order projection).
    [[nodiscard]] ReadResult ReadPlugin(const std::filesystem::path& path, bool headerOnly = false);
    [[nodiscard]] ReadResult ReadPlugin(const std::filesystem::path& path, const ReadOptions& options);

    [[nodiscard]] std::string FourCC(std::uint32_t value);
}
