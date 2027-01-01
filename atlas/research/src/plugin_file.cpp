#include "atlas/research/plugin_file.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

#include <zlib.h>

namespace atlas::research
{
    namespace
    {
        constexpr std::uint32_t Sig(const char (&s)[5])
        {
            return std::uint32_t(std::uint8_t(s[0])) | std::uint32_t(std::uint8_t(s[1])) << 8 |
                   std::uint32_t(std::uint8_t(s[2])) << 16 | std::uint32_t(std::uint8_t(s[3])) << 24;
        }

        constexpr std::uint32_t kTES4 = Sig("TES4");
        constexpr std::uint32_t kGRUP = Sig("GRUP");
        constexpr std::uint32_t kHEDR = Sig("HEDR");
        constexpr std::uint32_t kMAST = Sig("MAST");
        constexpr std::uint32_t kXXXX = Sig("XXXX");
        constexpr std::uint32_t kCELL = Sig("CELL");
        constexpr std::uint32_t kDATA = Sig("DATA");
        // Placed reference types (xEdit wbDefinitionsFO4): TESObjectREFR::InitItemImpl compares their top byte (RL-0046 B).
        constexpr std::array<std::uint32_t, 10> kReferenceTypes = { Sig("REFR"), Sig("ACHR"), Sig("PGRE"), Sig("PMIS"), Sig("PARW"),
                                                                     Sig("PBAR"), Sig("PBEA"), Sig("PCON"), Sig("PFLA"), Sig("PHZD") };
        // Records the engine names files after by local ID (RL-0046 C). Interior CELLs are added once their DATA is read.
        constexpr std::array kLocalIdNamedTypes{ Sig("NPC_"), Sig("INFO"), Sig("SCOL") };
        // Records whose ID labels a group of children in the file (RL-0050).
        constexpr std::array kParentTypes{ Sig("WRLD"), Sig("CELL"), Sig("QUST"), Sig("DIAL") };
        constexpr std::array kPrecombineMarkers{ Sig("PCMB"), Sig("XCRI") };
        constexpr std::array kPrevisMarkers{ Sig("VISI"), Sig("RVIS"), Sig("XPRI") };
        constexpr std::array kWorldTypes{ Sig("WRLD"), Sig("CELL"), Sig("LAND"), Sig("NAVM"), Sig("REFR"),
                                          Sig("ACHR"), Sig("PGRE"), Sig("PMIS"), Sig("PHZD") };
        constexpr std::size_t kHeaderSize = 24;

        struct RawHeader
        {
            std::uint32_t type = 0, size = 0, flags = 0, formId = 0;
            std::uint16_t formVersion = 0;
        };

        std::uint32_t U32(const unsigned char* p) { std::uint32_t v; std::memcpy(&v, p, 4); return v; }
        std::uint16_t U16(const unsigned char* p) { std::uint16_t v; std::memcpy(&v, p, 2); return v; }

        bool ReadHeader(std::ifstream& in, RawHeader& h)
        {
            unsigned char b[kHeaderSize];
            if (!in.read(reinterpret_cast<char*>(b), kHeaderSize)) return false;
            h.type = U32(b);
            h.size = U32(b + 4);
            h.flags = U32(b + 8);
            h.formId = U32(b + 12);
            h.formVersion = U16(b + 20);
            return true;
        }

        std::string ToLower(std::string s)
        {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }

        void ParseTes4Body(const std::vector<unsigned char>& body, PluginHeader& out, std::vector<std::string>& problems)
        {
            std::size_t pos = 0;
            std::uint32_t pendingSize = 0;   // set by XXXX for the next subrecord
            while (pos + 6 <= body.size())
            {
                const std::uint32_t type = U32(&body[pos]);
                std::uint32_t size = U16(&body[pos + 4]);
                pos += 6;
                if (pendingSize != 0) { size = pendingSize; pendingSize = 0; }
                if (pos + size > body.size())
                {
                    problems.push_back("TES4 subrecord " + FourCC(type) + " overruns the header record");
                    return;
                }
                if (type == kXXXX && size == 4) pendingSize = U32(&body[pos]);
                else if (type == kHEDR && size >= 12)
                {
                    std::memcpy(&out.version, &body[pos], 4);
                    out.numRecords = U32(&body[pos + 4]);
                    out.nextObjectId = U32(&body[pos + 8]);
                }
                else if (type == kMAST)
                {
                    const char* s = reinterpret_cast<const char*>(&body[pos]);
                    out.masters.emplace_back(s, strnlen(s, size));
                }
                pos += size;
            }
        }
    }

    namespace
    {
        std::string HexId(std::uint32_t v)
        {
            char b[16];
            std::snprintf(b, sizeof b, "%08X", v);
            return b;
        }

