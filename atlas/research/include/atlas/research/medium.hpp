#pragma once
// Atlas.Research: which plugins fit the medium format (RL-0050). Read-only.
//
// Medium plugins come from Starfield: TES4 record flag 0x400, runtime IDs FDxxyyyy (xx = the plugin, yyyy = the record), so
// up to 256 plugins with 65,535 records each share the one index FD. The 1.10.163 game ignores the flag. The MediumMasters
// mod (Nexus 113060) makes it work; Atlas does not. This only says which plugins could use it, and what it would take.

#include "atlas/research/load_order.hpp"
#include "atlas/research/plugin_file.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace atlas::research
{
    inline constexpr std::uint32_t kMediumPluginCapacity = 256;
    inline constexpr std::uint32_t kMediumMaxLocal = 0xFFFF;
    /// The mod loads a flagged plugin as a full one if its header's next object ID is above this (RL-0050).
    inline constexpr std::uint32_t kMediumMaxNextObjectId = 0x10000;

    enum class MediumFit
    {
        Unreadable,       ///< the file could not be read to its end
        AlreadyLight,     ///< light: no full index to free
        AlreadyMedium,    ///< has the flag, and every record fits
        FlagOnly,         ///< every record already has an ID of 0001-FFFF: no ID changes, only the header
        Renumber,         ///< enough room, but records above FFFF (or 0000) must get new IDs
        TooManyRecords,   ///< more than 65,535 new records
    };

    struct MediumCheck
    {
        MediumFit fit = MediumFit::Unreadable;
        std::uint64_t records = 0;      ///< distinct local IDs it defines
        std::uint64_t outOfRange = 0;   ///< of them, IDs a medium plugin cannot hold
        std::uint64_t namedOutOfRange = 0;   ///< of those, records with files named after the ID (NPC_, INFO, SCOL)
        bool nextObjectIdTooHigh = false;    ///< the header field must come down too, or the mod loads it as a full plugin
        bool precombines = false;            ///< its new cells have precombines or previs, named after each cell's ID
    };

    /// `summary` must come from a full read with ReadOptions::collectNewLocalIds and scanCells.
    [[nodiscard]] MediumCheck CheckMedium(const PluginSummary& summary);
    /// One line: what it would take.
    [[nodiscard]] std::string Describe(const MediumCheck& check);

    struct MediumReport
    {
        struct Row
        {
            std::string name;
            MediumCheck check;
            std::uint32_t dependents = 0;   ///< active plugins with this one as a master: renumbering must update them too
        };
        std::vector<Row> rows;   ///< the plugins that take a full index today, without the game's own masters
        std::uint32_t fullPlugins = 0, lightPlugins = 0, mediumPlugins = 0;
        bool modInstalled = false;
        [[nodiscard]] std::uint32_t Count(MediumFit fit) const noexcept;
    };

    /// Reads every plugin that takes a full index, in full. A large load order takes a while, so this is for the
    /// command-line tool, not for the game's start-up.
    [[nodiscard]] MediumReport ReportMedium(const Projection& projection, const std::filesystem::path& dataDir);
    [[nodiscard]] std::string FormatMediumReport(const MediumReport& report);
}
