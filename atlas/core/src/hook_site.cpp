#include "atlas/core/hook_site.hpp"

#include <fstream>
#include <limits>
#include <sstream>

namespace atlas::core
{
    bool HookSiteDatabase::LoadFile(const std::filesystem::path& path, std::vector<std::string>& errors)
    {
        std::ifstream in(path);
        if (!in) { errors.push_back(path.string() + ": cannot open"); return false; }
        std::stringstream ss;
        ss << in.rdbuf();
        return LoadText(ss.str(), path.filename().string(), errors);
    }

    bool HookSiteDatabase::LoadText(const std::string& text, const std::string& origin, std::vector<std::string>& errors)
    {
        std::istringstream in(text);
        std::string line;
        int number = 0;
        bool ok = true;
        while (std::getline(in, line))
        {
            ++number;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#' || line.rfind("runtime\t", 0) == 0) continue;
            std::vector<std::string> f;
            std::size_t start = 0;
            for (std::size_t tab; (tab = line.find('\t', start)) != std::string::npos; start = tab + 1) f.push_back(line.substr(start, tab - start));
            f.push_back(line.substr(start));
            const auto where = origin + ":" + std::to_string(number) + ": ";
            if (f.size() != 5) { errors.push_back(where + "expected 5 tab-separated columns"); ok = false; continue; }
            const auto runtime = RuntimeVersion::Parse(f[0]);
            std::uint64_t rva = 0;
            try { rva = std::stoull(f[2], nullptr, 16); } catch (...) { rva = 0; }
            const auto pattern = BytePattern::Parse(f[3]);
            if (!runtime) { errors.push_back(where + "bad runtime"); ok = false; continue; }
            if (f[1].empty() || rva == 0) { errors.push_back(where + "missing id or rva"); ok = false; continue; }
            if (!pattern || pattern->Wildcards() != 0) { errors.push_back(where + "stolen_bytes must be plain hex bytes"); ok = false; continue; }
            if (pattern->Size() < 5 || pattern->Size() > 8) { errors.push_back(where + "stolen_bytes must be 5 to 8 bytes"); ok = false; continue; }
            if (Find(*runtime, f[1])) { errors.push_back(where + "duplicate id '" + f[1] + "'"); ok = false; continue; }
            HookSite site{ *runtime, f[1], rva, {}, f[4] };
            // Re-parse the plain hex (BytePattern hides its bytes).
            std::istringstream hex(f[3]);
            for (std::string token; hex >> token;)
                for (std::size_t k = 0; k + 1 < token.size(); k += 2)   // tokens are even-length hex (checked by Parse)
                    site.stolen.push_back(static_cast<std::uint8_t>(std::stoul(token.substr(k, 2), nullptr, 16)));
            m_entries.push_back(std::move(site));
        }
        return ok;
    }

    const HookSite* HookSiteDatabase::Find(const RuntimeVersion& runtime, const std::string& id) const
    {
        for (const auto& e : m_entries)
            if (e.runtime == runtime && e.id == id) return &e;
        return nullptr;
    }

    std::uint64_t LoadWord(std::span<const std::uint8_t> bytes) noexcept
    {
        std::uint64_t w = 0;
        for (std::size_t i = 0; i < 8 && i < bytes.size(); ++i) w |= static_cast<std::uint64_t>(bytes[i]) << (8 * i);
        return w;
    }

    std::array<std::uint8_t, 8> StoreWord(std::uint64_t word) noexcept
    {
        std::array<std::uint8_t, 8> b{};
        for (std::size_t i = 0; i < 8; ++i) b[i] = static_cast<std::uint8_t>(word >> (8 * i));
        return b;
    }

    namespace
    {
        void PutAbsoluteJump(std::vector<std::uint8_t>& out, std::size_t at, std::uint64_t target)
        {
            const std::uint8_t op[6] = { 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 };   // jmp qword ptr [rip+0]
            for (std::size_t i = 0; i < 6; ++i) out[at + i] = op[i];
            const auto t = StoreWord(target);
            for (std::size_t i = 0; i < 8; ++i) out[at + 6 + i] = t[i];
        }
    }

    HookPlan PlanEntryHook(const HookSite& site, const BytePattern& pattern, std::uint64_t entry,
                           std::span<const std::uint8_t> bytesAtEntry, std::uint64_t stub, std::uint64_t detour)
    {
        HookPlan plan;
        plan.entry = entry;
        plan.stub = stub;
        auto refuse = [&](std::string why) { plan.refusal = std::move(why); return plan; };

        const std::size_t n = site.stolen.size();
        if (n < 5 || n > 8) return refuse("hook site must steal 5 to 8 bytes");
        if (entry % 8 != 0) return refuse("entry is not 8-byte aligned; the patch could not be one atomic write");
        if (bytesAtEntry.size() < 8) return refuse("fewer than 8 bytes read at the entry");
        for (std::size_t i = 0; i < n; ++i)
        {
            if (pattern.IsWildcard(i)) return refuse("the signature does not pin stolen byte +" + std::to_string(i));
            if (bytesAtEntry[i] != site.stolen[i]) return refuse("bytes at the entry differ from the reviewed stolen bytes");
        }
        if (stub == 0 || stub % 16 != 0) return refuse("stub address must be non-null and 16-byte aligned");
        if (detour == 0) return refuse("no detour");
        const auto rel = static_cast<std::int64_t>(stub) - static_cast<std::int64_t>(entry + 5);
        if (rel < std::numeric_limits<std::int32_t>::min() || rel > std::numeric_limits<std::int32_t>::max())
            return refuse("stub is out of rel32 range of the entry");

        plan.originalWord = LoadWord(bytesAtEntry);
        auto word = StoreWord(plan.originalWord);
        word[0] = 0xE9;
        const auto r = static_cast<std::uint32_t>(static_cast<std::int32_t>(rel));
        for (std::size_t i = 0; i < 4; ++i) word[1 + i] = static_cast<std::uint8_t>(r >> (8 * i));
        for (std::size_t i = 5; i < n; ++i) word[i] = 0xCC;   // never executed: the trampoline returns to entry+n
        plan.patchedWord = LoadWord(word);

        plan.stubBytes.assign(kStubSize, 0xCC);
        PutAbsoluteJump(plan.stubBytes, 0, detour);
        for (std::size_t i = 0; i < n; ++i) plan.stubBytes[kStubTrampolineOffset + i] = site.stolen[i];
        PutAbsoluteJump(plan.stubBytes, kStubTrampolineOffset + n, entry + n);
        plan.trampoline = stub + kStubTrampolineOffset;
        plan.ok = true;
        return plan;
    }
}