        // Subrecords of a record body: 4-byte type, 2-byte size (XXXX gives the next one's 32-bit size). Returns false,
        // counting nothing, unless the subrecords cover the body exactly: a marker after a malformed subrecord would
        // otherwise be missed, and a missed precombine must never let a plugin share (fail closed).
        bool ScanCellBody(const std::vector<unsigned char>& body, PluginSummary::CellMarkers& m, std::string& problem)
        {
            bool precombine = false, previs = false, hasData = false, interior = false;
            std::size_t pos = 0;
            std::uint32_t pendingSize = 0;
            while (pos + 6 <= body.size())
            {
                const std::uint32_t type = U32(&body[pos]);
                std::uint32_t size = U16(&body[pos + 4]);
                pos += 6;
                if (pendingSize != 0) { size = pendingSize; pendingSize = 0; }
                if (pos + size > body.size())
                {
                    problem = "subrecord " + FourCC(type) + " overruns the record";
                    return false;
                }
                if (type == kXXXX && size == 4) pendingSize = U32(&body[pos]);
                if (std::find(kPrecombineMarkers.begin(), kPrecombineMarkers.end(), type) != kPrecombineMarkers.end()) precombine = true;
                if (std::find(kPrevisMarkers.begin(), kPrevisMarkers.end(), type) != kPrevisMarkers.end()) previs = true;
                if (type == kDATA && !hasData)
                {
                    hasData = true;
                    interior = size == 0 || (body[pos] & 1u) != 0;   // flags; empty DATA counts as interior (fail closed)
                }
                pos += size;
            }
            if (pos != body.size())
            {
                problem = std::to_string(body.size() - pos) + " trailing byte(s) after the last subrecord";
                return false;
            }
            ++m.checked;
            if (precombine) ++m.precombine;
            if (previs) ++m.previs;
            if (interior || !hasData) ++m.interior;
            return true;
        }

        // A compressed record body is the decompressed size (u32) followed by a zlib stream.
        constexpr std::uint32_t kMaxInflated = 64u << 20;   // a CELL record is far smaller; refuse anything absurd
        bool Inflate(const std::vector<unsigned char>& stored, std::vector<unsigned char>& out, std::string& problem)
        {
            if (stored.size() < 4) { problem = "compressed record shorter than its size field"; return false; }
            const std::uint32_t expected = U32(stored.data());
            if (expected == 0 || expected > kMaxInflated) { problem = "compressed record size " + std::to_string(expected) + " out of range"; return false; }
            out.assign(expected, 0);
            uLongf produced = expected;
            const int rc = uncompress(out.data(), &produced, stored.data() + 4, static_cast<uLong>(stored.size() - 4));
            if (rc != Z_OK) { problem = "zlib error " + std::to_string(rc); return false; }
            if (produced != expected) { problem = "decompressed " + std::to_string(produced) + " bytes, expected " + std::to_string(expected); return false; }
            return true;
        }
    }

    std::string FourCC(std::uint32_t value)
    {
        std::string s(4, '?');
        for (int i = 0; i < 4; ++i)
        {
            const auto c = static_cast<char>((value >> (8 * i)) & 0xFF);
            s[static_cast<std::size_t>(i)] = std::isprint(static_cast<unsigned char>(c)) ? c : '?';
        }
        return s;
    }

    bool PluginSummary::IsLight() const
    {
        const auto ext = ToLower(path.extension().string());
        return header.IsLightFlagged() || ext == ".esl";
    }

    bool PluginSummary::IsMaster() const
    {
        const auto ext = ToLower(path.extension().string());
        return header.IsMasterFlagged() || ext == ".esm" || ext == ".esl";
    }

    ReadResult ReadPlugin(const std::filesystem::path& path, bool headerOnly)
    {
        ReadOptions options;
        options.headerOnly = headerOnly;
        return ReadPlugin(path, options);
    }

