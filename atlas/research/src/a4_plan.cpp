#include "atlas/research/a4_plan.hpp"

#include <algorithm>
#include <cctype>

namespace atlas::research
{
    namespace
    {
        std::string Lower(std::string s)
        {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }
    }

    A4Plan PlanIndexSharing(const Projection& projection, const std::filesystem::path& dataDir, const A4PlanOptions& options)
    {
        A4Plan plan;
        plan.limit = std::clamp<std::uint32_t>(options.fullLimit, 2, kA4FullLimit);
        plan.simulated = plan.limit != kA4FullLimit;
        plan.slotPlugin = options.slotPlugin;
        if (options.fullLimit != plan.limit)
            plan.warnings.push_back("limit " + std::to_string(options.fullLimit) + " out of range; using " + std::to_string(plan.limit));

        // Full plugins in load order; the slot plugin is taken out and placed explicitly.
        std::vector<const ProjectedPlugin*> full;
        std::optional<std::uint32_t> slotPosition;
        for (const auto& p : projection.plugins)
        {
            if (!p.found || p.light) continue;
            if (Lower(p.name) == Lower(options.slotPlugin))
            {
                slotPosition = static_cast<std::uint32_t>(full.size());
                continue;
            }
            full.push_back(&p);
        }
        plan.slotInstalled = slotPosition.has_value();
        plan.fullPlugins = static_cast<std::uint32_t>(full.size()) + (plan.slotInstalled ? 1u : 0u);
        plan.usable = std::min(plan.limit, kA4HighestUsedIndex + 1);
        plan.needed = plan.fullPlugins > plan.usable;

        if (!plan.needed)
        {
            plan.keep = static_cast<std::uint32_t>(full.size());
            if (plan.slotInstalled) plan.slotIndex = *slotPosition;
            return plan;
        }

        // The slot takes one index below the limit, so limit - 1 real plugins keep theirs and the rest share. Index 0xFD
        // is left unused (RL-0045): with the real limit, 252 plugins keep 0x00-0xFB and the slot takes 0xFC. Either way
        // the kept plugins and the slot fill indices 0..keep exactly.
        plan.keep = plan.usable - 1;
        if (plan.usable < plan.limit)
            plan.warnings.push_back("index FD is left unused: previs culling uses it for the engine's runtime precombined meshes "
                                    "(RL-0045), so " + std::to_string(plan.keep) + " plugins keep their index, not " +
                                    std::to_string(plan.limit - 1) + ", and sharing starts at " + std::to_string(plan.usable + 1) +
                                    " full plugins");
        const bool slotUsable = plan.slotInstalled && *slotPosition <= plan.keep;
        if (plan.slotInstalled && !slotUsable)
            plan.warnings.push_back(options.slotPlugin + " is at full position " + std::to_string(*slotPosition) +
                                    "; it must load at position " + std::to_string(plan.keep) + " or earlier (planned there instead)");
        plan.slotIndex = slotUsable ? *slotPosition : plan.keep;

        std::vector<std::string> sharingNames;
        for (std::size_t i = plan.keep; i < full.size(); ++i) sharingNames.push_back(Lower(full[i]->name));

        std::uint64_t next = kA4FirstPackedLocal;
        for (std::size_t i = plan.keep; i < full.size(); ++i)
        {
            const auto& p = *full[i];
            A4SharingPlugin s;
            s.name = p.name;
            // Position as the engine sees it today, with the slot (if installed) counted where it is.
            const auto position = static_cast<std::uint32_t>(i) + (plan.slotInstalled && *slotPosition <= i ? 1u : 0u);
            s.position = position;
            s.indexToday = position & 0xFF;

            ReadOptions ro;
            ro.collectNewLocalIds = true;
            ro.scanCells = true;
            auto read = ReadPlugin(dataDir / p.name, ro);
            s.problems = std::move(read.problems);
            if (read.summary)
            {
                const auto& sum = *read.summary;
                s.read = true;
                s.newRecords = sum.newRecords;
                s.overrideRecords = sum.overrideRecords;
                s.compressedRecords = sum.compressedRecords;
                s.newCells = sum.newCells;
                s.overrideCells = sum.overrideCells;
                s.compressedCells = sum.compressedCells;
                s.uncheckedCells = sum.uncheckedCells;
                for (const auto& m : sum.header.masters)
                    if (std::find(sharingNames.begin(), sharingNames.end(), Lower(m)) != sharingNames.end()) s.sharingMasters.push_back(m);

                // Decision 3: any precombine/previs data excludes the plugin. The reason says which kind of cell, because
                // they differ: a new cell's files are named after this plugin (they would have to move to the slot's
                // name), an override's are named after the master. Cells that could not be read exclude it too.
                const std::string move = ": move it before full position " + std::to_string(plan.keep);
                if (s.newCells.Any())
                {
                    s.excluded = true;
                    s.exclusionReason = "precombines/previs in new cells it defines" + move;
                }
                else if (s.overrideCells.Any())
                {
                    s.excluded = true;
                    s.exclusionReason = "precombines/previs in override cells only (none in new cells)" + move;
                }
                else if (s.uncheckedCells)
                {
                    s.excluded = true;
                    s.exclusionReason = std::to_string(s.uncheckedCells) + " CELL record(s) could not be read, so precombines are not ruled out" + move;
                }
                else
                {
                    auto ids = sum.newLocalIds;
                    std::sort(ids.begin(), ids.end());
                    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
                    if (ids.size() != sum.newLocalIds.size())
                        s.problems.push_back(std::to_string(sum.newLocalIds.size() - ids.size()) + " duplicate new form IDs");
                    for (const auto id : ids)
                    {
                        if (next >= kA4ReservedLocal) { plan.registryFits = false; break; }
                        const auto packed = static_cast<std::uint32_t>(next++);
                        if (!s.packedFirst) s.packedFirst = packed;
                        s.packedLast = packed;
                        if (s.sample.size() < options.sampleAssignments) s.sample.push_back({ id, packed });
                    }
                    plan.registryRecords += ids.size();
                }
            }
            else
            {
                s.excluded = true;
                s.exclusionReason = "unreadable; Atlas would refuse to share it";
            }
            plan.sharing.push_back(std::move(s));
        }
        if (!plan.registryFits) plan.warnings.push_back("the sharing plugins' new records do not fit one slot's 24-bit space");
        return plan;
    }
}
