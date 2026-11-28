#include "atlas/core/signatures.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace atlas::core
{
    namespace
    {
        int HexDigit(char c)
        {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        }
    }

    std::optional<BytePattern> BytePattern::Parse(std::string_view text)
    {
        BytePattern p;
        std::size_t i = 0;
        while (i < text.size())
        {
            if (std::isspace(static_cast<unsigned char>(text[i]))) { ++i; continue; }
            // Token: run of non-space characters.
            std::size_t j = i;
            while (j < text.size() && !std::isspace(static_cast<unsigned char>(text[j]))) ++j;
            const auto token = text.substr(i, j - i);
            i = j;
            if (token == "?" || token == "??") { p.m_bytes.push_back(-1); continue; }
            if (token.size() % 2 != 0) return std::nullopt;
            for (std::size_t k = 0; k < token.size(); k += 2)
            {
                if (token[k] == '?' && token[k + 1] == '?') { p.m_bytes.push_back(-1); continue; }
                const int hi = HexDigit(token[k]), lo = HexDigit(token[k + 1]);
                if (hi < 0 || lo < 0) return std::nullopt;
                p.m_bytes.push_back(static_cast<std::int16_t>(hi << 4 | lo));
            }
        }
        if (p.m_bytes.empty() || p.Wildcards() == p.m_bytes.size()) return std::nullopt;
        return p;
    }

    bool BytePattern::MatchesPrefix(std::span<const std::uint8_t> bytes) const noexcept
    {
        if (bytes.size() < m_bytes.size()) return false;
        for (std::size_t i = 0; i < m_bytes.size(); ++i)
            if (m_bytes[i] >= 0 && bytes[i] != static_cast<std::uint8_t>(m_bytes[i])) return false;
        return true;
    }

    std::size_t BytePattern::Wildcards() const noexcept
    {
        return static_cast<std::size_t>(std::count(m_bytes.begin(), m_bytes.end(), std::int16_t{ -1 }));
    }

    std::string BytePattern::ToString() const
    {
        static constexpr char kHex[] = "0123456789ABCDEF";
        std::string s;
        for (std::size_t i = 0; i < m_bytes.size(); ++i)
        {
            if (i) s += ' ';
            if (m_bytes[i] < 0) s += "??";
            else
            {
                s += kHex[(m_bytes[i] >> 4) & 0xF];
                s += kHex[m_bytes[i] & 0xF];
            }
        }
        return s;
    }

    bool SignatureDatabase::LoadFile(const std::filesystem::path& path, std::vector<std::string>& errors)
    {
        std::ifstream in(path);
        if (!in) { errors.push_back(path.string() + ": cannot open"); return false; }
        std::stringstream ss;
        ss << in.rdbuf();
        return LoadText(ss.str(), path.filename().string(), errors);
    }

    bool SignatureDatabase::LoadText(const std::string& text, const std::string& origin, std::vector<std::string>& errors)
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
            const auto pattern = BytePattern::Parse(f[3]);
            std::uint64_t rva = 0;
            try { rva = std::stoull(f[2], nullptr, 16); } catch (...) { rva = 0; }
            if (!runtime) { errors.push_back(where + "bad runtime"); ok = false; continue; }
            if (f[1].empty() || rva == 0) { errors.push_back(where + "missing id or rva"); ok = false; continue; }
            if (!pattern) { errors.push_back(where + "bad pattern"); ok = false; continue; }
            if (Find(*runtime, f[1])) { errors.push_back(where + "duplicate id '" + f[1] + "'"); ok = false; continue; }
            m_entries.push_back(SignatureEntry{ *runtime, f[1], rva, *pattern, f[4] });
        }
        return ok;
    }

    const SignatureEntry* SignatureDatabase::Find(const RuntimeVersion& runtime, const std::string& id) const
    {
        for (const auto& e : m_entries)
            if (e.runtime == runtime && e.id == id) return &e;
        return nullptr;
    }

    SignatureCheck SignatureDatabase::Check(const RuntimeVersion& runtime, const std::string& id, std::uint64_t rva,
                                            std::span<const std::uint8_t> bytesAtRva) const
    {
        const auto* e = Find(runtime, id);
        if (!e) return SignatureCheck::NoSignature;
        if (e->rva != rva) return SignatureCheck::RvaMismatch;
        if (bytesAtRva.size() < e->pattern.Size()) return SignatureCheck::TooFewBytes;
        return e->pattern.MatchesPrefix(bytesAtRva) ? SignatureCheck::Match : SignatureCheck::Mismatch;
    }

    const char* ToString(SignatureCheck c) noexcept
    {
        switch (c)
        {
        case SignatureCheck::Match: return "match";
        case SignatureCheck::Mismatch: return "mismatch";
        case SignatureCheck::NoSignature: return "no signature recorded";
        case SignatureCheck::TooFewBytes: return "too few bytes supplied";
        case SignatureCheck::RvaMismatch: return "RVA differs from the recorded one";
        }
        return "?";
    }
}
