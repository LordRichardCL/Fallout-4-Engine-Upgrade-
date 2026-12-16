#include "atlas/f4se/address_probe.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace atlas::f4se
{
    namespace
    {
        template <class T>
        bool ReadValue(const pluginmanager::MemoryReader& m, std::uint64_t address, T& out) { return m.Read(address, &out, sizeof(T)); }

        std::string Hex(std::uint64_t v, int width)
        {
            char buf[32];
            std::snprintf(buf, sizeof buf, "0x%0*llX", width, static_cast<unsigned long long>(v));
            return buf;
        }

        std::string Lower(std::string s)
        {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }

        std::string Describe(const ImageSection& s)
        {
            std::string flags;
            if (s.Executable()) flags += "X";
            if (s.Writable()) flags += "W";
            return s.name + " (" + (flags.empty() ? "R" : "R" + flags) + ")";
        }

        ProbeResult Start(const core::AddressEntry& entry)
        {
            ProbeResult r;
            r.id = entry.id;
            r.kind = entry.kind;
            r.rva = entry.rva;
            return r;
        }

        ProbeResult Done(ProbeResult r, ProbeVerdict v, std::string reason)
        {
            r.verdict = v;
            r.reason = std::move(reason);
            return r;
        }

        /// Checks the common preconditions; returns the section or nullptr after setting the verdict.
        const ImageSection* Locate(const ImageInfo& image, std::uint64_t rva, std::uint64_t size, ProbeResult& r)
        {
            if (!image.valid)
            {
                r = Done(std::move(r), ProbeVerdict::Inconclusive, "image headers unusable: " + image.problem);
                return nullptr;
            }
            if (rva + size > image.sizeOfImage)
            {
                r = Done(std::move(r), ProbeVerdict::Inconsistent, "RVA lies outside the loaded image (SizeOfImage " + Hex(image.sizeOfImage, 8) + ")");
                return nullptr;
            }
            const auto* section = image.SectionOf(rva);
            if (!section)
            {
                r = Done(std::move(r), ProbeVerdict::Inconsistent, "RVA is not inside any section");
                return nullptr;
            }
            r.facts.emplace_back("Section", Describe(*section));
            return section;
        }

        struct RuntimeFunction { std::uint32_t begin = 0, end = 0, unwind = 0; };
    }

    const ImageSection* ImageInfo::SectionOf(std::uint64_t rva) const noexcept
    {
        for (const auto& s : sections)
            if (rva >= s.rva && rva < static_cast<std::uint64_t>(s.rva) + s.virtualSize) return &s;
        return nullptr;
    }

    bool ImageInfo::HasSection(const std::string& name) const noexcept
    {
        return std::any_of(sections.begin(), sections.end(), [&](const ImageSection& s) { return s.name == name; });
    }

    const char* ToString(ProbeVerdict v) noexcept
    {
        switch (v)
        {
        case ProbeVerdict::Consistent: return "consistent";
        case ProbeVerdict::Inconsistent: return "INCONSISTENT";
        case ProbeVerdict::Inconclusive: return "inconclusive";
        }
        return "?";
    }

    ImageInfo ReadImage(const pluginmanager::MemoryReader& memory, std::uint64_t base)
    {
        ImageInfo info;
        auto fail = [&](const char* why) { info.problem = why; info.valid = false; return info; };

        std::uint16_t mz = 0;
        std::uint32_t lfanew = 0, signature = 0;
        if (!ReadValue(memory, base, mz) || mz != 0x5A4D) return fail("no MZ header at the image base");
        if (!ReadValue(memory, base + 0x3C, lfanew) || lfanew < 0x40 || lfanew > 0x1000) return fail("implausible e_lfanew");
        if (!ReadValue(memory, base + lfanew, signature) || signature != 0x00004550) return fail("no PE signature");

        const std::uint64_t fileHeader = base + lfanew + 4;
        std::uint16_t machine = 0, sectionCount = 0, optionalSize = 0, magic = 0;
        if (!ReadValue(memory, fileHeader, machine) || machine != 0x8664) return fail("not an x64 image");
        if (!ReadValue(memory, fileHeader + 2, sectionCount) || sectionCount == 0 || sectionCount > 96) return fail("implausible section count");
        if (!ReadValue(memory, fileHeader + 4, info.timeDateStamp) || !ReadValue(memory, fileHeader + 16, optionalSize))
            return fail("file header unreadable");

        const std::uint64_t optional = fileHeader + 20;
        std::uint32_t directoryCount = 0;
        if (!ReadValue(memory, optional, magic) || magic != 0x20B) return fail("not a PE32+ optional header");
        if (!ReadValue(memory, optional + 56, info.sizeOfImage) || !ReadValue(memory, optional + 108, directoryCount))
            return fail("optional header unreadable");
        if (directoryCount > 3 && optionalSize >= 112 + 4 * 8)
            if (!ReadValue(memory, optional + 112 + 3 * 8, info.exceptionRva) || !ReadValue(memory, optional + 112 + 3 * 8 + 4, info.exceptionSize))
                return fail("exception directory entry unreadable");

        const std::uint64_t table = optional + optionalSize;
        for (std::uint16_t i = 0; i < sectionCount; ++i)
        {
            unsigned char raw[40] = {};
            if (!memory.Read(table + 40ull * i, raw, sizeof raw)) return fail("section table unreadable");
            ImageSection s;
            for (int c = 0; c < 8 && raw[c] != 0; ++c) s.name += static_cast<char>(raw[c]);
            auto u32 = [&](int at) {
                return static_cast<std::uint32_t>(raw[at]) | static_cast<std::uint32_t>(raw[at + 1]) << 8 |
                       static_cast<std::uint32_t>(raw[at + 2]) << 16 | static_cast<std::uint32_t>(raw[at + 3]) << 24;
            };
            s.virtualSize = u32(8);
            s.rva = u32(12);
            s.characteristics = u32(36);
            info.sections.push_back(std::move(s));
        }
        if (static_cast<std::uint64_t>(info.exceptionRva) + info.exceptionSize > info.sizeOfImage) return fail("exception directory outside the image");
        info.valid = true;
        return info;
    }

    ProbeResult ProbeFunction(const pluginmanager::MemoryReader& memory, std::uint64_t base, const ImageInfo& image,
                              const core::AddressEntry& entry, std::size_t byteCount)
    {
        auto r = Start(entry);
        const auto* section = Locate(image, entry.rva, 1, r);
        if (!section) return r;

        // Raw bytes first: they are evidence whatever the verdict.
        std::vector<unsigned char> bytes(byteCount);
        if (byteCount > 0 && memory.Read(base + entry.rva, bytes.data(), bytes.size()))
        {
            std::string text;
            for (auto b : bytes)
            {
                char buf[4];
                std::snprintf(buf, sizeof buf, "%02X", b);
                if (!text.empty()) text += ' ';
                text += buf;
            }
            r.facts.emplace_back("Bytes", text);
        }
        else if (byteCount > 0) r.facts.emplace_back("Bytes", "unreadable");

        if (!section->Executable()) return Done(std::move(r), ProbeVerdict::Inconsistent, "a function must lie in an executable section");

        const std::uint32_t count = image.RuntimeFunctionCount();
        r.facts.emplace_back("Exception directory", std::to_string(count) + " entries");
        if (count == 0) return Done(std::move(r), ProbeVerdict::Inconclusive, "the image has no exception directory to check against");

        // .pdata is sorted by BeginAddress: find the last entry that begins at or before the RVA.
        const std::uint64_t pdata = base + image.exceptionRva;
        auto read = [&](std::uint32_t i, RuntimeFunction& f) { return memory.Read(pdata + 12ull * i, &f, sizeof f); };
        std::uint32_t lo = 0, hi = count;   // invariant: answer index < hi
        RuntimeFunction found{};
        bool have = false;
        while (lo < hi)
        {
            const std::uint32_t mid = lo + (hi - lo) / 2;
            RuntimeFunction f;
            if (!read(mid, f)) return Done(std::move(r), ProbeVerdict::Inconclusive, "exception directory unreadable");
            if (f.begin <= entry.rva) { found = f; have = true; lo = mid + 1; }
            else hi = mid;
        }

        if (have && found.begin == entry.rva)
        {
            std::uint8_t header = 0;
            if (!ReadValue(memory, base + found.unwind, header))
                return Done(std::move(r), ProbeVerdict::Inconclusive, "unwind info unreadable");
            const bool chained = ((header >> 3) & 0x4) != 0;   // UNW_FLAG_CHAININFO
            r.facts.emplace_back("RUNTIME_FUNCTION", Hex(found.begin, 8) + "-" + Hex(found.end, 8) + (chained ? " (chained fragment)" : ""));
            if (chained)
                return Done(std::move(r), ProbeVerdict::Inconsistent, "the RVA starts a chained unwind fragment, not a function entry");
            return Done(std::move(r), ProbeVerdict::Consistent, "a function begins exactly at this RVA according to the image's exception directory");
        }
        if (have && entry.rva < found.end)
        {
            r.facts.emplace_back("RUNTIME_FUNCTION", Hex(found.begin, 8) + "-" + Hex(found.end, 8));
            return Done(std::move(r), ProbeVerdict::Inconsistent,
                        "the RVA lies inside the function starting at " + Hex(found.begin, 8) + " (+" + Hex(entry.rva - found.begin, 1) + ")");
        }
        return Done(std::move(r), ProbeVerdict::Inconclusive,
                    "no exception-directory entry covers this RVA (a leaf function has none; so does a wrong address)");
    }

    ProbeResult ProbeGlobal(const pluginmanager::MemoryReader& memory, std::uint64_t base, const ImageInfo& image,
                            const core::AddressEntry& entry, bool gameDataReady, bool checkDataHandler)
    {
        auto r = Start(entry);
        const auto* section = Locate(image, entry.rva, 8, r);
        if (!section) return r;
        if (!section->Writable()) return Done(std::move(r), ProbeVerdict::Inconsistent, "a global pointer must lie in a writable section");
        if (entry.rva % 8 != 0) return Done(std::move(r), ProbeVerdict::Inconsistent, "a pointer global is 8-byte aligned");

        std::uint64_t value = 0;
        if (!ReadValue(memory, base + entry.rva, value)) return Done(std::move(r), ProbeVerdict::Inconclusive, "value unreadable");
        r.facts.emplace_back("Value", Hex(value, 16));

        const bool insideImage = value >= base && value < base + image.sizeOfImage;
        if (!gameDataReady)
        {
            if (value == 0) return Done(std::move(r), ProbeVerdict::Inconclusive, "null before game data is ready; checked again at GameDataReady");
            return Done(std::move(r), ProbeVerdict::Inconclusive, "set before game data is ready; checked again at GameDataReady");
        }
        if (value == 0) return Done(std::move(r), ProbeVerdict::Inconsistent, "still null after GameDataReady");
        if (value % 8 != 0) return Done(std::move(r), ProbeVerdict::Inconsistent, "the value is not an aligned object pointer");
        // Where the object lives is recorded, not judged: whether the engine allocates it on the heap or in the
        // image's own data (static storage) is not established, so only the content checks below decide (RL-0012).
        if (insideImage)
        {
            const auto targetRva = value - base;
            const auto* target = image.SectionOf(targetRva);
            r.facts.emplace_back("Points to", "image RVA " + Hex(targetRva, 8) + (target ? " in " + Describe(*target) : " (no section)"));
        }
        else r.facts.emplace_back("Points to", "outside the image");
        if (!checkDataHandler)
            return Done(std::move(r), ProbeVerdict::Inconclusive, "plausible object pointer; no consistency check is defined for this global");

        const auto state = pluginmanager::ReadLoadedFiles(memory, value);
        r.facts.emplace_back("Full plugins", std::to_string(state.full.size()));
        r.facts.emplace_back("Light plugins", std::to_string(state.light.size()));
        std::string first;
        for (std::size_t i = 0; i < state.full.size() && i < 3; ++i) first += (i ? ", " : "") + state.full[i].name;
        if (!first.empty()) r.facts.emplace_back("First plugins", first);
        for (std::size_t i = 0; i < state.problems.size() && i < 3; ++i) r.facts.emplace_back("Problem", state.problems[i]);

        if (!state.Complete())
            return Done(std::move(r), ProbeVerdict::Inconsistent, "the pointed-to object fails the loaded-file checks of the documented layout");
        if (state.full.empty() || Lower(state.full[0].name) != "fallout4.esm")
            return Done(std::move(r), ProbeVerdict::Inconsistent, "the first full plugin is not Fallout4.esm");
        return Done(std::move(r), ProbeVerdict::Consistent,
                    "points to an object whose plugin lists pass every check, starting with Fallout4.esm at index 0x00");
    }

    std::optional<ContainingFunction> FindFunction(const pluginmanager::MemoryReader& memory, std::uint64_t base,
                                                   const ImageInfo& image, std::uint64_t rva)
    {
        const std::uint32_t count = image.RuntimeFunctionCount();
        if (!image.valid || count == 0) return std::nullopt;
        const std::uint64_t pdata = base + image.exceptionRva;
        std::uint32_t lo = 0, hi = count;
        RuntimeFunction found{};
        bool have = false;
        while (lo < hi)
        {
            const std::uint32_t mid = lo + (hi - lo) / 2;
            RuntimeFunction f;
            if (!memory.Read(pdata + 12ull * mid, &f, sizeof f)) return std::nullopt;
            if (f.begin <= rva) { found = f; have = true; lo = mid + 1; }
            else hi = mid;
        }
        if (!have || rva >= found.end) return std::nullopt;
        ContainingFunction r{ found.begin, found.end, found.begin, false };
        // UNWIND_INFO: version|flags, prolog size, code count, frame; codes (2 bytes each, count padded to even);
        // with UNW_FLAG_CHAININFO the parent RUNTIME_FUNCTION follows the codes.
        RuntimeFunction cur = found;
        for (int link = 0; link < 8; ++link)
        {
            std::uint8_t header[4] = {};
            if (!memory.Read(base + cur.unwind, header, sizeof header)) break;
            if (((header[0] >> 3) & 0x4) == 0) break;
            const std::uint32_t codes = (header[2] + 1u) & ~1u;
            RuntimeFunction parent;
            if (!memory.Read(base + cur.unwind + 4 + 2ull * codes, &parent, sizeof parent)) break;
            r.chained = true;
            r.primary = parent.begin;
            cur = parent;
        }
        return r;
    }

    std::vector<DirectReference> FindDirectReferences(const pluginmanager::MemoryReader& memory, std::uint64_t base,
                                                      const ImageInfo& image, std::uint32_t targetRva, std::size_t limit)
    {
        std::vector<DirectReference> found;
        constexpr std::size_t kChunk = 0x10000;
        std::vector<std::uint8_t> buffer(kChunk + 4);
        for (const auto& section : image.sections)
        {
            if (!section.Executable() || section.virtualSize < 5) continue;
            const std::uint64_t end = static_cast<std::uint64_t>(section.rva) + section.virtualSize;
            for (std::uint64_t at = section.rva; at + 5 <= end && found.size() < limit; at += kChunk)
            {
                // Each chunk also reads the 4 bytes after it, so an instruction straddling the boundary is seen once.
                const std::size_t size = static_cast<std::size_t>(std::min<std::uint64_t>(kChunk + 4, end - at));
                if (!memory.Read(base + at, buffer.data(), size)) continue;   // unreadable page: skip, never fault
                const std::size_t starts = std::min<std::size_t>(kChunk, size - 4);
                for (std::size_t i = 0; i < starts && found.size() < limit; ++i)
                {
                    const auto op = buffer[i];
                    if (op != 0xE8 && op != 0xE9) continue;
                    std::int32_t rel = 0;
                    std::memcpy(&rel, &buffer[i + 1], 4);
                    const std::int64_t target = static_cast<std::int64_t>(at + i + 5) + rel;
                    if (target == static_cast<std::int64_t>(targetRva))
                        found.push_back({ static_cast<std::uint32_t>(at + i), op == 0xE9 });
                }
            }
        }
        return found;
    }

    std::string DescribeCallSite(const pluginmanager::MemoryReader& memory, std::uint64_t base, std::uint64_t returnRva,
                                 std::uint64_t targetRva)
    {
        if (returnRva < 7) return "unreadable";
        std::uint8_t b[7] = {};   // b[6] is the byte just before the return address
        if (!memory.Read(base + returnRva - 7, b, sizeof b)) return "unreadable";
        auto rel32 = [&](int at) {
            std::int32_t v = 0;
            std::memcpy(&v, b + at, 4);
            return v;
        };
        if (b[2] == 0xE8)   // call rel32
        {
            const auto target = static_cast<std::uint64_t>(static_cast<std::int64_t>(returnRva) + rel32(3));
            if (target == targetRva) return "direct call";
            return "call to RVA " + Hex(target, 8) + " (reaches the lookup from there; e.g. a tail jump)";
        }
        if (b[1] == 0xFF && b[2] == 0x15)   // call [rip+disp32]
            return "indirect call through the pointer at RVA " + Hex(static_cast<std::uint64_t>(static_cast<std::int64_t>(returnRva) + rel32(3)), 8);
        if (b[1] == 0xFF && b[2] >= 0x90 && b[2] <= 0x97 && b[2] != 0x94)   // call [reg+disp32]: vtable or table slot
            return "call through [register+" + Hex(static_cast<std::uint32_t>(rel32(3)), 1) + "] (virtual or table call)";
        if (b[4] == 0xFF && b[5] >= 0x50 && b[5] <= 0x57 && b[5] != 0x54)   // call [reg+disp8]
            return "call through [register+" + Hex(b[6], 1) + "] (virtual or table call)";
        if (b[5] == 0xFF && b[6] >= 0xD0 && b[6] <= 0xD7)   // call reg (with or without a REX prefix before it)
            return "call through a register";
        return "not a recognised call form";
    }
}
