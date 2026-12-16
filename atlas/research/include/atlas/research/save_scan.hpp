#pragma once
// B8 research (save format), READ-ONLY and layout-free. No save-file layout is assumed: the scan only looks for plugin
// file names stored as Bethesda-style strings (uint16 little-endian length, then that many ASCII bytes, ending in
// .esm/.esp/.esl) and reports where they are, how they group, and the raw bytes in front of each group. Those bytes
// are candidates for a count field; the scan says whether they equal the group's length, but does not decide.
//
// It reads a copy of a save; it never writes anything.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace atlas::research
{
    struct SaveNameRun
    {
        std::uint64_t offset = 0;                ///< offset of the first name's length prefix
        std::vector<std::string> names;          ///< consecutive names, each immediately following the previous
        std::vector<std::uint8_t> before;        ///< up to 8 bytes immediately before the run
        bool byteBeforeIsCount = false;          ///< the byte before the run equals names.size()
        bool u16BeforeIsCount = false;           ///< the uint16 LE before the run equals names.size()
        std::uint64_t end = 0;                   ///< offset just past the last name
    };

    struct SaveScan
    {
        std::uint64_t size = 0;
        std::vector<std::uint8_t> head;          ///< first 64 bytes
        std::vector<SaveNameRun> runs;           ///< every run of plugin names, in file order
        std::size_t names = 0;                   ///< names found in total
        std::vector<std::uint8_t> afterLastRun;  ///< up to 32 bytes after the last run
    };

    [[nodiscard]] SaveScan ScanSave(const std::vector<std::uint8_t>& bytes);
    [[nodiscard]] std::optional<SaveScan> ScanSaveFile(const std::filesystem::path& path, std::string* problem = nullptr);
}
