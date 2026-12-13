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
        std::uint32_t fullOverCapacity = 0;
        std::uint32_t lightOverCapacity = 0;
        std::vector<std::string> warnings;
    };

    /// Reads each active plugin's header from `dataDir`, orders masters before non-masters (stable) and assigns runtime
    /// slots. Unloadable entries are kept, in list order among the non-masters, with no slot.
    [[nodiscard]] Projection ProjectLoadOrder(const std::vector<LoadOrderEntry>& order, const std::filesystem::path& dataDir);
}
