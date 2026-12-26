#include "atlas/f4se/code_compare.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <sstream>

namespace atlas::f4se
{
    const std::vector<CodeTarget>& DefaultCodeTargets()
    {
        // GOG 1.10.163.0 RVAs from FERS (RL-0025 to RL-0035) and f4_decomp (RL-0046, RL-0047). Windows for leaf functions are
        // FERS sizes where known; 0 = the function's .pdata range.
        static const std::vector<CodeTarget> kTargets{
            { 0x152C90, 0, "control: TESForm::LookupByID (verified in Steam)" },
            { 0x119D70, 0, "control: per-record check (matched Steam, RL-0029)" },
            { 0x131FA0, 55, "local->runtime ID converter (RL-0025)" },
            { 0x1549F0, 75, "reference ID converter (RL-0033)" },
            { 0x12F980, 0, "master by number (RL-0034)" },
            { 0x1541F0, 0, "exempt ID test (RL-0032)" },
            { 0x132740, 0, "read record header + convert (RL-0031)" },
            { 0x132830, 0, "read subrecord header (RL-0031)" },
            { 0x131110, 0, "next record (RL-0031)" },
            { 0x130F70, 0, "next record, skip ignored (RL-0030)" },
            { 0x118C50, 0, "record -> form (RL-0029/0033)" },
            { 0x1558D0, 0, "form ID list resolve (RL-0033)" },
            { 0x116C20, 0, "plugin index assignment (RL-0026)" },
            { 0x1304E0, 0, "set plugin index (RL-0025)" },
            { 0x30C030, 0, "stored file table: read ID (RL-0035)" },
            { 0xCDE410, 0, "stored file table: convert ID (RL-0035)" },
            // A4 hook sites and gates, from the f4_decomp source (RL-0047); bytes for the hook-site proposal (A4 2.8).
            { 0x120C80, 0, "per-plugin record load loop (G2, RL-0047)" },
            { 0x130540, 0, "plugin index != FF test (G2, RL-0047)" },
            { 0x11D410, 0, "archive registration by plugin index (C1, RL-0047)" },
            { 0xCDF570, 0, "save: write plugin list (C3, RL-0036)" },
            { 0xCDF6D0, 0, "save: read plugin list (C3, RL-0036)" },
            // C4 sites L1-L10 (A4 2.7, RL-0046)
            { 0x5B8F90, 0, "C4 L1: FaceGen head mesh name" },
            { 0x5B57F0, 0, "C4 L2: face texture names" },
            { 0x6938A0, 0, "C4 L3: face texture update" },
            { 0x6124F0, 0, "C4 L4: voice file name" },
            { 0x6135D0, 0, "C4 L5: voice folder" },
            { 0x2FCE40, 0, "C4 L6: SCOL mesh name" },
            { 0x2FE850, 0, "C4 L7: SCOL mesh name (create)" },
            { 0x3AE720, 0, "C4 L8: interior cell block" },
            { 0x3AE7B0, 0, "C4 L9: interior cell sub-block" },
            { 0x3ED0F0, 0, "C4 L10: reference edited-by-another-plugin test" },
        };
        return kTargets;
    }

    namespace
    {
        std::string Trim(const std::string& s)
        {
            const auto b = s.find_first_not_of(" \t\r\n");
            if (b == std::string::npos) return {};
            return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
        }

