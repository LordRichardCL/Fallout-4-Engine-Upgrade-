#pragma once
// Atlas.Research: A4 stage 0, the read-only dry run of index sharing (docs/atlas/PROPOSAL_A4_INDEX_SHARING.md).
//
// Works out, from a projected load order and the plugin files, what A4 T1 WOULD do: which full plugins would share
// the slot plugin's index, the identity registry it would build (in memory only), and which plugins are excluded
// because they carry precombines or previs, or records the engine names files after by local ID (RL-0046). Nothing is
// hooked, nothing is written: the result is only logged.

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

    /// Why a plugin would not share. The order is the order they are checked in; the first that applies is reported.
    enum class A4Exclusion
    {
        None,
        Unreadable,
        NewCellPrecombines,        ///< decision 3
        OverrideCellPrecombines,   ///< decision 3
        UnreadableCells,           ///< precombines not ruled out (fail closed)
        LocalIdNames,              ///< RL-0046 C: records whose files or cell blocks are named after their local ID
        SharedReferenceOverrides,  ///< RL-0046 B: edits references of another sharing plugin
    };

    /// New records the engine names files (or files cell blocks) after by their file-local ID, which packing changes
    /// (RL-0046 C). Without C4 a plugin with any of them would lose or misplace those assets, so it is excluded.
    struct A4LocalIdNamed
    {
        std::uint64_t npcs = 0;               ///< NPC_: FaceGen head mesh and face textures (0x5B8F90, 0x5B57F0, 0x6938A0)
        std::uint64_t dialogue = 0;           ///< INFO: voice file name and folder (0x6124F0, 0x6135D0)
        std::uint64_t staticCollections = 0;  ///< SCOL: SCOL\<plugin>\CM<id>.NIF (0x2FCE40, 0x2FE850)
        std::uint64_t interiorCells = 0;      ///< new interior CELLs: cell block and sub-block (0x3AE720, 0x3AE7B0)
        [[nodiscard]] bool Any() const noexcept { return npcs || dialogue || staticCollections || interiorCells; }
    };

    /// The same plugin under RL-0049's packing rule: a record keeps its own local ID in the slot whenever it is free, and
    /// records the engine finds by local ID must keep it. A measurement next to the plan's own rule, not part of it.
    struct A4KeptIds
    {
        bool considered = false;   ///< false: unreadable, or precombines/previs that sharing would break
        bool fits = false;         ///< every record that must keep its local ID can
        std::string refusal;       ///< why it does not fit: the clashing record and who has the ID
        std::uint64_t kept = 0, moved = 0;
        bool needsVoiceHook = false;       ///< INFO: the voice folder is found by index byte (C4 L5, 0x6135D0)
        bool needsReferenceHook = false;   ///< edits references of a plugin that also fits (C4 L10, 0x3ED0F0)
        bool needsPrevisTest = false;      ///< precombines/previs in Fallout4.esm cells only (RL-0047 E): test in game first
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
        PluginSummary::CellMarkers overrideCellsOfBaseGame;   ///< the part that edits Fallout4.esm cells (first master)
        /// Excluded only for precombines/previs in edits of Fallout4.esm cells: the RL-0047 E candidate. If an in-game
        /// test shows such plugins can share, this one could (subject to the other checks, see localIdNamed).
        bool baseGameCellCandidate = false;
        std::uint64_t compressedCells = 0;          ///< compressed CELLs inflated and checked
        std::uint64_t uncheckedCells = 0;           ///< CELLs that could not be read: the plugin is excluded (fail closed)
        std::vector<std::string> sharingMasters;   ///< masters that are themselves sharing plugins
        A4LocalIdNamed localIdNamed;
        /// Sharing masters whose placed references this plugin edits, with the count ("P253.esp (2)"). Both would have
        /// the slot's index, so TESObjectREFR::InitItemImpl (0x3ED0F0) would skip the location special-reference
        /// registration it does for an edited reference (RL-0046 B).
        std::vector<std::string> sharedReferenceOverrides;
        bool excluded = false;
        A4Exclusion exclusion = A4Exclusion::None;
        std::string exclusionReason;   ///< names what triggered it, and what to do
        A4KeptIds keptIds;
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
        /// How many of `sharing` could share if C4 existed (RL-0046 option a): only decision 3 and unreadable files
        /// exclude. C4 is not implemented, so the plan itself uses option b (the exclusions above).
        std::uint32_t sharableWithC4 = 0;
        /// Plugins excluded only for precombines/previs in edits of Fallout4.esm cells (RL-0047 E, a candidate), and of
        /// those, the ones with no local-ID-named records, which would share under today's rules if the candidate holds.
        std::uint32_t baseGameCellCandidates = 0;
        std::uint32_t baseGameCellCandidatesWithoutLocalIds = 0;
        /// How many of `sharing` could share if records kept their local IDs (RL-0049). Each number includes the ones
        /// before it: with only C1-C3; with the voice folder hook (L5); with the reference hook (L10) too; and if the
        /// in-game previs test passes.
        struct KeptIdTotals
        {
            std::uint32_t withC1toC3 = 0, withVoiceHook = 0, withReferenceHook = 0, withPrevisTest = 0;
            std::uint32_t clashes = 0;   ///< considered, but a record that must keep its ID cannot
            std::uint64_t kept = 0, moved = 0;
        } keptIds;
        /// The save's plugin list (RL-0047 D): the 8-bit full-plugin count the game writes today, and with C3.
        std::uint32_t savedFullCountToday = 0;
        std::uint32_t savedFullCountWithC3 = 0;
        std::uint64_t registryRecords = 0;
        std::uint64_t registryCapacity = kA4ReservedLocal - kA4FirstPackedLocal;
        bool registryFits = true;
        std::vector<std::string> warnings;
    };

    /// `projection` from ProjectLoadOrder (load order, with headers). Sharing plugins are read in full from `dataDir`.
    [[nodiscard]] A4Plan PlanIndexSharing(const Projection& projection, const std::filesystem::path& dataDir, const A4PlanOptions& options = {});

    /// The plan as plain text, one table row per sharing plugin (atlas-inspect a4plan). Version-independent: it needs
    /// only plugins.txt and the Data folder, so it also runs for game versions Atlas's DLL does not support.
    [[nodiscard]] std::string FormatA4Plan(const A4Plan& plan);
}
