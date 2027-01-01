#include "atlas/research/medium.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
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

        std::vector<std::uint32_t> Distinct(std::vector<std::uint32_t> ids)
        {
            std::sort(ids.begin(), ids.end());
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
            return ids;
        }

        bool Fits(std::uint32_t local) { return local != 0 && local <= kMediumMaxLocal; }
    }

    MediumCheck CheckMedium(const PluginSummary& summary)
    {
        MediumCheck c;
        const auto ids = Distinct(summary.newLocalIds);
        const auto outside = [](const std::vector<std::uint32_t>& v) {
            return static_cast<std::uint64_t>(std::count_if(v.begin(), v.end(), [](std::uint32_t id) { return !Fits(id); }));
        };
        c.records = ids.size();
        c.outOfRange = outside(ids);
        c.namedOutOfRange = outside(Distinct(summary.newNamedLocalIds));
        c.nextObjectIdTooHigh = (summary.header.nextObjectId & 0xFFFFFFu) > kMediumMaxNextObjectId;
        c.precombines = summary.newCells.Any();
        if (!summary.complete) c.fit = MediumFit::Unreadable;
        else if (summary.IsLight()) c.fit = MediumFit::AlreadyLight;
        else if (c.records > kMediumMaxLocal) c.fit = MediumFit::TooManyRecords;
        else if (c.outOfRange) c.fit = MediumFit::Renumber;
        else if (summary.IsMedium() && !c.nextObjectIdTooHigh) c.fit = MediumFit::AlreadyMedium;
        else c.fit = MediumFit::FlagOnly;
        return c;
    }

    std::string Describe(const MediumCheck& c)
    {
        const auto n = [](std::uint64_t v) { return std::to_string(v); };
        switch (c.fit)
        {
        case MediumFit::AlreadyLight: return "light already";
        case MediumFit::AlreadyMedium: return "medium already";
        case MediumFit::FlagOnly:
            return std::string("fits as it is: only the header changes") + (c.nextObjectIdTooHigh ? " (the flag and its next object ID)" : " (the flag)");
        case MediumFit::Renumber:
            return "needs new IDs for " + n(c.outOfRange) + " of " + n(c.records) + " records" +
                   (c.namedOutOfRange ? ", " + n(c.namedOutOfRange) + " of them with files named after the ID" : "") +
                   (c.precombines ? "; it has precombines or previs, which must be rebuilt for every cell that gets a new ID" : "");
        case MediumFit::TooManyRecords: return "does not fit: " + n(c.records) + " new records (65535 at most)";
        case MediumFit::Unreadable: break;
        }
        return "could not be read to its end";
    }

    std::uint32_t MediumReport::Count(MediumFit fit) const noexcept
    {
        return static_cast<std::uint32_t>(std::count_if(rows.begin(), rows.end(), [&](const Row& r) { return r.check.fit == fit; }));
    }

    MediumReport ReportMedium(const Projection& projection, const std::filesystem::path& dataDir)
    {
        MediumReport report;
        report.fullPlugins = projection.fullPlugins;
        report.lightPlugins = projection.lightPlugins;
        report.mediumPlugins = projection.mediumPlugins;
        report.modInstalled = projection.mediumModInstalled;

        std::map<std::string, std::uint32_t> dependents;
        for (const auto& p : projection.plugins)
            if (p.summary)
                for (const auto& m : p.summary->header.masters) ++dependents[Lower(m)];

        for (const auto& p : projection.plugins)
        {
            if (!p.found || p.light || p.medium) continue;
            const auto& official = ImplicitMasters();
            if (std::any_of(official.begin(), official.end(), [&](const auto& m) { return Lower(m) == Lower(p.name); })) continue;
            ReadOptions options;
            options.collectNewLocalIds = true;
            options.scanCells = true;
            const auto read = ReadPlugin(dataDir / p.name, options);
            MediumReport::Row row;
            row.name = p.name;
            if (read.summary) row.check = CheckMedium(*read.summary);
            if (const auto it = dependents.find(Lower(p.name)); it != dependents.end()) row.dependents = it->second;
            report.rows.push_back(std::move(row));
        }
        return report;
    }

    std::string FormatMediumReport(const MediumReport& report)
    {
        std::string out;
        char line[256];
        const auto add = [&](const char* fmt, auto... args) {
            std::snprintf(line, sizeof line, fmt, args...);
            out += line;
        };
        add("Medium format check (offline, read-only): %u full, %u light, %u medium plugins\n", report.fullPlugins, report.lightPlugins, report.mediumPlugins);
        add("MediumMasters.dll: %s\n\n", report.modInstalled ? "installed" : "not installed; the game ignores the medium flag without it");
        add("%8s %8s %5s  %s\n", "records", "over", "deps", "plugin");
        for (const auto& r : report.rows)
        {
            add("%8llu %8llu %5u  ", static_cast<unsigned long long>(r.check.records), static_cast<unsigned long long>(r.check.outOfRange), r.dependents);
            out += r.name + ": " + Describe(r.check) + "\n";
        }
        const auto flagOnly = report.Count(MediumFit::FlagOnly);
        add("\nFit as they are %u, need new IDs %u, too many records %u, unreadable %u.\n", flagOnly, report.Count(MediumFit::Renumber),
            report.Count(MediumFit::TooManyRecords), report.Count(MediumFit::Unreadable));
        add("Making the %u that fit medium would leave %u full plugins.\n", std::min(flagOnly, kMediumPluginCapacity - std::min(report.mediumPlugins, kMediumPluginCapacity)),
            report.fullPlugins - std::min(flagOnly, kMediumPluginCapacity - std::min(report.mediumPlugins, kMediumPluginCapacity)));
        out += "over = records with an ID above FFFF. deps = active plugins with it as a master; new IDs must be changed in them too.\n"
               "Not checked: records another plugin injects into this one's ID range, and mods that name a record by its full ID.\n"
               "Nothing was changed.\n";
        return out;
    }
}