    ReadResult ReadPlugin(const std::filesystem::path& path, const ReadOptions& options)
    {
        const bool headerOnly = options.headerOnly;
        ReadResult result;
        std::error_code ec;
        const auto fileSize = std::filesystem::file_size(path, ec);
        if (ec)
        {
            result.problems.push_back("cannot read file size: " + ec.message());
            return result;
        }
        std::ifstream in(path, std::ios::binary);
        if (!in)
        {
            result.problems.push_back("cannot open file");
            return result;
        }

        PluginSummary s;
        s.path = path;
        s.fileName = path.filename().string();

        RawHeader tes4;
        if (!ReadHeader(in, tes4) || tes4.type != kTES4)
        {
            result.problems.push_back("not a TES4 plugin (missing TES4 header)");
            return result;
        }
        if (kHeaderSize + std::uint64_t(tes4.size) > fileSize)
        {
            result.problems.push_back("TES4 header record overruns the file");
            return result;
        }
        s.header.flags = tes4.flags;
        s.header.formVersion = tes4.formVersion;
        std::vector<unsigned char> body(tes4.size);
        in.read(reinterpret_cast<char*>(body.data()), static_cast<std::streamsize>(body.size()));
        ParseTes4Body(body, s.header, result.problems);

        if (!headerOnly)
        {
            const auto masterCount = static_cast<std::uint32_t>(s.header.masters.size());
            std::vector<std::uint64_t> groupEnds;   // absolute end offsets of the open groups
            std::uint64_t pos = kHeaderSize + tes4.size;
            while (pos < fileSize)
            {
                while (!groupEnds.empty() && pos >= groupEnds.back())
                {
                    if (pos > groupEnds.back()) result.problems.push_back("record crosses a group boundary");
                    groupEnds.pop_back();
                }
                if (pos + kHeaderSize > fileSize)
                {
                    result.problems.push_back("truncated header at offset " + std::to_string(pos));
                    break;
                }
                in.seekg(static_cast<std::streamoff>(pos));
                RawHeader h;
                if (!ReadHeader(in, h))
                {
                    result.problems.push_back("read error at offset " + std::to_string(pos));
                    break;
                }

                if (h.type == kGRUP)
                {
                    // The group size INCLUDES this 24-byte header; descend into the group.
                    if (h.size < kHeaderSize || pos + h.size > fileSize)
                    {
                        result.problems.push_back("invalid GRUP size at offset " + std::to_string(pos));
                        break;
                    }
                    ++s.groups;
                    groupEnds.push_back(pos + h.size);
                    pos += kHeaderSize;
                    continue;
                }

                // Ordinary record: size excludes the 24-byte header.
                const std::uint64_t end = pos + kHeaderSize + h.size;
                if (end > fileSize)
                {
                    result.problems.push_back("record " + FourCC(h.type) + " overruns the file at offset " + std::to_string(pos));
                    break;
                }
                ++s.records;
                ++s.recordsByType[FourCC(h.type)];
                if (h.flags & kFlagCompressed) ++s.compressedRecords;
                if (std::find(kWorldTypes.begin(), kWorldTypes.end(), h.type) != kWorldTypes.end()) s.touchesWorldData = true;

                const std::uint32_t masterIndex = h.formId >> 24;
                const std::uint32_t local = h.formId & 0x00FFFFFFu;
                if (masterIndex < masterCount)
                {
                    ++s.overrideRecords;
                    if (std::find(kReferenceTypes.begin(), kReferenceTypes.end(), h.type) != kReferenceTypes.end())
                        ++s.overrideRefsByMaster[masterIndex];
                }
                else
                {
                    if (masterIndex == masterCount)
                    {
                        ++s.newRecords;
                        s.minNewLocalId = std::min(s.minNewLocalId, local);
                        s.maxNewLocalId = std::max(s.maxNewLocalId, local);
                        if (local > 0xFFF) ++s.newRecordsAboveLightRange;
                        if (local < 0x800) ++s.newRecordsBelow0x800;
                    }
                    else ++s.malformedFormIds;
                    ++s.newRecordsByType[FourCC(h.type)];
                    if (options.collectNewLocalIds)
                    {
                        s.newLocalIds.push_back(local);
                        if (std::find(kLocalIdNamedTypes.begin(), kLocalIdNamedTypes.end(), h.type) != kLocalIdNamedTypes.end())
                            s.newNamedLocalIds.push_back(local);
                        if (std::find(kReferenceTypes.begin(), kReferenceTypes.end(), h.type) != kReferenceTypes.end())
                            s.newReferenceLocalIds.push_back(local);
                        if (std::find(kParentTypes.begin(), kParentTypes.end(), h.type) != kParentTypes.end())
                            s.newParentLocalIds.push_back(local);
                    }
                }
                if (options.scanCells && h.type == kCELL)
                {
                    auto& markers = masterIndex < masterCount ? s.overrideCells : s.newCells;
                    const auto before = markers;
                    std::vector<unsigned char> cell(h.size);
                    in.seekg(static_cast<std::streamoff>(pos + kHeaderSize));
                    if (!cell.empty() && !in.read(reinterpret_cast<char*>(cell.data()), static_cast<std::streamsize>(cell.size())))
                    {
                        result.problems.push_back("read error in CELL at offset " + std::to_string(pos));
                        break;
                    }
                    std::string problem;
                    bool checked = false;
                    if (h.flags & kFlagCompressed)
                    {
                        std::vector<unsigned char> inflated;
                        checked = Inflate(cell, inflated, problem) && ScanCellBody(inflated, markers, problem);
                        if (checked) ++s.compressedCells;
                    }
                    else checked = ScanCellBody(cell, markers, problem);
                    if (checked && options.collectNewLocalIds && masterIndex >= masterCount && markers.interior != before.interior)
                        s.newNamedLocalIds.push_back(local);
                    if (checked && masterIndex == 0 && masterCount > 0)
                    {
                        // Same cell, counted again for the first master: copy what this scan added.
                        auto& first = s.overrideCellsOfFirstMaster;
                        ++first.checked;
                        first.precombine += markers.precombine - before.precombine;
                        first.previs += markers.previs - before.previs;
                        first.interior += markers.interior - before.interior;
                    }
                    if (!checked)
                    {
                        ++s.uncheckedCells;
                        result.problems.push_back("CELL " + HexId(h.formId) + " not checked: " + problem);
                    }
                }
                pos = end;
            }
            s.complete = pos >= fileSize;   // every early exit above leaves pos inside the file
            if (s.newRecords == 0) s.minNewLocalId = 0;
        }

        result.summary = std::move(s);
        return result;
    }
}
