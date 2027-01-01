#pragma once
// Atlas.Research: offline projection of how a load order maps onto runtime plugin indices.
//
// MODEL STATUS: the assignment rules (full plugins take 0x00.., light plugins take FE:000..; masters load
// before non-masters, each group in list order; .esl implies light; .esm/.esl imply master) come from F4SE 0.6.23,
// CommonLibF4 and libloadorder/LOOT. OBSERVED in the 1.10.163 engine (RL-0014): with the implicit masters and
// Fallout4.ccc early loaders prepended, these rules reproduced all 951 indices of a real 218 + 733 load order.
// Plugins are returned in projected LOAD order (masters moved forward), not in list order.

#include "atlas/formid/formid.hpp"
#include "atlas/research/plugin_file.hpp"

#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace atlas::research
{
    struct LoadOrderEntry
    {
        std::string name;
        bool active = true;
    };

    /// Parses plugins.txt (lines starting with '*' are active) or loadorder.txt (every line is active when
    /// `starMarksActive` is false). Blank lines and '#' comments are ignored.
    [[nodiscard]] std::vector<LoadOrderEntry> ParseLoadOrder(std::istream& in, bool starMarksActive);

    struct ProjectedPlugin
    {
        std::string name;
        bool found = false;
        bool light = false;
        /// Loads as FDxxyyyy: it has the medium flag and the MediumMasters mod is installed (RL-0050). `slot` is empty
        /// then, because the engine's own plugin lists do not hold it.
        bool medium = false;
        bool master = false;
        std::optional<formid::RuntimeSlot> slot;   ///< nullopt = over capacity or not loadable
        std::vector<std::string> notes;
        std::optional<PluginSummary> summary;
    };

    struct Projection
    {
        std::vector<ProjectedPlugin> plugins;
        std::uint32_t fullPlugins = 0;
        std::uint32_t lightPlugins = 0;
        std::uint32_t mediumPlugins = 0;        ///< loaded as medium, not counted in fullPlugins
        bool mediumModInstalled = false;
        std::uint32_t fullOverCapacity = 0;
        std::uint32_t lightOverCapacity = 0;
        std::vector<std::string> warnings;
    };

    /// The MediumMasters mod (Nexus 113060): Data\F4SE\Plugins\MediumMasters.dll exists. It makes the 1.10.163 game load
    /// medium-flagged plugins as FDxxyyyy, and patches the functions A4 would need (RL-0050).
    [[nodiscard]] bool MediumModInstalled(const std::filesystem::path& dataDir);

    /// Reads each active plugin's header from `dataDir`, orders masters before non-masters (stable) and assigns runtime
    /// slots. Unloadable entries are kept, in list order among the non-masters, with no slot.
    [[nodiscard]] Projection ProjectLoadOrder(const std::vector<LoadOrderEntry>& order, const std::filesystem::path& dataDir);

    /// Plugins Fallout 4 loads without listing them in plugins.txt, in load order. DOCUMENTED model
    /// (libloadorder / LOOT); the in-engine observation is what decides.
    [[nodiscard]] const std::vector<std::string>& ImplicitMasters();

    /// Creation Club plugins listed in Fallout4.ccc (game root), in file order. Blank lines and '#' comments are ignored.
    [[nodiscard]] std::vector<std::string> ReadCreationClubList(const std::filesystem::path& cccFile);

    /// Early loaders first, then the rest of `order`. DOCUMENTED model (libloadorder): the implicit masters and the
    /// Creation Club plugins listed in Fallout4.ccc are always active and load first, in that order, if their file
    /// exists in `dataDir`; a plugins.txt line naming one of them does not move it. The engine observation decides
    /// (it matched on 951 plugins, RL-0015).
    [[nodiscard]] std::vector<LoadOrderEntry> WithImplicitMasters(std::vector<LoadOrderEntry> order, const std::filesystem::path& dataDir,
                                                                  const std::vector<std::string>& creationClub = {});
}
