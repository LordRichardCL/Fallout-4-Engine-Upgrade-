#include "atlas/pluginmanager/observer.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>

namespace atlas::pluginmanager
{
    namespace
    {
        std::string Lower(std::string s)
        {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }

        template <class T>
        bool ReadValue(const MemoryReader& m, std::uint64_t address, T& out) { return m.Read(address, &out, sizeof(T)); }

        void ReadArray(const MemoryReader& m, std::uint64_t dataHandler, std::uint64_t arrayOffset, bool light,
                       const EngineLayout& layout, ObservedState& state)
        {
            const char* which = light ? "smallFiles" : "files";
            std::uint64_t data = 0;
            std::uint32_t size = 0;
            if (!ReadValue(m, dataHandler + arrayOffset + layout.arrayData, data) ||
                !ReadValue(m, dataHandler + arrayOffset + layout.arraySize, size))
            {
                state.problems.push_back(std::string(which) + ": array header unreadable");
                return;
            }
            if (size > layout.maxEntries)
            {
                state.problems.push_back(std::string(which) + ": implausible size " + std::to_string(size) + " (layout may be wrong)");
                return;
            }
            if (size > 0 && data == 0)
            {
                state.problems.push_back(std::string(which) + ": null data pointer with size " + std::to_string(size));
                return;
            }
            for (std::uint32_t i = 0; i < size; ++i)
            {
                std::uint64_t file = 0;
                if (!ReadValue(m, data + 8ull * i, file) || file == 0)
                {
                    state.problems.push_back(std::string(which) + "[" + std::to_string(i) + "]: unreadable or null TESFile pointer");
                    continue;
                }
                ObservedFile f;
                f.position = i;
                f.light = light;
                std::vector<char> name(layout.fileNameCapacity, '\0');
                const bool ok = m.Read(file + layout.fileName, name.data(), name.size()) &&
                                ReadValue(m, file + layout.fileRecordFlags, f.recordFlags) &&
                                ReadValue(m, file + layout.fileCompileIndex, f.compileIndex) &&
                                ReadValue(m, file + layout.fileSmallIndex, f.smallFileCompileIndex);
                if (!ok)
                {
                    state.problems.push_back(std::string(which) + "[" + std::to_string(i) + "]: TESFile fields unreadable");
                    continue;
                }
                const auto end = std::find(name.begin(), name.end(), '\0');
                if (end == name.end() || end == name.begin() ||
                    std::any_of(name.begin(), end, [](char c) { return static_cast<unsigned char>(c) < 0x20; }))
                {
                    state.problems.push_back(std::string(which) + "[" + std::to_string(i) + "]: implausible file name (layout may be wrong)");
                    continue;
                }
                f.name.assign(name.begin(), end);
                (light ? state.light : state.full).push_back(std::move(f));
            }
        }
    }

    ObservedState ReadLoadedFiles(const MemoryReader& memory, std::uint64_t dataHandler, const EngineLayout& layout)
    {
        ObservedState state;
        if (dataHandler == 0)
        {
            state.problems.push_back("TESDataHandler pointer is null (data not loaded yet?)");
            return state;
        }
        ReadArray(memory, dataHandler, layout.filesArray, false, layout, state);
        ReadArray(memory, dataHandler, layout.smallFilesArray, true, layout, state);

        // Cross-checks against the documented model; reported, never "fixed".
        for (const auto& f : state.full)
            if (f.compileIndex != f.position)
                state.problems.push_back(f.name + ": compileIndex " + std::to_string(f.compileIndex) +
                                         " differs from its position " + std::to_string(f.position) + " in files");
        for (const auto& f : state.light)
            if (f.smallFileCompileIndex != f.position)
                state.problems.push_back(f.name + ": smallFileCompileIndex differs from its position " + std::to_string(f.position));
        return state;
    }

    FileListState ReadFileList(const MemoryReader& memory, std::uint64_t dataHandler, const EngineLayout& layout)
    {
        FileListState state;
        if (dataHandler == 0)
        {
            state.problems.push_back("TESDataHandler pointer is null");
            return state;
        }
        std::uint64_t node = dataHandler + layout.fileList;   // the head node is stored inline
        std::uint32_t visited = 0;
        while (node != 0)
        {
            if (++visited > layout.maxListNodes)
            {
                state.problems.push_back("more than " + std::to_string(layout.maxListNodes) + " list nodes (cyclic list or wrong layout); stopped");
                break;
            }
            std::uint64_t item = 0, next = 0;
            if (!ReadValue(memory, node + layout.listItem, item) || !ReadValue(memory, node + layout.listNext, next))
            {
                state.problems.push_back("list node " + std::to_string(visited - 1) + " unreadable");
                break;
            }
            if (item != 0)   // an empty list keeps a head node with a null item
            {
                ListedFile f;
                std::vector<char> name(layout.fileNameCapacity, '\0');
                const bool ok = memory.Read(item + layout.fileName, name.data(), name.size()) &&
                                ReadValue(memory, item + layout.fileRecordFlags, f.recordFlags) &&
                                ReadValue(memory, item + layout.fileCompileIndex, f.compileIndex) &&
                                ReadValue(memory, item + layout.fileSmallIndex, f.smallFileCompileIndex);
                const auto end = std::find(name.begin(), name.end(), '\0');
                if (!ok || end == name.end() || end == name.begin() ||
                    std::any_of(name.begin(), end, [](char c) { return static_cast<unsigned char>(c) < 0x20; }))
                {
                    state.problems.push_back("list node " + std::to_string(visited - 1) + ": TESFile unreadable or implausible (layout may be wrong)");
                    break;
                }
                f.name.assign(name.begin(), end);
                state.files.push_back(std::move(f));
            }
            node = next;
        }
        return state;
    }

