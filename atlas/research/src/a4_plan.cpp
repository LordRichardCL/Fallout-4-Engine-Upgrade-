#include "atlas/research/a4_plan.hpp"

#include "atlas/identity/identity.hpp"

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
            std::vector<std::uint32_t> newLocalIds, named, references;
        };

        // RL-0049: the same plugins with the rule "a record keeps its local ID if it is free". Built with the registry
        // A4 would use, in memory only.
        void MeasureKeptIds(A4Plan& plan, const std::vector<Read>& reads)
        {
            // Plugins that need nothing beyond C1-C3 take their IDs first, then those with dialogue, then the previs
            // candidates, so a plugin that needs more work never costs one that needs less.
            std::vector<std::size_t> groups[3];
            for (std::size_t k = 0; k < plan.sharing.size(); ++k)
            {
                auto& s = plan.sharing[k];
                auto& m = s.keptIds;
                m.needsPrevisTest = s.baseGameCellCandidate;
                // Everything but unreadable files and precombines/previs that sharing would break.
                m.considered = s.read && (m.needsPrevisTest || s.exclusion == A4Exclusion::None || s.exclusion == A4Exclusion::LocalIdNames ||
                                          s.exclusion == A4Exclusion::SharedReferenceOverrides);
                m.needsVoiceHook = s.localIdNamed.dialogue != 0;
                if (m.considered) groups[m.needsPrevisTest ? 2 : m.needsVoiceHook ? 1 : 0].push_back(k);
            }

            identity::Registry registry;
            for (const auto& group : groups)
            {
                std::vector<identity::ShareRequest> requests;
                for (const auto k : group)
                {
                    identity::ShareRequest q{ plan.sharing[k].name, reads[k].named, reads[k].newLocalIds };
                    // Previs lists name references, and the engine looks them up by local ID under every index (RL-0049).
                    if (plan.sharing[k].keptIds.needsPrevisTest)
                        q.mustKeep.insert(q.mustKeep.end(), reads[k].references.begin(), reads[k].references.end());
                    requests.push_back(std::move(q));
                }
                const auto results = registry.Extend(requests);
                for (std::size_t i = 0; i < group.size(); ++i)
                {
                    auto& m = plan.sharing[group[i]].keptIds;
                    m.fits = results[i].accepted;
                    m.refusal = results[i].refusal;
                    if (m.fits) { m.kept = results[i].kept; m.moved = results[i].moved; }
                }
            }

            // Checked against every plugin that fits, so it may ask for the hook when it is not needed, never the reverse.
            for (std::size_t k = 0; k < plan.sharing.size(); ++k)
                for (const auto& [masterIndex, n] : reads[k].refOverrides)
                {
                    if (masterIndex >= reads[k].masters.size()) continue;
                    const auto master = Lower(reads[k].masters[masterIndex]);
                    for (std::size_t j = 0; j < plan.sharing.size(); ++j)
                        if (j != k && plan.sharing[j].keptIds.fits && Lower(plan.sharing[j].name) == master) plan.sharing[k].keptIds.needsReferenceHook = true;
                }

            auto& t = plan.keptIds;
            for (const auto& s : plan.sharing)
            {
                const auto& m = s.keptIds;
                if (!m.considered) continue;
                if (!m.fits) { ++t.clashes; continue; }
                t.kept += m.kept;
                t.moved += m.moved;
                ++t.withPrevisTest;
                if (m.needsPrevisTest) continue;
                ++t.withReferenceHook;
                if (m.needsReferenceHook) continue;
                ++t.withVoiceHook;
                if (!m.needsVoiceHook) ++t.withC1toC3;
            }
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

        // Pass 1: read each plugin; decision 3, unreadable files and local-ID-named records (RL-0046 C) exclude it.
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
                r.masters = sum.header.masters;
                r.refOverrides = std::move(sum.overrideRefsByMaster);
                r.newLocalIds = std::move(sum.newLocalIds);
                r.named = std::move(sum.newNamedLocalIds);
                r.references = std::move(sum.newReferenceLocalIds);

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
                else
                {
                    ++plan.sharableWithC4;
                    if (s.localIdNamed.Any())
                    {
                        const auto& l = s.localIdNamed;
                        std::string what;
                        const auto add = [&](std::uint64_t n, const char* label) {
                            if (n) what += (what.empty() ? "" : ", ") + std::to_string(n) + " " + label;
                        };
                        add(l.npcs, "NPC_ (FaceGen, face textures)");
                        add(l.dialogue, "INFO (voice files)");
                        add(l.staticCollections, "SCOL (collection meshes)");
                        add(l.interiorCells, "interior CELL (cell blocks)");
                        exclude(A4Exclusion::LocalIdNames, "new records named after their local ID, which packing changes: " + what +
                                                               " (RL-0046; needs C4)" + move);
                    }
                }
            }
            else
                exclude(A4Exclusion::Unreadable, "unreadable; Atlas would refuse to share it");
            if (s.baseGameCellCandidate)
            {
                ++plan.baseGameCellCandidates;
                if (!s.localIdNamed.Any()) ++plan.baseGameCellCandidatesWithoutLocalIds;
            }
            plan.sharing.push_back(std::move(s));
            reads.push_back(std::move(r));
        }

        // Pass 2 (RL-0046 B): a plugin that edits placed references of another plugin that still shares is excluded,
        // because both would have the slot's index. Checked once, against the plugins still sharing after pass 1: an
        // exclusion here can make another one here unnecessary, so this may over-exclude (fail closed), never under.
        std::vector<bool> sharesNow(plan.sharing.size());
        for (std::size_t k = 0; k < plan.sharing.size(); ++k) sharesNow[k] = !plan.sharing[k].excluded;
        for (std::size_t k = 0; k < plan.sharing.size(); ++k)
        {
            auto& s = plan.sharing[k];
            for (const auto& [masterIndex, n] : reads[k].refOverrides)
            {
                if (masterIndex >= reads[k].masters.size()) continue;
                const auto& master = reads[k].masters[masterIndex];
                for (std::size_t j = 0; j < plan.sharing.size(); ++j)
                    if (j != k && sharesNow[j] && Lower(plan.sharing[j].name) == Lower(master))
                        s.sharedReferenceOverrides.push_back(master + " (" + std::to_string(n) + ")");
            }
            if (!s.excluded && !s.sharedReferenceOverrides.empty())
            {
                std::string list;
                for (const auto& m : s.sharedReferenceOverrides) list += (list.empty() ? "" : ", ") + m;
                s.excluded = true;
                s.exclusion = A4Exclusion::SharedReferenceOverrides;
                s.exclusionReason = "edits placed references of sharing plugins: " + list +
                                    "; both would have the slot's index (RL-0046; needs C4)" + move;
            }
        }

        // Pass 3: the registry, for the plugins that would share.
        std::uint64_t next = kA4FirstPackedLocal;
        for (std::size_t k = 0; k < plan.sharing.size(); ++k)
        {
            auto& s = plan.sharing[k];
            if (s.excluded) continue;
            auto ids = reads[k].newLocalIds;
            std::sort(ids.begin(), ids.end());
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
            if (ids.size() != reads[k].newLocalIds.size())
                s.problems.push_back(std::to_string(reads[k].newLocalIds.size() - ids.size()) + " duplicate new form IDs");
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
        if (!plan.registryFits) plan.warnings.push_back("the sharing plugins' new records do not fit one slot's 24-bit space");
        MeasureKeptIds(plan, reads);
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
        std::uint32_t counts[7] = {};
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
            const auto& m = s.keptIds;
            if (m.considered && !m.fits) add("                 kept local IDs (RL-0049): no, %s\n", m.refusal.c_str());
            else if (m.considered)
                add("                 kept local IDs (RL-0049): %s%s%s%s, %llu kept, %llu moved\n",
                    m.needsVoiceHook || m.needsReferenceHook || m.needsPrevisTest ? "shares with" : "shares",
                    m.needsVoiceHook ? " the voice hook (L5)" : "", m.needsReferenceHook ? " the reference hook (L10)" : "",
                    m.needsPrevisTest ? " a passed previs test" : "", static_cast<unsigned long long>(m.kept),
                    static_cast<unsigned long long>(m.moved));
        }
        const auto excluded = plan.sharing.size() - counts[0];
        add("\nWould share %zu, excluded %zu: precombines in new cells %u, in override cells only %u, unreadable cells %u, "
            "unreadable file %u, local-ID names %u, edits of shared references %u\n",
            plan.sharing.size() - excluded, excluded, counts[static_cast<int>(A4Exclusion::NewCellPrecombines)],
            counts[static_cast<int>(A4Exclusion::OverrideCellPrecombines)], counts[static_cast<int>(A4Exclusion::UnreadableCells)],
            counts[static_cast<int>(A4Exclusion::Unreadable)], counts[static_cast<int>(A4Exclusion::LocalIdNames)],
            counts[static_cast<int>(A4Exclusion::SharedReferenceOverrides)]);
        add("Would share with C4: %u (C4 not implemented). Fallout4.esm-cell candidates: %u (%u without local-ID records)\n",
            plan.sharableWithC4, plan.baseGameCellCandidates, plan.baseGameCellCandidatesWithoutLocalIds);
        add("If records keep their local IDs (RL-0049): %u would share with C1-C3 alone; %u with the voice hook (L5); %u with the "
            "reference hook (L10) too; %u if the previs test passes; %u with an ID clash\n",
            plan.keptIds.withC1toC3, plan.keptIds.withVoiceHook, plan.keptIds.withReferenceHook, plan.keptIds.withPrevisTest,
            plan.keptIds.clashes);
        add("Registry: %llu records, capacity %llu, fits %s. Nothing is hooked, changed or written.\n",
            static_cast<unsigned long long>(plan.registryRecords), static_cast<unsigned long long>(plan.registryCapacity),
            plan.registryFits ? "yes" : "NO");
        return out;
    }
}
