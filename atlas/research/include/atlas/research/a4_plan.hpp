#pragma once
// Atlas.Research: A4 stage 0, the read-only dry run of index sharing (docs/atlas/PROPOSAL_A4_INDEX_SHARING.md).
//
// Works out, from a projected load order and the plugin files, what A4 T1 WOULD do: which full plugins would share
// the slot plugin's index, the identity registry it would build (in memory only), and which plugins cannot share: they
// carry precombines or previs (decision 3), a record that must keep its local ID clashes with another sharing plugin's
// (decision 5, RL-0049), or they need a hook that does not exist yet. Nothing is hooked, nothing is written: the result
// is only logged.

#include "atlas/formid/formid.hpp"
#include "atlas/identity/identity.hpp"
#include "atlas/research/load_order.hpp"
#include "atlas/research/medium.hpp"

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
        std::uint32_t packed = 0;      ///< the slot-local ID it would get: the same, unless another plugin has it
    };

    /// Why a plugin would not share. The order is the order they are checked in; the first that applies is reported.
    enum class A4Exclusion
    {
        None,
        Unreadable,
        NewCellPrecombines,        ///< decision 3
        OverrideCellPrecombines,   ///< decision 3
        UnreadableCells,           ///< precombines not ruled out (fail closed)
        LocalIdClash,              ///< decision 5: a record that must keep its local ID cannot
        NeedsVoiceHook,            ///< dialogue: the voice folder is found by index byte (C4 L5, 0x6135D0)
        NeedsReferenceHook,        ///< edits references of another sharing plugin (C4 L10, 0x3ED0F0)
    };

    /// New records the engine finds something by, using their file-local ID. They must keep that ID in the slot
    /// (decision 5). The first four name files or cell blocks (RL-0046 C). The others are how the engine reads a plugin
    /// again during play (RL-0050): it compares the local ID with a group's label in the file (TESFile::FindForm
    /// 0x130A20 -> 0x1547E0), or with the reference's own ID (0x3BD030).
    struct A4LocalIdNamed
    {
        std::uint64_t npcs = 0;               ///< NPC_: FaceGen head mesh and face textures (0x5B8F90, 0x5B57F0, 0x6938A0)
        std::uint64_t dialogue = 0;           ///< INFO: voice file name and folder (0x6124F0, 0x6135D0)
        std::uint64_t staticCollections = 0;  ///< SCOL: SCOL\<plugin>\CM<id>.NIF (0x2FCE40, 0x2FE850)
        std::uint64_t interiorCells = 0;      ///< new interior CELLs: cell block and sub-block (0x3AE720, 0x3AE7B0)
        std::uint64_t cells = 0;              ///< every new CELL: labels the group with its references and terrain
        std::uint64_t worldspaces = 0;        ///< WRLD: labels the group with its cells
        std::uint64_t quests = 0;             ///< QUST: labels the group with its topics, branches and scenes
        std::uint64_t topics = 0;             ///< DIAL: labels the group with its INFOs
        std::uint64_t references = 0;         ///< placed references: read one by one while their cell is not loaded
        [[nodiscard]] bool Any() const noexcept
        { return npcs || dialogue || staticCollections || cells || worldspaces || quests || topics || references; }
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
        // The registry (decision 5). Filled for every plugin that is not excluded for its file or its precombines, and for
        // the RL-0047 E candidates, so the log shows what each further hook or test would allow.
        bool idsFit = false;       ///< every record that must keep its local ID can
        std::string idClash;       ///< why not: the record, and the plugin that has the ID
        std::uint64_t idsKept = 0, idsMoved = 0;
        bool needsVoiceHook = false;       ///< C4 L5
        bool needsReferenceHook = false;   ///< C4 L10
        /// The ID clash is only about records the engine reads again by local ID, so two more hooks (C4 L11 and L12)
        /// would resolve it. A clash of a record with files named after its ID would stay.
        bool clashNeedsOnlyFindHooks = false;
        MediumCheck medium;   ///< whether the medium format would do instead (RL-0050)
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
        /// Plugins excluded only for precombines/previs in edits of Fallout4.esm cells (RL-0047 E, a candidate).
        std::uint32_t baseGameCellCandidates = 0;
        /// How many of `sharing` could share. Each number includes the ones before it: with C1-C3 (the plan itself); with
        /// the voice folder hook (L5); with the reference hook (L10) too; and if the in-game previs test passes.
        struct Totals
        {
            std::uint32_t withC1toC3 = 0, withVoiceHook = 0, withReferenceHook = 0, withPrevisTest = 0;
            std::uint32_t clashes = 0;   ///< plugins, candidates included, with a record that must keep its ID but cannot
            std::uint32_t clashesOnlyFind = 0;   ///< of them, those the hooks L11 and L12 would resolve (RL-0050)
            std::uint32_t mediumAsIs = 0, mediumRenumber = 0;   ///< of ALL plugins past the limit: fit the medium format
        } totals;
        /// The save's plugin list (RL-0047 D): the 8-bit full-plugin count the game writes today, and with C3.
        std::uint32_t savedFullCountToday = 0;
        std::uint32_t savedFullCountWithC3 = 0;
        std::uint64_t registryRecords = 0, registryMoved = 0;       ///< for the plugins that would share
        std::uint64_t registryCapacity = identity::kReservedLocal - 1;   ///< 0x000001-0xFFFFFE
        bool registryFits = true;
        std::vector<std::string> warnings;
    };

    /// `projection` from ProjectLoadOrder (load order, with headers). Sharing plugins are read in full from `dataDir`.
    [[nodiscard]] A4Plan PlanIndexSharing(const Projection& projection, const std::filesystem::path& dataDir, const A4PlanOptions& options = {});

    /// The plan as plain text, one table row per sharing plugin (atlas-inspect a4plan). Version-independent: it needs
    /// only plugins.txt and the Data folder, so it also runs for game versions Atlas's DLL does not support.
    [[nodiscard]] std::string FormatA4Plan(const A4Plan& plan);
}
