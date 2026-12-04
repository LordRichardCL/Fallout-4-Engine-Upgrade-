#include "atlas/core/address_db.hpp"

#include <fstream>
#include <sstream>

namespace atlas::core
{
    namespace
    {
        std::vector<std::string> SplitTabs(const std::string& line)
        {
            std::vector<std::string> out;
            std::size_t start = 0;
            while (true)
            {
                const auto tab = line.find('\t', start);
                out.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
                if (tab == std::string::npos) break;
                start = tab + 1;
            }
            return out;
        }

        std::optional<AddressStatus> ParseStatus(const std::string& s)
        {
            if (s == "rejected") return AddressStatus::Rejected;
            if (s == "documented") return AddressStatus::Documented;
            if (s == "located") return AddressStatus::Located;
            if (s == "verified") return AddressStatus::Verified;
            return std::nullopt;
        }

        std::optional<Confidence> ParseConfidence(const std::string& s)
        {
            if (s == "low") return Confidence::Low;
            if (s == "medium") return Confidence::Medium;
            if (s == "high") return Confidence::High;
            return std::nullopt;
        }

        std::optional<std::uint64_t> ParseHex(std::string s)
        {
            if (s.rfind("0x", 0) == 0 || s.rfind("0X", 0) == 0) s = s.substr(2);
            if (s.empty() || s.size() > 16) return std::nullopt;
            std::uint64_t v = 0;
            for (char c : s)
            {
                v <<= 4;
                if (c >= '0' && c <= '9') v |= static_cast<std::uint64_t>(c - '0');
                else if (c >= 'a' && c <= 'f') v |= static_cast<std::uint64_t>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') v |= static_cast<std::uint64_t>(c - 'A' + 10);
                else return std::nullopt;
            }
            return v;
        }
    }

    const char* ToString(AddressStatus s) noexcept
    {
        switch (s)
        {
        case AddressStatus::Rejected: return "rejected";
        case AddressStatus::Documented: return "documented";
        case AddressStatus::Located: return "located";
        case AddressStatus::Verified: return "verified";
        }
        return "?";
    }

    const char* ToString(Purpose p) noexcept
    {
        switch (p)
        {
        case Purpose::Research: return "research";
        case Purpose::Probe: return "probe";
        case Purpose::Read: return "read";
        case Purpose::Call: return "call";
        case Purpose::Hook: return "hook";
        }
        return "?";
    }

    AddressStatus MinimumStatusFor(Purpose p) noexcept
    {
        switch (p)
        {
        case Purpose::Research:
        case Purpose::Probe: return AddressStatus::Documented;
        case Purpose::Read:
        case Purpose::Call: return AddressStatus::Located;
        case Purpose::Hook: return AddressStatus::Verified;
        }
        return AddressStatus::Verified;
    }

    bool AddressDatabase::LoadFile(const std::filesystem::path& path, std::vector<std::string>& errors)
    {
        std::ifstream in(path);
        if (!in)
        {
            errors.push_back(path.string() + ": cannot open");
            return false;
        }
        std::stringstream ss;
        ss << in.rdbuf();
        return LoadText(ss.str(), path.filename().string(), errors);
    }

    bool AddressDatabase::LoadText(const std::string& text, const std::string& origin, std::vector<std::string>& errors)
    {
        std::istringstream in(text);
        std::string line;
        int number = 0;
        bool ok = true;
        bool headerSkipped = false;
        while (std::getline(in, line))
        {
            ++number;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            const auto where = origin + ":" + std::to_string(number) + ": ";
            const auto f = SplitTabs(line);
            if (!headerSkipped && !f.empty() && f[0] == "runtime") { headerSkipped = true; continue; }
            if (f.size() != 8)
            {
                errors.push_back(where + "expected 8 tab-separated columns, found " + std::to_string(f.size()));
                ok = false;
                continue;
            }
            AddressEntry e;
            const auto runtime = RuntimeVersion::Parse(f[0]);
            const auto rva = ParseHex(f[3]);
            const auto status = ParseStatus(f[4]);
            const auto confidence = ParseConfidence(f[5]);
            if (!runtime) { errors.push_back(where + "bad runtime '" + f[0] + "'"); ok = false; continue; }
            if (f[1].empty()) { errors.push_back(where + "empty id"); ok = false; continue; }
            if (!rva || *rva == 0) { errors.push_back(where + "bad or zero rva '" + f[3] + "'"); ok = false; continue; }
            if (!status) { errors.push_back(where + "bad status '" + f[4] + "'"); ok = false; continue; }
            if (!confidence) { errors.push_back(where + "bad confidence '" + f[5] + "'"); ok = false; continue; }
            if (f[6].empty()) { errors.push_back(where + "every entry needs a source"); ok = false; continue; }
            if (*status == AddressStatus::Verified && f[7].empty())
            {
                errors.push_back(where + "verified entries need evidence");
                ok = false;
                continue;
            }
            e.runtime = *runtime;
            e.id = f[1];
            e.kind = f[2];
            e.rva = *rva;
            e.status = *status;
            e.confidence = *confidence;
            e.source = f[6];
            e.evidence = f[7];
            // Rejected entries document past mistakes and may share an id with the corrected entry.
            if (e.status != AddressStatus::Rejected)
            {
                if (const auto* existing = Find(e.runtime, e.id); existing && existing->status != AddressStatus::Rejected)
                {
                    errors.push_back(where + "duplicate id '" + e.id + "' for runtime " + e.runtime.ToString());
                    ok = false;
                    continue;
                }
            }
            m_entries.push_back(std::move(e));
        }
        return ok;
    }

    const AddressEntry* AddressDatabase::Find(const RuntimeVersion& runtime, const std::string& id) const
    {
        for (const auto& e : m_entries)
            if (e.runtime == runtime && e.id == id && e.status != AddressStatus::Rejected) return &e;
        return nullptr;
    }

    ResolveResult AddressDatabase::Resolve(const RuntimeVersion& runtime, const std::string& id, Purpose purpose) const
    {
        ResolveResult r;
        const AddressEntry* e = Find(runtime, id);
        if (!e)
        {
            bool otherRuntime = false;
            bool rejected = false;
            for (const auto& x : m_entries)
            {
                if (x.id != id) continue;
                if (x.runtime != runtime) otherRuntime = true;
                else if (x.status == AddressStatus::Rejected) rejected = true;
            }
            r.refusal = rejected ? "'" + id + "' is only known as a rejected address for " + runtime.ToString()
                      : otherRuntime ? "'" + id + "' is known for another runtime only; addresses are never shared between versions"
                      : "'" + id + "' is not in the address database for " + runtime.ToString();
            return r;
        }
        const auto needed = MinimumStatusFor(purpose);
        if (static_cast<int>(e->status) < static_cast<int>(needed))
        {
            r.refusal = "'" + id + "' is " + ToString(e->status) + "; purpose '" + ToString(purpose) + "' requires " + ToString(needed);
            return r;
        }
        r.rva = e->rva;
        return r;
    }
}
