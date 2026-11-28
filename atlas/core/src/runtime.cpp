#include "atlas/core/runtime.hpp"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <fstream>
#include <vector>

#ifdef _WIN32
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX   // windows.h min/max macros break std::min
#   endif
#   include <windows.h>
#endif

namespace atlas::core
{
    std::string RuntimeVersion::ToString() const
    {
        return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(build) + "." + std::to_string(revision);
    }

    std::optional<RuntimeVersion> RuntimeVersion::Parse(std::string_view text)
    {
        std::uint16_t parts[4] = {};
        int count = 0;
        const char* p = text.data();
        const char* end = text.data() + text.size();
        while (p < end && count < 4)
        {
            std::uint16_t value = 0;
            auto [next, ec] = std::from_chars(p, end, value);
            if (ec != std::errc{} || next == p) return std::nullopt;
            parts[count++] = value;
            p = next;
            if (p < end)
            {
                if (*p != '.') return std::nullopt;
                ++p;
            }
        }
        if (count < 3 || p != end) return std::nullopt;
        return RuntimeVersion{ parts[0], parts[1], parts[2], parts[3] };
    }

    Generation Classify(const RuntimeVersion& v) noexcept
    {
        const RuntimeVersion mmb{ v.major, v.minor, v.build, 0 };
        if (mmb == kOldGen) return Generation::OldGen;
        if (mmb >= RuntimeVersion{ 1, 10, 980, 0 }) return Generation::NextGen;
        return Generation::Unknown;
    }

    std::optional<RuntimeVersion> ReadExecutableVersion(const std::filesystem::path& exe)
    {
        std::ifstream in(exe, std::ios::binary);
        if (!in) return std::nullopt;
        std::vector<unsigned char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto u16 = [&](std::size_t o) -> std::uint32_t { std::uint16_t v; std::memcpy(&v, &data[o], 2); return v; };
        auto u32 = [&](std::size_t o) -> std::uint32_t { std::uint32_t v; std::memcpy(&v, &data[o], 4); return v; };

        if (data.size() < 0x40 || u16(0) != 0x5A4D) return std::nullopt;
        const std::size_t pe = u32(0x3C);
        if (pe + 24 > data.size() || u32(pe) != 0x00004550) return std::nullopt;
        const std::uint32_t sections = u16(pe + 6);
        const std::uint32_t optionalSize = u16(pe + 20);
        std::size_t table = pe + 24 + optionalSize;
        for (std::uint32_t i = 0; i < sections; ++i, table += 40)
        {
            if (table + 40 > data.size()) return std::nullopt;
            if (std::memcmp(&data[table], ".rsrc\0\0\0", 8) != 0) continue;
            const std::size_t raw = u32(table + 20);
            const std::size_t rawSize = u32(table + 16);
            const std::size_t limit = (std::min)(data.size(), raw + rawSize);
            for (std::size_t o = raw; o + 24 <= limit; o += 4)
            {
                if (u32(o) != 0xFEEF04BD) continue;   // VS_FIXEDFILEINFO signature
                const std::uint32_t ms = u32(o + 8), ls = u32(o + 12);
                return RuntimeVersion{ static_cast<std::uint16_t>(ms >> 16), static_cast<std::uint16_t>(ms & 0xFFFF),
                                       static_cast<std::uint16_t>(ls >> 16), static_cast<std::uint16_t>(ls & 0xFFFF) };
            }
        }
        return std::nullopt;
    }

    std::optional<std::vector<std::uint8_t>> ReadBytesAtRva(const std::filesystem::path& exe, std::uint64_t rva, std::size_t count)
    {
        std::ifstream in(exe, std::ios::binary);
        if (!in) return std::nullopt;
        unsigned char header[0x1000] = {};
        in.read(reinterpret_cast<char*>(header), sizeof header);
        const auto got = static_cast<std::size_t>(in.gcount());
        auto u16 = [&](std::size_t o) -> std::uint32_t { std::uint16_t v; std::memcpy(&v, header + o, 2); return v; };
        auto u32 = [&](std::size_t o) -> std::uint32_t { std::uint32_t v; std::memcpy(&v, header + o, 4); return v; };
        if (got < 0x40 || u16(0) != 0x5A4D) return std::nullopt;
        const std::size_t pe = u32(0x3C);
        if (pe + 24 > got || u32(pe) != 0x00004550) return std::nullopt;
        const std::uint32_t sections = u16(pe + 6);
        std::size_t table = pe + 24 + u16(pe + 20);
        for (std::uint32_t i = 0; i < sections; ++i, table += 40)
        {
            if (table + 40 > got) return std::nullopt;
            const std::uint64_t va = u32(table + 12), rawSize = u32(table + 16), raw = u32(table + 20);
            if (rva < va || rva + count > va + rawSize) continue;   // must be fully backed by file data
            std::vector<std::uint8_t> bytes(count);
            in.clear();
            in.seekg(static_cast<std::streamoff>(raw + (rva - va)));
            in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(count));
            if (static_cast<std::size_t>(in.gcount()) != count) return std::nullopt;
            return bytes;
        }
        return std::nullopt;
    }

    std::optional<RuntimeVersion> DetectHostRuntime()
    {
#ifdef _WIN32
        wchar_t path[MAX_PATH] = {};
        const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
        if (n == 0 || n == MAX_PATH) return std::nullopt;
        return ReadExecutableVersion(std::filesystem::path(path));
#else
        return std::nullopt;
#endif
    }
}
