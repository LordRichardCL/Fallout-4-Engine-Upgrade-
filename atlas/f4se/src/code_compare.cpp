#include "atlas/f4se/code_compare.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <optional>
#include <sstream>

namespace atlas::f4se
{
    bool PatchedByMediumMod(std::uint32_t rva)
    {
        static constexpr std::array<std::uint32_t, 17> kPatched{
            0x116C20, 0x131FA0, 0x132B60, 0x1547E0, 0x2FCE40, 0x2FE850, 0x30C030, 0x3AE720, 0x3AE7B0,
            0x3ED0F0, 0x5B57F0, 0x5B8F90, 0x6124F0, 0x6135D0, 0x6938A0, 0xCDE410, 0xCDF570,
        };
        return std::find(kPatched.begin(), kPatched.end(), rva) != kPatched.end();
    }

    const std::vector<CodeTarget>& DefaultCodeTargets()
    {
        // GOG 1.10.163.0 RVAs from FERS (RL-0025 to RL-0035) and f4_decomp (RL-0046, RL-0047). Every length is the
        // whole function's size in f4_decomp (cd27b1b): .pdata covers only the first part of a function the compiler split
        // (54 of 234 bytes for 0x132740), and has no entry for a leaf.
        static const std::vector<CodeTarget> kTargets{
            { 0x152C90, 169, "control: TESForm::LookupByID (verified in Steam)", true },
            { 0x119D70, 154, "control: per-record check (matched Steam, RL-0029)", true },
            { 0x131FA0, 55, "local->runtime ID converter (RL-0025)", true },
            { 0x1549F0, 75, "reference ID converter (RL-0033)", true },
            { 0x12F980, 39, "master by number (RL-0034)", true },
            { 0x1541F0, 12, "exempt ID test (RL-0032)", true },
            { 0x132740, 234, "read record header + convert (RL-0031)", true },
            { 0x132830, 242, "read subrecord header (RL-0031)", true },
            { 0x131110, 317, "next record (RL-0031)", true },
            { 0x130F70, 400, "next record, skip ignored (RL-0030)", true },
            { 0x118C50, 4374, "record -> form (RL-0029/0033)", true },
            { 0x1558D0, 624, "form ID list resolve (RL-0033)", true },
            { 0x116C20, 1153, "plugin index assignment (RL-0026)", true },
            { 0x1304E0, 68, "set plugin index (RL-0025)", true },
            { 0x30C030, 242, "stored file table: read ID (RL-0035)", true },
            { 0xCDE410, 99, "stored file table: convert ID (RL-0035)", true },
            // A4 hook sites and gates, from the f4_decomp source (RL-0047); bytes for the hook-site proposal (A4 2.8).
            { 0x120C80, 172, "per-plugin record load loop (G2, RL-0047)", true },
            { 0x130540, 11, "plugin index != FF test (G2, RL-0047)", true },
            { 0x11D410, 741, "archive registration by plugin index (C1, RL-0047)", true },
            { 0xCDF570, 335, "save: write plugin list (C3, RL-0036)", true },
            { 0xCDF6D0, 981, "save: read plugin list (C3, RL-0036)", true },
            { 0x1304D0, 8, "read plugin index (C1, RL-0049)", true },
            { 0x132B60, 666, "per-thread copy of a plugin file (C2, RL-0049)", true },
            { 0x1322B0, 156, "plugin file for this thread (C2, RL-0049)", true },
            // C4 sites L1-L10 (A4 2.7, RL-0046)
            { 0x5B8F90, 184, "C4 L1: FaceGen head mesh name", true },
            { 0x5B57F0, 229, "C4 L2: face texture names", true },
            { 0x6938A0, 897, "C4 L3: face texture update", true },
            { 0x6124F0, 312, "C4 L4: voice file name", true },
            { 0x6135D0, 267, "C4 L5: voice folder", true },
            { 0x2FCE40, 580, "C4 L6: SCOL mesh name", true },
            { 0x2FE850, 127, "C4 L7: SCOL mesh name (create)", true },
            { 0x3AE720, 135, "C4 L8: interior cell block", true },
            { 0x3AE7B0, 138, "C4 L9: interior cell sub-block", true },
            { 0x3ED0F0, 2017, "C4 L10: reference edited-by-another-plugin test", true },
            // Found through the MediumMasters mod (RL-0050)
            { 0x1B55BD0, 47, "C5: attach the page cache, keyed by plugin index", true },
            { 0x1B54590, 866, "C5: read through the page cache", true },
            { 0x1547E0, 14, "C4 L11: form matches a file ID without its index", true },
            { 0x3BD030, 262, "C4 L12: find a reference in a plugin file", true },
            { 0x130A20, 359, "find a form in a plugin file (L11)", true },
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

        const auto f = target.exact ? std::nullopt : FindFunction(memory, imageBase, image, target.rva);
        if (target.exact)
        {
            r.begin = target.rva;
            r.end = target.rva + std::min(target.window ? target.window : kDefaultCompareWindow, kMaxCompareBytes);
            r.source = "exact range";
        }
        else if (f && f->begin == target.rva && !f->chained && f->end > f->begin)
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

    const std::vector<KnownCodeHash>& DecompImageProbes()
    {
        // f4_decomp build/image_check.json ("Fallout 4 PC 1.10.163 (plain code)", need 15 of 16).
        static const std::vector<KnownCodeHash> kProbes{
            { 0x2B110, 365, "50404adcf0552582a06562cdd0da2fd10fa72c2b37132a0a0ec1dcb35536508a" },
            { 0x2EBD00, 212, "87967b6b6365b20ddf4db1eae9ef541f92e9c116dafa66fbc723af9d0ed50a33" },
            { 0x357890, 251, "46a1d6a189f1ac7c9072613fca88e6ec3c1c359f701c0e15f98c1481ffcfd180" },
            { 0x695B50, 293, "7ef24415d6d8e41832090f0030fa2eea119eec12103427f7dc2aafc87ce4fe5d" },
            { 0x758C40, 201, "7f25088e42414488ef15b93ee30f638c6687e22a2c1643f278511477e2031087" },
            { 0x7993C0, 211, "83960d894aeb79edd1c6da59d2c80ed38408823b29f554b5ae117dae3b2affbf" },
            { 0xC26C40, 548, "7a7308e472aeaeab2728762f510f3bde6ef0f9b86ee67b43c6960aabc1728a77" },
            { 0xE495D0, 430, "e7aea4c0f1b83de7924a49b54c5de5bb80e29073f037b388f5998d532e98cc9c" },
            { 0xEE3230, 216, "a05b3489e16306f22a107eb7b5d087e081c5b1c6d1bc9cfd6dc5eed9795e752a" },
            { 0xEF6620, 405, "2c8e747f6375b88ea2e294737486651a7e3ad7ee56d5c483f8c7c31feea90775" },
            { 0xF5BE50, 271, "1c2300aa9370702b0f10a38626daac17406317491a210a34c00ff496c5e52bd1" },
            { 0x1635860, 273, "d6bc4385c07278fd95754e7922505993736e6f312b463c6e1e539c7396e09d5c" },
            { 0x1A7AA50, 256, "13cb5bff74a3381189e38fc64d0b985a37e65b84a5007f02530f8ebcb99914b8" },
            { 0x22441E0, 282, "f87c03863d44257a99df48405b9e287d5af2c42a8236498886c7987c05a2581c" },
            { 0x28EA3D0, 228, "201ea97b84263528ed5c6b36186dc058dc6b9ca376b8bc01a788266e2da03194" },
            { 0x2968210, 346, "1eead20a966a4216b7fa642067b390ff33974861facf985e4183a279610b4bf9" },
        };
        return kProbes;
    }

    CodeIdentity CheckCodeIdentity(const pluginmanager::MemoryReader& memory, std::uint64_t imageBase,
                                   const ImageInfo& image, const std::vector<KnownCodeHash>& known)
    {
        CodeIdentity r;
        r.total = known.size();
        for (const auto& k : known)
        {
            char rva[16];
            std::snprintf(rva, sizeof rva, "0x%08X", k.rva);
            CodeTarget t;
            t.rva = k.rva;
            t.window = k.size;
            t.exact = true;
            const auto fp = FingerprintCode(memory, imageBase, image, t);
            if (!fp.ok || fp.bytes.size() != k.size)
            {
                r.mismatches.push_back(std::string(rva) + ": unreadable" + (fp.problem.empty() ? "" : " (" + fp.problem + ")"));
                continue;
            }
            ++r.read;
            std::string expected = k.sha256;
            std::transform(expected.begin(), expected.end(), expected.begin(), [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
            if (fp.sha256 == expected) ++r.matched;
            else r.mismatches.push_back(std::string(rva) + ": expected " + expected.substr(0, 16) + "…, got " + fp.sha256.substr(0, 16) + "…");
        }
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
