#include "atlas/research/load_order.hpp"

#include <algorithm>
#include <cctype>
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

    Projection ProjectLoadOrder(const std::vector<LoadOrderEntry>& order, const std::filesystem::path& dataDir)
    {
        Projection p;
        std::map<std::string, std::size_t> positionByName;   // lower-case name -> index in p.plugins
        bool seenNonMaster = false;
        std::uint32_t nextFull = 0;
        std::uint32_t nextLight = 0;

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
                p.plugins.push_back(std::move(pp));
                continue;
            }
            pp.found = true;
            pp.summary = read.summary;
            pp.light = read.summary->IsLight();
            pp.master = read.summary->IsMaster();

            if (pp.master && seenNonMaster)
                pp.notes.push_back("master listed after a non-master: documented behaviour is that masters load first");
            if (!pp.master) seenNonMaster = true;

            for (const auto& m : read.summary->header.masters)
            {
                const auto it = positionByName.find(Lower(m));
                if (it == positionByName.end())
                {
                    pp.notes.push_back("master '" + m + "' is missing, inactive or ordered after this plugin");
                    p.warnings.push_back(entry.name + ": master '" + m + "' is not loaded before it");
                }
            }

            if (pp.light)
            {
                ++p.lightPlugins;
                if (nextLight <= formid::kMaxLightIndex) pp.slot = formid::RuntimeSlot{ true, nextLight++ };
                else { ++p.lightOverCapacity; pp.notes.push_back("exceeds the 4096 light-plugin capacity"); }
            }
            else
            {
                ++p.fullPlugins;
                if (nextFull <= formid::kMaxFullIndex) pp.slot = formid::RuntimeSlot{ false, nextFull++ };
                else { ++p.fullOverCapacity; pp.notes.push_back("exceeds the 254 full-plugin capacity (0x00-0xFD)"); }
            }

            positionByName[Lower(entry.name)] = p.plugins.size();
            p.plugins.push_back(std::move(pp));
        }

        if (p.fullOverCapacity > 0)
            p.warnings.push_back(std::to_string(p.fullOverCapacity) + " full plugin(s) beyond the documented 254-slot limit");
        if (p.lightOverCapacity > 0)
            p.warnings.push_back(std::to_string(p.lightOverCapacity) + " light plugin(s) beyond the documented 4096-slot limit");
        if (!p.plugins.empty() && Lower(p.plugins.front().name) != "fallout4.esm")
            p.warnings.push_back("first active plugin is not Fallout4.esm");
        return p;
    }
}
