#include "atlas/research/load_order.hpp"
#include "atlas/research/medium.hpp"

#include <algorithm>
#include <cstdio>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <istream>
#include <map>

namespace atlas::research
{
    namespace
    {
        std::string Trim(const std::string& s)
        {
            const auto b = s.find_first_not_of(" \t\r\n");
            if (b == std::string::npos) return {};
            const auto e = s.find_last_not_of(" \t\r\n");
            return s.substr(b, e - b + 1);
        }

        std::string Lower(std::string s)
        {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }
    }

    std::vector<LoadOrderEntry> ParseLoadOrder(std::istream& in, bool starMarksActive)
    {
        std::vector<LoadOrderEntry> out;
        std::string line;
        bool first = true;
        while (std::getline(in, line))
        {
            if (first && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF)
                line = line.substr(3);
            first = false;
            line = Trim(line);
            if (line.empty() || line[0] == '#') continue;
            LoadOrderEntry e;
            if (line[0] == '*')
            {
                e.active = true;
                e.name = Trim(line.substr(1));
            }
            else
            {
                e.active = !starMarksActive;
                e.name = line;
            }
            if (!e.name.empty()) out.push_back(std::move(e));
        }
        return out;
    }

    bool MediumModInstalled(const std::filesystem::path& dataDir)
    {
        std::error_code ec;
        return std::filesystem::exists(dataDir / "F4SE" / "Plugins" / "MediumMasters.dll", ec);
    }

    Projection ProjectLoadOrder(const std::vector<LoadOrderEntry>& order, const std::filesystem::path& dataDir)
    {
        Projection p;
        p.mediumModInstalled = MediumModInstalled(dataDir);

        // Pass 1: read every active plugin's header, in list order.
        std::vector<ProjectedPlugin> listed;
        bool seenNonMaster = false;
        for (const auto& entry : order)
        {
            if (!entry.active) continue;
            ProjectedPlugin pp;
            pp.name = entry.name;
            const auto read = ReadPlugin(dataDir / entry.name, /*headerOnly=*/true);
            if (!read.summary)
            {
                pp.notes.push_back("not loadable: " + (read.problems.empty() ? std::string("unknown") : read.problems.front()));
                p.warnings.push_back(entry.name + ": not found or not a plugin; the engine would skip it");
            }
            else
            {
                pp.found = true;
                pp.summary = read.summary;
                pp.light = read.summary->IsLight();
                pp.master = read.summary->IsMaster();
                if (pp.master && seenNonMaster)
                    pp.notes.push_back("master listed after a non-master: moved into the master block (observed in-engine, RL-0014)");
                if (!pp.master) seenNonMaster = true;
            }
            listed.push_back(std::move(pp));
        }

        // Masters (ESM flag, or .esm/.esl) load before non-masters, each group keeping its list order. OBSERVED in the
        // 1.10.163 engine (RL-0014): this stable partition reproduced all 951 assigned indices of a real load order.
        std::stable_partition(listed.begin(), listed.end(), [](const ProjectedPlugin& pp) { return pp.found && pp.master; });

        // Pass 2: master checks and slots in load order.
        std::map<std::string, std::size_t> positionByName;   // lower-case name -> index in p.plugins
        std::uint32_t nextFull = 0;
        std::uint32_t nextLight = 0;
        for (auto& pp : listed)
        {
            if (!pp.found) { p.plugins.push_back(std::move(pp)); continue; }
            for (const auto& m : pp.summary->header.masters)
            {
                if (positionByName.find(Lower(m)) == positionByName.end())
                {
                    pp.notes.push_back("master '" + m + "' is missing, inactive or ordered after this plugin");
                    p.warnings.push_back(pp.name + ": master '" + m + "' is not loaded before it");
                }
            }

            if (pp.summary->IsMedium())
            {
                // The mod's rules (RL-0050): a next object ID above 010000, or a 257th medium plugin, loads as a full one.
                const auto next = pp.summary->header.nextObjectId & 0xFFFFFFu;
                if (!p.mediumModInstalled) pp.notes.push_back("has the medium flag, but MediumMasters.dll is not installed: the game loads it as a full plugin");
                else if (next > kMediumMaxNextObjectId) pp.notes.push_back("has the medium flag, but its next object ID is above 010000: it loads as a full plugin");
                else if (p.mediumPlugins == kMediumPluginCapacity) pp.notes.push_back("has the medium flag, but 256 medium plugins are loaded already: it loads as a full plugin");
                else pp.medium = true;
            }

            if (pp.medium)
            {
                char id[32];
                std::snprintf(id, sizeof id, "medium, FD%02X0001-FD%02XFFFF", p.mediumPlugins, p.mediumPlugins);
                ++p.mediumPlugins;
                pp.notes.push_back(id);
            }
            else if (pp.light)
            {
                ++p.lightPlugins;
                if (nextLight <= formid::kMaxLightIndex) pp.slot = formid::RuntimeSlot{ true, nextLight++ };
                else { ++p.lightOverCapacity; pp.notes.push_back("exceeds the 4096 light-plugin capacity"); }
            }
            else
            {
                ++p.fullPlugins;
                if (nextFull == formid::kPrevisCombinedPrefix)
                {
                    pp.notes.push_back("gets index FD, which previs culling also uses for the engine's runtime precombined meshes (RL-0045)");
                    p.warnings.push_back(pp.name + " gets full index FD, shared with the runtime precombined meshes of previs culling (RL-0045)");
                }
                if (nextFull <= formid::kMaxFullIndex) pp.slot = formid::RuntimeSlot{ false, nextFull++ };
                else
                {
                    ++p.fullOverCapacity;
                    pp.notes.push_back("exceeds the 254 full-plugin capacity (0x00-0xFD)");
                    // What the engine does with the wrapped byte, from the f4_decomp source (RL-0047; not observed in game).
                    const auto byte = (p.fullPlugins - 1) & 0xFFu;
                    if (byte == 0xFE)
                        pp.notes.push_back("gets byte FE, which form IDs use as the light-plugin marker (RL-0027)");
                    else if (byte == 0xFF)
                        pp.notes.push_back("gets byte FF, which the engine treats as 'not loaded': its records are skipped (RL-0047)");
                    else
                    {
                        char hex[3];
                        std::snprintf(hex, sizeof hex, "%02X", static_cast<unsigned>(byte));
                        pp.notes.push_back(std::string("gets byte ") + hex + ", the index of an earlier plugin: their form IDs collide" +
                                           (byte == 0 ? " (Fallout4.esm), and its BA2 archives are not registered (RL-0047)" : ""));
                    }
                }
            }

            positionByName[Lower(pp.name)] = p.plugins.size();
            p.plugins.push_back(std::move(pp));
        }

        if (p.fullOverCapacity > 0)
            p.warnings.push_back(std::to_string(p.fullOverCapacity) + " full plugin(s) beyond the documented 254-slot limit");
        if (p.lightOverCapacity > 0)
            p.warnings.push_back(std::to_string(p.lightOverCapacity) + " light plugin(s) beyond the documented 4096-slot limit");
        if (p.mediumPlugins > 0 && p.fullPlugins > formid::kPrevisCombinedPrefix)
            p.warnings.push_back("full index FD is taken by a full plugin and by the medium plugins: only 253 full plugins fit beside medium ones (RL-0050)");
        if (!p.plugins.empty() && Lower(p.plugins.front().name) != "fallout4.esm")
            p.warnings.push_back("first active plugin is not Fallout4.esm");
        return p;
    }

