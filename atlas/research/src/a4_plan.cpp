#include "atlas/research/a4_plan.hpp"

#include <algorithm>
#include <cstdio>
#include <cctype>
#include <map>

namespace atlas::research
{
    namespace
    {
        std::string Lower(std::string s)
        {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }

        /// What the plan needs from one sharing plugin's file.
        struct Read
        {
            std::vector<std::string> masters;
            std::map<std::uint32_t, std::uint64_t> refOverrides;
            std::vector<std::uint32_t> newLocalIds, named, references, parents;
        };

        std::string Join(const std::vector<std::string>& items)
        {
            std::string out;
            for (const auto& i : items) out += (out.empty() ? "" : ", ") + i;
            return out;
        }

        // Decision 5 (RL-0049): a record keeps its local ID in the slot if it is free. Built with the registry A4 would
        // use, in memory only. Decides which of the plugins that passed the file and precombine checks would share.
        void AssignIds(A4Plan& plan, std::vector<Read>& reads, const A4PlanOptions& options, const std::string& move)
        {
            const auto considered = [](const A4SharingPlugin& s) { return s.exclusion == A4Exclusion::None || s.baseGameCellCandidate; };
            const auto editsReferencesOf = [&](std::size_t k, auto&& accept) {
                std::vector<std::string> found;
                for (const auto& [masterIndex, n] : reads[k].refOverrides)
                {
                    if (masterIndex >= reads[k].masters.size()) continue;
                    const auto& master = reads[k].masters[masterIndex];
                    for (std::size_t j = 0; j < plan.sharing.size(); ++j)
                        if (j != k && accept(plan.sharing[j]) && Lower(plan.sharing[j].name) == Lower(master))
                            found.push_back(master + " (" + std::to_string(n) + ")");
                }
                return found;
            };

            // Plugins that need nothing beyond C1-C3 take their IDs first, then those that need a hook, then the previs
            // candidates, so a plugin that needs more work never costs one that needs less.
            std::vector<std::size_t> groups[3];
            for (std::size_t k = 0; k < plan.sharing.size(); ++k)
            {
                auto& s = plan.sharing[k];
                if (!considered(s)) continue;
                s.needsVoiceHook = s.localIdNamed.dialogue != 0;
                const bool hook = s.needsVoiceHook || !editsReferencesOf(k, considered).empty();
                groups[s.baseGameCellCandidate ? 2 : hook ? 1 : 0].push_back(k);
            }

            identity::Registry registry;
            for (const auto& group : groups)
            {
                std::vector<identity::ShareRequest> requests;
                for (const auto k : group)
                {
                    identity::ShareRequest q{ plan.sharing[k].name, reads[k].named, reads[k].newLocalIds };
                    // Read again by local ID during play (RL-0050). Previs lists also name references by it (RL-0049).
                    q.mustKeep.insert(q.mustKeep.end(), reads[k].parents.begin(), reads[k].parents.end());
                    q.mustKeep.insert(q.mustKeep.end(), reads[k].references.begin(), reads[k].references.end());
                    requests.push_back(std::move(q));
                }
                const auto results = registry.Extend(requests);
                for (std::size_t i = 0; i < group.size(); ++i)
                {
                    auto& s = plan.sharing[group[i]];
                    s.idsFit = results[i].accepted;
                    s.idClash = results[i].refusal;
                    if (!s.idsFit && !results[i].conflict) plan.registryFits = false;
                    if (s.idsFit) { s.idsKept = results[i].kept; s.idsMoved = results[i].moved; }
                }
            }

            // Which clashes two more hooks would resolve: the same plugins again, but only records with files or cell blocks
            // named after the ID must keep it. (A previs candidate's references must keep theirs in any case.)
            identity::Registry withFindHooks;
            for (const auto& group : groups)
            {
                std::vector<identity::ShareRequest> requests;
                for (const auto k : group)
                {
                    identity::ShareRequest q{ plan.sharing[k].name, reads[k].named, reads[k].newLocalIds };
                    if (plan.sharing[k].baseGameCellCandidate)
                        q.mustKeep.insert(q.mustKeep.end(), reads[k].references.begin(), reads[k].references.end());
                    requests.push_back(std::move(q));
                }
                const auto results = withFindHooks.Extend(requests);
                for (std::size_t i = 0; i < group.size(); ++i)
                    if (auto& s = plan.sharing[group[i]]; !s.idsFit) s.clashNeedsOnlyFindHooks = results[i].accepted;
            }

            const auto fits = [](const A4SharingPlugin& s) { return s.idsFit; };
            for (std::size_t k = 0; k < plan.sharing.size(); ++k)
            {
                auto& s = plan.sharing[k];
                if (!considered(s)) continue;
                // RL-0046 B: both would have the slot's index. Checked against every plugin whose IDs fit, also one that
                // waits for a hook itself, so this may exclude more than needed (fail closed), never less.
                s.sharedReferenceOverrides = editsReferencesOf(k, fits);
                s.needsReferenceHook = !s.sharedReferenceOverrides.empty();
                const auto exclude = [&](A4Exclusion why, std::string reason) {
                    s.excluded = true;
                    s.exclusion = why;
                    s.exclusionReason = std::move(reason) + move;
                };
                if (s.exclusion == A4Exclusion::None)
                {
                    if (!s.idsFit) exclude(A4Exclusion::LocalIdClash, "ID clash (decision 5): " + s.idClash);
                    else if (s.needsVoiceHook)
                        exclude(A4Exclusion::NeedsVoiceHook, std::to_string(s.localIdNamed.dialogue) + " INFO (voice files): the voice folder is found by index byte, "
                                                             "which needs a hook that does not exist yet (C4 L5)");
                    else if (s.needsReferenceHook)
                        exclude(A4Exclusion::NeedsReferenceHook, "edits placed references of sharing plugins: " + Join(s.sharedReferenceOverrides) +
                                                                 "; both would have the slot's index, which needs a hook that does not exist yet (C4 L10)");
                }

                auto& t = plan.totals;
                if (!s.idsFit)
                {
                    ++t.clashes;
                    if (s.clashNeedsOnlyFindHooks) ++t.clashesOnlyFind;
                    continue;
                }
                ++t.withPrevisTest;
                if (!s.baseGameCellCandidate)
                {
                    ++t.withReferenceHook;
                    if (!s.needsReferenceHook) ++t.withVoiceHook;
                    if (!s.needsReferenceHook && !s.needsVoiceHook) ++t.withC1toC3;
                }

                auto& ids = reads[k].newLocalIds;
                std::sort(ids.begin(), ids.end());
                const auto unique = static_cast<std::size_t>(std::unique(ids.begin(), ids.end()) - ids.begin());
                if (unique != ids.size()) s.problems.push_back(std::to_string(ids.size() - unique) + " duplicate new form IDs");
                ids.resize(unique);
                if (!s.excluded)
                {
                    plan.registryRecords += s.idsKept + s.idsMoved;
                    plan.registryMoved += s.idsMoved;
                }
                // Sample the moved records first: they are the ones whose ID in game differs from the file's.
                for (const bool moved : { true, false })
                    for (const auto id : ids)
                    {
                        if (s.sample.size() >= options.sampleAssignments) break;
                        if (const auto packed = registry.Packed(s.name, id); packed && (*packed != id) == moved) s.sample.push_back({ id, *packed });
                    }
            }
            if (!plan.registryFits) plan.warnings.push_back("the sharing plugins' new records do not fit one slot's 24-bit space");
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

        if (projection.mediumModInstalled)
            plan.warnings.push_back("MediumMasters.dll is installed: it patches the same game functions as A4 (RL-0050), so the two cannot run together");

        // Full plugins in load order; the slot plugin is taken out and placed explicitly.
        std::vector<const ProjectedPlugin*> full;
        std::optional<std::uint32_t> slotPosition;
        for (const auto& p : projection.plugins)
        {
            if (!p.found || p.light || p.medium) continue;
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
        plan.savedFullCountToday = plan.fullPlugins & 0xFFu;   // SavePluginList writes (uint8)files.size (RL-0047 D)
        plan.savedFullCountWithC3 = plan.savedFullCountToday;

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
        plan.savedFullCountWithC3 = plan.keep + 1;   // the kept plugins and the slot: files[0..keep]

        std::vector<std::string> sharingNames;
        for (std::size_t i = plan.keep; i < full.size(); ++i) sharingNames.push_back(Lower(full[i]->name));

        // Read each plugin; unreadable files and decision 3 exclude it here, its IDs and missing hooks in AssignIds.
        const std::string move = ": move it before full position " + std::to_string(plan.keep);
        std::vector<Read> reads;
        for (std::size_t i = plan.keep; i < full.size(); ++i)
        {
            const auto& p = *full[i];
            A4SharingPlugin s;
            s.name = p.name;
            // Position as the engine sees it today, with the slot (if installed) counted where it is.
            const auto position = static_cast<std::uint32_t>(i) + (plan.slotInstalled && *slotPosition <= i ? 1u : 0u);
            s.position = position;
            s.indexToday = position & 0xFF;
            const auto exclude = [&](A4Exclusion why, std::string reason) {
                s.excluded = true;
                s.exclusion = why;
                s.exclusionReason = std::move(reason);
            };

            ReadOptions ro;
            ro.collectNewLocalIds = true;
            ro.scanCells = true;
            auto read = ReadPlugin(dataDir / p.name, ro);
            s.problems = std::move(read.problems);
            Read r;
            if (read.summary)
            {
                auto& sum = *read.summary;
                s.read = true;
                s.newRecords = sum.newRecords;
                s.overrideRecords = sum.overrideRecords;
                s.compressedRecords = sum.compressedRecords;
                s.newCells = sum.newCells;
                s.overrideCells = sum.overrideCells;
                if (!sum.header.masters.empty() && Lower(sum.header.masters[0]) == "fallout4.esm")
                    s.overrideCellsOfBaseGame = sum.overrideCellsOfFirstMaster;
                s.compressedCells = sum.compressedCells;
                s.uncheckedCells = sum.uncheckedCells;
                for (const auto& m : sum.header.masters)
                    if (std::find(sharingNames.begin(), sharingNames.end(), Lower(m)) != sharingNames.end()) s.sharingMasters.push_back(m);
                const auto count = [&](const char* type) {
                    const auto it = sum.newRecordsByType.find(type);
                    return it == sum.newRecordsByType.end() ? std::uint64_t{ 0 } : it->second;
                };
                s.localIdNamed.npcs = count("NPC_");
                s.localIdNamed.dialogue = count("INFO");
                s.localIdNamed.staticCollections = count("SCOL");
                s.localIdNamed.interiorCells = sum.newCells.interior;
                s.localIdNamed.cells = count("CELL");
                s.localIdNamed.worldspaces = count("WRLD");
                s.localIdNamed.quests = count("QUST");
                s.localIdNamed.topics = count("DIAL");
                s.localIdNamed.references = sum.newReferenceLocalIds.size();
                s.medium = CheckMedium(sum);
                if (s.medium.fit == MediumFit::FlagOnly || s.medium.fit == MediumFit::AlreadyMedium) ++plan.totals.mediumAsIs;
                if (s.medium.fit == MediumFit::Renumber) ++plan.totals.mediumRenumber;
                r.masters = sum.header.masters;
                r.refOverrides = std::move(sum.overrideRefsByMaster);
                r.newLocalIds = std::move(sum.newLocalIds);
                r.named = std::move(sum.newNamedLocalIds);
                r.references = std::move(sum.newReferenceLocalIds);
                r.parents = std::move(sum.newParentLocalIds);

                // Decision 3: any precombine/previs data excludes the plugin. The reason says which kind of cell, because
                // they differ: a new cell's files are named after this plugin (they would have to move to the slot's
                // name), an override's are named after the master. Cells that could not be read exclude it too.
                if (!sum.complete)
                    exclude(A4Exclusion::Unreadable, "the file could not be read to its end (see the read problem), so precombines are not ruled out");
                else if (s.newCells.Any())
                    exclude(A4Exclusion::NewCellPrecombines, "precombines/previs in new cells it defines" + move);
                else if (s.overrideCells.Any())
                {
                    const auto& all = s.overrideCells;
                    const auto& base = s.overrideCellsOfBaseGame;
                    s.baseGameCellCandidate = !s.uncheckedCells && base.precombine == all.precombine && base.previs == all.previs;
                    exclude(A4Exclusion::OverrideCellPrecombines,
                            std::string("precombines/previs in override cells only (none in new cells)") +
                                (s.baseGameCellCandidate ? ", all of them Fallout4.esm cells (candidate RL-0047 E, not yet allowed)" : "") + move);
                }
                else if (s.uncheckedCells)
                    exclude(A4Exclusion::UnreadableCells, std::to_string(s.uncheckedCells) + " CELL record(s) could not be read, so precombines are not ruled out" + move);
            }
            else
                exclude(A4Exclusion::Unreadable, "unreadable; Atlas would refuse to share it");
            if (s.baseGameCellCandidate) ++plan.baseGameCellCandidates;
            plan.sharing.push_back(std::move(s));
            reads.push_back(std::move(r));
        }

        AssignIds(plan, reads, options, move);
        return plan;
    }

    std::string FormatA4Plan(const A4Plan& plan)
    {
        std::string out;
        char line[512];
        const auto add = [&](const char* fmt, auto... args) {
            std::snprintf(line, sizeof line, fmt, args...);
            out += line;
        };
        add("A4 dry run (offline, read-only): %u full plugins, limit %u (%s), usable %u\n", plan.fullPlugins, plan.limit,
            plan.simulated ? "SIMULATED" : "real", plan.usable);
        for (const auto& w : plan.warnings) add("WARNING: %s\n", w.c_str());
        if (!plan.needed)
        {
            add("Sharing not needed: %u full indices free.\n", plan.usable - plan.fullPlugins);
            return out;
        }
        add("Slot %s at index %02X (%s); %u plugins keep their index\n", plan.slotPlugin.c_str(), *plan.slotIndex,
            plan.slotInstalled ? "installed" : "would be added", plan.keep);
        add("Save plugin list (C3): the save stores %u of %u full plugin names today; %u with C3\n\n", plan.savedFullCountToday,
            plan.fullPlugins, plan.savedFullCountWithC3);
        add("%-4s %-5s %-7s %6s %6s %5s %5s %5s %5s  %s\n", "pos", "today", "status", "new", "ovr", "NPC_", "INFO", "SCOL", "int", "plugin");
        std::uint32_t counts[static_cast<int>(A4Exclusion::NeedsReferenceHook) + 1] = {};
        for (const auto& s : plan.sharing)
        {
            ++counts[static_cast<int>(s.exclusion)];
            const auto& l = s.localIdNamed;
            add("%-4u %-5.2X %-7s %6llu %6llu %5llu %5llu %5llu %5llu  %s\n", s.position, s.indexToday, s.excluded ? "EXCL" : "share",
                static_cast<unsigned long long>(s.newRecords), static_cast<unsigned long long>(s.overrideRecords),
                static_cast<unsigned long long>(l.npcs), static_cast<unsigned long long>(l.dialogue),
                static_cast<unsigned long long>(l.staticCollections), static_cast<unsigned long long>(l.interiorCells), s.name.c_str());
            if (s.excluded) add("                 %s\n", s.exclusionReason.c_str());
            if (s.baseGameCellCandidate) out += "                 candidate (RL-0047 E): precombines only in Fallout4.esm cells\n";
            if (s.idsFit)
                add("                 IDs: %llu kept, %llu moved\n", static_cast<unsigned long long>(s.idsKept), static_cast<unsigned long long>(s.idsMoved));
            else if (s.baseGameCellCandidate) add("                 but an ID clash: %s\n", s.idClash.c_str());
            if (s.clashNeedsOnlyFindHooks) out += "                 the clash would go with the hooks L11 and L12\n";
            if (s.read) out += "                 medium format: " + Describe(s.medium) + "\n";
        }
        const auto excluded = plan.sharing.size() - counts[0];
        add("\nWould share %zu, excluded %zu: precombines in new cells %u, in override cells only %u, unreadable cells %u, "
            "unreadable file %u, ID clash %u, dialogue (needs L5) %u, edits of shared references (needs L10) %u\n",
            plan.sharing.size() - excluded, excluded, counts[static_cast<int>(A4Exclusion::NewCellPrecombines)],
            counts[static_cast<int>(A4Exclusion::OverrideCellPrecombines)], counts[static_cast<int>(A4Exclusion::UnreadableCells)],
            counts[static_cast<int>(A4Exclusion::Unreadable)], counts[static_cast<int>(A4Exclusion::LocalIdClash)],
            counts[static_cast<int>(A4Exclusion::NeedsVoiceHook)], counts[static_cast<int>(A4Exclusion::NeedsReferenceHook)]);
        add("Would share: %u now; %u with the voice hook (L5); %u with the reference hook (L10) too; %u if the previs test passes "
            "(%u Fallout4.esm-cell candidates). ID clashes: %u\n",
            plan.totals.withC1toC3, plan.totals.withVoiceHook, plan.totals.withReferenceHook, plan.totals.withPrevisTest,
            plan.baseGameCellCandidates, plan.totals.clashes);
        add("Of the clashes, %u would go with the hooks L11 and L12.\n", plan.totals.clashesOnlyFind);
        add("Medium format (RL-0050), for the same %zu plugins: %u fit as they are, %u after new IDs.\n", plan.sharing.size(),
            plan.totals.mediumAsIs, plan.totals.mediumRenumber);
        add("Registry: %llu records (%llu moved), capacity %llu, fits %s. Nothing is hooked, changed or written.\n",
            static_cast<unsigned long long>(plan.registryRecords), static_cast<unsigned long long>(plan.registryMoved), static_cast<unsigned long long>(plan.registryCapacity),
            plan.registryFits ? "yes" : "NO");
        return out;
    }
}
