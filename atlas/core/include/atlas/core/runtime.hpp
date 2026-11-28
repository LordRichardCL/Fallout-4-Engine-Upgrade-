#pragma once
// Atlas.Core: runtime version identification.
// Reads the executable's VS_FIXEDFILEINFO (read-only). Atlas never assumes an address is shared between
// runtime versions, so every address lookup is keyed by the exact version returned here.

#include <compare>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace atlas::core
{
    struct RuntimeVersion
    {
        std::uint16_t major = 0, minor = 0, build = 0, revision = 0;

        auto operator<=>(const RuntimeVersion&) const = default;
        [[nodiscard]] std::string ToString() const;
        [[nodiscard]] static std::optional<RuntimeVersion> Parse(std::string_view text);   // "1.10.163" or "1.10.163.0"
    };

    /// The primary Atlas target (Old Gen). Next Gen support must never weaken guarantees for this runtime.
    inline constexpr RuntimeVersion kOldGen{ 1, 10, 163, 0 };

    enum class Generation : std::uint8_t { Unknown, OldGen, NextGen };

    /// 1.10.163 = Old Gen; >= 1.10.980 = Next Gen (first Next Gen update, April 2024); anything else Unknown.
    [[nodiscard]] Generation Classify(const RuntimeVersion& v) noexcept;

    /// Reads the file version from a PE executable's version resource. nullopt if absent or not a PE file.
    [[nodiscard]] std::optional<RuntimeVersion> ReadExecutableVersion(const std::filesystem::path& exe);

    /// Reads `count` bytes at `rva` from a PE file on disk (RVA mapped through the section table). Read-only.
    /// nullopt if the RVA is not backed by file data or the file is not a PE executable.
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> ReadBytesAtRva(const std::filesystem::path& exe, std::uint64_t rva, std::size_t count);

    /// Version of the executable hosting this process (Windows only; nullopt elsewhere).
    [[nodiscard]] std::optional<RuntimeVersion> DetectHostRuntime();
}