    FileListReport CompareFileList(const FileListState& list, const ObservedState& arrays, std::size_t maxDifferences)
    {
        FileListReport r;
        r.listed = static_cast<std::uint32_t>(list.files.size());
        std::vector<std::string> full, light;
        bool lightSeen = false;
        r.fullBeforeLight = true;
        for (const auto& f : list.files)
        {
            if (!f.Active()) continue;
            ++r.active;
            // A full plugin at FD that only happens to have the flag is in the files array, so it is compared as usual.
            if (f.Medium() && std::none_of(arrays.full.begin(), arrays.full.end(), [&](const auto& o) { return Lower(o.name) == Lower(f.name); }))
            {
                ++r.activeMedium;
                continue;
            }
            if (f.Light())
            {
                ++r.activeLight;
                light.push_back(Lower(f.name));
                lightSeen = true;
            }
            else
            {
                ++r.activeFull;
                full.push_back(Lower(f.name));
                ++r.fullSmallIndexValues[f.smallFileCompileIndex];
                if (lightSeen) r.fullBeforeLight = false;
            }
        }
        auto compare = [&](const std::vector<std::string>& listed, const std::vector<ObservedFile>& array, const char* which) {
            bool same = listed.size() == array.size();
            const auto n = std::min(listed.size(), array.size());
            for (std::size_t i = 0; i < n; ++i)
                if (listed[i] != Lower(array[i].name))
                {
                    same = false;
                    if (r.differences.size() < maxDifferences)
                        r.differences.push_back(std::string(which) + " position " + std::to_string(i) + ": list has " + listed[i] +
                                                ", array has " + Lower(array[i].name));
                }
            if (listed.size() != array.size() && r.differences.size() < maxDifferences)
                r.differences.push_back(std::string(which) + ": list has " + std::to_string(listed.size()) + " active, array has " +
                                        std::to_string(array.size()));
            return same;
        };
        r.fullOrderMatches = compare(full, arrays.full, "full");
        r.lightOrderMatches = compare(light, arrays.light, "light");
        return r;
    }

    LimitCheck CheckLimits(const ObservedState& observed)
    {
        LimitCheck check;
        auto countOf = [](const std::vector<ObservedFile>& files) {
            std::uint32_t n = static_cast<std::uint32_t>(files.size());
            for (const auto& f : files) n = std::max(n, f.position + 1);   // an unreadable entry still takes a position
            return n;
        };
        auto nameAt = [](const std::vector<ObservedFile>& files, std::uint32_t position) -> std::string {
            for (const auto& f : files)
                if (f.position == position) return f.name;
            return "the file at position " + std::to_string(position);
        };
        check.fullCount = countOf(observed.full);
        check.lightCount = countOf(observed.light);
        check.fullOver = check.fullCount > kMaxFullPlugins;
        check.lightOver = check.lightCount > kMaxLightPlugins;

        for (const auto& f : observed.full)
            if ((f.position & 0xFF) == formid::kPrevisCombinedPrefix)
                check.previsIndex.push_back({ f.name, false, f.position, SlotText(false, formid::kPrevisCombinedPrefix),
                                              "the runtime precombined meshes of previs culling" });
        for (const auto& f : observed.full)
        {
            if (f.position < kMaxFullPlugins) continue;
            LimitFinding finding{ f.name, false, f.position, SlotText(false, f.position & 0xFF), {} };
            const auto slot = f.position & 0xFF;
            if (slot == 0xFE) finding.collidesWith = "the light-plugin prefix FE (its forms would be read as light-plugin forms)";
            else if (slot == 0xFF) finding.collidesWith = "the runtime prefix FF (its forms would be read as forms created in game)";
            else finding.collidesWith = nameAt(observed.full, slot);
            check.overLimit.push_back(std::move(finding));
        }
        for (const auto& f : observed.light)
        {
            if (f.position < kMaxLightPlugins) continue;
            const auto slot = f.position & 0xFFF;
            check.overLimit.push_back({ f.name, true, f.position, SlotText(true, slot), nameAt(observed.light, slot) });
        }
        return check;
    }

    std::string SlotText(bool light, std::uint32_t index)
    {
        char buf[16];
        if (light) std::snprintf(buf, sizeof buf, "FE:%03X", index);
        else std::snprintf(buf, sizeof buf, "0x%02X", index);
        return buf;
    }

    Comparison Compare(const research::Projection& predicted, const ObservedState& observed)
    {
        Comparison c;
        std::map<std::string, std::string> observedSlots;   // lower-case name -> slot
        std::map<std::string, std::string> displayNames;
        for (const auto* list : { &observed.full, &observed.light })
            for (const auto& f : *list)
            {
                const auto key = Lower(f.name);
                observedSlots[key] = SlotText(f.light, f.light ? f.smallFileCompileIndex : f.compileIndex);
                displayNames[key] = f.name;
            }

        std::map<std::string, bool> seen;
        for (const auto& p : predicted.plugins)
        {
            const auto key = Lower(p.name);
            ComparisonLine line;
            line.name = p.name;
            line.predicted = p.slot ? SlotText(p.slot->light, p.slot->index) : "-";
            const auto it = observedSlots.find(key);
            line.observed = it == observedSlots.end() ? "-" : it->second;
            line.match = line.predicted == line.observed;
            if (it == observedSlots.end()) ++c.onlyPredicted;
            else if (line.match) ++c.matches;
            else ++c.mismatches;
            seen[key] = true;
            c.lines.push_back(std::move(line));
        }
        for (const auto& [key, slot] : observedSlots)
        {
            if (seen.count(key)) continue;
            c.lines.push_back({ displayNames[key], "-", slot, false });
            ++c.onlyObserved;
        }
        return c;
    }
}