        bool ParseNumber(const std::string& text, int defaultBase, std::uint64_t& out)
        {
            std::string t = Trim(text);
            int base = defaultBase;
            if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) { t = t.substr(2); base = 16; }
            if (t.empty() || t.size() > 16) return false;
            std::uint64_t v = 0;
            for (const char c : t)
            {
                int d;
                if (c >= '0' && c <= '9') d = c - '0';
                else if (base == 16 && c >= 'a' && c <= 'f') d = c - 'a' + 10;
                else if (base == 16 && c >= 'A' && c <= 'F') d = c - 'A' + 10;
                else return false;
                v = v * static_cast<std::uint64_t>(base) + static_cast<std::uint64_t>(d);
            }
            out = v;
            return true;
        }
    }

    std::vector<CodeTarget> ParseCodeTargets(const std::string& text, std::vector<std::string>& warnings)
    {
        std::vector<CodeTarget> targets;
        std::stringstream in(text);
        std::string item;
        while (std::getline(in, item, ','))
        {
            item = Trim(item);
            if (item.empty()) continue;
            const auto colon = item.find(':');
            std::uint64_t rva = 0, window = 0;
            // RVAs are hex with or without 0x; a full VA (0x14xxxxxxx) is accepted and reduced to an RVA.
            if (!ParseNumber(item.substr(0, colon), 16, rva) ||
                (colon != std::string::npos && !ParseNumber(item.substr(colon + 1), 10, window)))
            {
                warnings.push_back("sCompareCode: '" + item + "' is not an RVA[:length]; skipped");
                continue;
            }
            if (rva >= 0x140000000ull && rva < 0x150000000ull) rva -= 0x140000000ull;
            if (rva == 0 || rva > 0xFFFFFFFFull || window > kMaxCompareBytes)
            {
                warnings.push_back("sCompareCode: '" + item + "' is out of range; skipped");
                continue;
            }
            if (targets.size() == kMaxCompareTargets)
            {
                warnings.push_back("sCompareCode: more than " + std::to_string(kMaxCompareTargets) + " entries; the rest are skipped");
                break;
            }
            targets.push_back({ static_cast<std::uint32_t>(rva), static_cast<std::uint32_t>(window), "listed in sCompareCode" });
        }
        return targets;
    }

    CodeFingerprint FingerprintCode(const pluginmanager::MemoryReader& memory, std::uint64_t imageBase,
                                    const ImageInfo& image, const CodeTarget& target)
    {
        CodeFingerprint r;
        r.target = target;
        if (!image.valid) { r.problem = "image headers unusable"; return r; }
        const auto* section = image.SectionOf(target.rva);
        if (!section || !section->Executable()) { r.problem = "RVA is not in an executable section"; return r; }

        const auto f = FindFunction(memory, imageBase, image, target.rva);
        if (f && f->begin == target.rva && !f->chained && f->end > f->begin)
        {
            r.begin = f->begin;
            r.end = std::min<std::uint32_t>(f->end, f->begin + kMaxCompareBytes);
            r.source = f->end - f->begin > kMaxCompareBytes ? ".pdata (capped)" : ".pdata";
        }
        else
        {
            r.begin = target.rva;
            r.end = target.rva + (target.window ? target.window : kDefaultCompareWindow);
            r.source = f ? "fixed window (RVA is inside another .pdata entry)" : "fixed window (no .pdata entry)";
        }
        // Stay inside the section.
        const std::uint32_t sectionEnd = section->rva + section->virtualSize;
        if (r.end > sectionEnd) r.end = sectionEnd;

        r.bytes.resize(r.end - r.begin);
        if (!memory.Read(imageBase + r.begin, r.bytes.data(), r.bytes.size()))
        {
            r.bytes.clear();
            r.problem = "code unreadable";
            return r;
        }
        r.sha256 = Sha256Hex(r.bytes);
        r.ok = true;
        return r;
    }

    // ---- SHA-256 (FIPS 180-4) ----
    namespace
    {
        constexpr std::array<std::uint32_t, 64> kK{
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };

        constexpr std::uint32_t Rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

        void Block(std::array<std::uint32_t, 8>& h, const std::uint8_t* p)
        {
            std::uint32_t w[64];
            for (std::size_t i = 0; i < 16; ++i)
                w[i] = (std::uint32_t{ p[4 * i] } << 24) | (std::uint32_t{ p[4 * i + 1] } << 16) | (std::uint32_t{ p[4 * i + 2] } << 8) | p[4 * i + 3];
            for (std::size_t i = 16; i < 64; ++i)
            {
                const std::uint32_t s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
                const std::uint32_t s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
                w[i] = w[i - 16] + s0 + w[i - 7] + s1;
            }
            std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
            for (std::size_t i = 0; i < 64; ++i)
            {
                const std::uint32_t t1 = hh + (Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25)) + ((e & f) ^ (~e & g)) + kK[i] + w[i];
                const std::uint32_t t2 = (Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
                hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
            }
            h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
        }
    }

    std::string Sha256Hex(std::span<const std::uint8_t> data)
    {
        std::array<std::uint32_t, 8> h{ 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
        std::size_t i = 0;
        for (; i + 64 <= data.size(); i += 64) Block(h, data.data() + i);
        std::uint8_t tail[128] = {};
        const std::size_t rest = data.size() - i;
        std::copy(data.begin() + static_cast<std::ptrdiff_t>(i), data.end(), tail);
        tail[rest] = 0x80;
        const std::size_t total = rest + 1 + 8 <= 64 ? 64 : 128;
        const std::uint64_t bits = static_cast<std::uint64_t>(data.size()) * 8;
        for (std::size_t k = 0; k < 8; ++k) tail[total - 1 - k] = static_cast<std::uint8_t>(bits >> (8 * k));
        Block(h, tail);
        if (total == 128) Block(h, tail + 64);
        std::string out;
        char hex[9];
        for (const auto v : h)
        {
            std::snprintf(hex, sizeof hex, "%08X", v);
            out += hex;
        }
        return out;
    }
}
