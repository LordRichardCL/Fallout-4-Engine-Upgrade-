#pragma once
// Atlas.Research: A4 stage 0, the read-only dry run of index sharing (docs/atlas/PROPOSAL_A4_INDEX_SHARING.md).
//
// Works out, from a projected load order and the plugin files, what A4 T1 WOULD do: which full plugins would share
// the slot plugin's index, the identity registry it would build (in memory only), and which plugins are excluded
// because they carry precombines or previs. Nothing is hooked, nothing is written: the result is only logged.

#include "atlas/formid/formid.hpp"
#include "atlas/research/load_order.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace atlas::research
{
    inline constexpr std::uint32_t kA4FullLimit = 254;              ///< full indices 0x00-0xFD (RL-0027)
    /// Highest index a plugin keeps, or the slot takes, while sharing: 0xFD is avoided because previs culling uses it
    /// for runtime precombined meshes (RL-0045). With the real limit that is 252 plugins plus the slot at 0xFC.
    inline constexpr std::uint32_t kA4HighestUsedIndex = formid::kPrevisCombinedPrefix - 1u;
    inline constexpr std::uint32_t kA4FirstPackedLocal = 0x000800;  ///< 0x001-0x7FF are engine-reserved (0x1541F0)
    inline constexpr std::uint32_t kA4ReservedLocal = 0xFFFFFF;     ///< "not in the registry": never assigned
    inline constexpr const char* kA4SlotPlugin = "AtlasSlot01.esp";

    struct A4PlanOptions
    {
        /// Full-plugin limit to plan against. kA4FullLimit is the real one; a smaller value SIMULATES an
        /// over-limit load order so the plan can be checked on a setup that is under the limit.
        std::uint32_t fullLimit = kA4FullLimit;
        std::string slotPlugin = kA4SlotPlugin;
        std::size_t sampleAssignments = 3;   ///< registry assignments kept per plugin, for the log
    };

    struct A4Assignment
    {
        std::uint32_t fileLocal = 0;   ///< low 24 bits of the record's file form ID
        std::uint32_t packed = 0;      ///< the slot-local ID it would get
    };

    struct A4SharingPlugin
    {
        std::string name;
        std::uint32_t position = 0;     ///< position among the full plugins (0-based, load order)
        std::uint32_t indexToday = 0;   ///< the byte the engine gives it today: position & 0xFF (RL-0027)
        bool read = false;
        std::vector<std::string> problems;
        std::uint64_t newRecords = 0;
        std::uint64_t overrideRecords = 0;
        std::uint64_t compressedRecords = 0;
        PluginSummary::CellMarkers newCells;        ///< cells it defines: their precombine/previs files carry its name
        PluginSummary::CellMarkers overrideCells;   ///< edits of a master's cells
        std::uint64_t compressedCells = 0;          ///< compressed CELLs inflated and checked
        std::uint64_t uncheckedCells = 0;           ///< CELLs that could not be read: the plugin is excluded (fail closed)
        std::vector<std::string> sharingMasters;   ///< masters that are themselves sharing plugins
        bool excluded = false;
        std::string exclusionReason;   ///< names what triggered it: new cells, override cells only, or unreadable cells
        std::optional<std::uint32_t> packedFirst, packedLast;
        std::vector<A4Assignment> sample;
    };

    struct A4Plan
    {
        std::uint32_t fullPlugins = 0;
        std::uint32_t limit = kA4FullLimit;
        /// Full indices A4 lets plugins use: the limit, but never index 0xFD (RL-0045). 253 with the real limit, so
        /// sharing starts at 254 full plugins, where the 254th would otherwise get 0xFD.
        std::uint32_t usable = kA4FullLimit;
        bool simulated = false;
        bool needed = false;   ///< fullPlugins > usable
        std::string slotPlugin;
        bool slotInstalled = false;               ///< the slot plugin is in the load order
        std::optional<std::uint32_t> slotIndex;   ///< its index (installed), or where it would go
        std::uint32_t keep = 0;                   ///< full plugins (excluding the slot) that keep their own index; never
                                                  ///< more than kA4HighestUsedIndex, so nothing is planned at 0xFD
        std::vector<A4SharingPlugin> sharing;
        std::uint64_t registryRecords = 0;
        std::uint64_t registryCapacity = kA4ReservedLocal - kA4FirstPackedLocal;
        bool registryFits = true;
        std::vector<std::string> warnings;
    };

    /// `projection` from ProjectLoadOrder (load order, with headers). Sharing plugins are read in full from `dataDir`.
    [[nodiscard]] A4Plan PlanIndexSharing(const Projection& projection, const std::filesystem::path& dataDir, const A4PlanOptions& options = {});
}