    const std::vector<std::string>& ImplicitMasters()
    {
        static const std::vector<std::string> kList{ "Fallout4.esm", "DLCRobot.esm", "DLCworkshop01.esm", "DLCCoast.esm",
                                                     "DLCworkshop02.esm", "DLCworkshop03.esm", "DLCNukaWorld.esm",
                                                     "DLCUltraHighResolution.esm" };
        return kList;
    }

    std::vector<std::string> ReadCreationClubList(const std::filesystem::path& cccFile)
    {
        std::vector<std::string> names;
        std::ifstream in(cccFile);
        std::string line;
        while (std::getline(in, line))
        {
            line = Trim(line);
            if (!line.empty() && line[0] != '#') names.push_back(line);
        }
        return names;
    }

    std::vector<LoadOrderEntry> WithImplicitMasters(std::vector<LoadOrderEntry> order, const std::filesystem::path& dataDir,
                                                              const std::vector<std::string>& creationClub)
    {
        std::vector<LoadOrderEntry> result;
        auto already = [&](const std::string& name) {
            return std::any_of(result.begin(), result.end(), [&](const auto& e) { return Lower(e.name) == Lower(name); });
        };
        auto addEarly = [&](const std::string& name) {
            std::error_code ec;
            if (already(name) || !std::filesystem::exists(dataDir / name, ec)) return;
            // Keep the spelling plugins.txt uses, if it lists the plugin.
            const auto listed = std::find_if(order.begin(), order.end(), [&](const auto& e) { return Lower(e.name) == Lower(name); });
            result.push_back({ listed != order.end() ? listed->name : name, true });
        };
        for (const auto& name : ImplicitMasters()) addEarly(name);
        for (const auto& name : creationClub) addEarly(name);
        for (const auto& e : order)
            if (!already(e.name)) result.push_back(e);
        return result;
    }
}
