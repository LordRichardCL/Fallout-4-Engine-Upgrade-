#pragma once
// Atlas.Research: offline projection of how a load order maps onto runtime plugin indices.
//
// MODEL STATUS: the assignment rules (full plugins take 0x00.., light plugins take FE:000..; masters load
// before non-masters; .esl implies light; .esm/.esl imply master) are the DOCUMENTED model from F4SE 0.6.23,
// CommonLibF4 and libloadorder/LOOT. Atlas has not yet verified them inside the engine; the projection says
// what the model predicts so it can be compared with Atlas.Diagnostics runtime logs later.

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

    /// Reads each active plugin's header from `dataDir` and assigns runtime slots under the documented model.
    [[nodiscard]] Projection ProjectLoadOrder(const std::vector<LoadOrderEntry>& order, const std::filesystem::path& dataDir);
}
