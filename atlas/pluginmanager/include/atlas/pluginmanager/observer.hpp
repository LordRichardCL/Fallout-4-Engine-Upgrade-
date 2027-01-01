#pragma once
// Atlas.PluginManager (observer): reads the engine's loaded-file lists through an abstract memory reader and
// compares them with the offline load-order projection. Read-only by construction: the reader interface has no
// write operation. Portable, so it is unit-tested against fake engine memory on any OS.
//
// Layout values come from docs/atlas/STRUCTURE_DATABASE.md (corroborated by F4SE 0.6.23 and CommonLibF4, not yet
// verified in-engine). They are only used once the TESDataHandler singleton is at least 'located'.

#include "atlas/research/load_order.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace atlas::pluginmanager
{
    class MemoryReader
    {
    public:
        virtual ~MemoryReader() = default;
        /// Copies `size` bytes at `address` into `out`. Returns false (never throws, never faults) if unreadable.
        virtual bool Read(std::uint64_t address, void* out, std::size_t size) const = 0;
    };

    struct EngineLayout
    {
        std::uint64_t filesArray = 0xFC0;        ///< TESDataHandler::compiledFileCollection.files (full plugins)
        std::uint64_t smallFilesArray = 0xFD8;   ///< ...compiledFileCollection.smallFiles (light plugins)
        std::uint64_t arrayData = 0x00;          ///< BSTArray data pointer
        std::uint64_t arraySize = 0x10;          ///< BSTArray element count (uint32)
        std::uint64_t fileName = 0x070;          ///< TESFile name, char[MAX_PATH]
        std::size_t fileNameCapacity = 260;
        std::uint64_t fileRecordFlags = 0x334;   ///< uint32
        std::uint64_t fileCompileIndex = 0x370;  ///< uint8
        std::uint64_t fileSmallIndex = 0x372;    ///< uint16
        std::uint32_t maxEntries = 8192;         ///< sanity limit for array sizes
        /// TESDataHandler +0xFB0: BSSimpleList<TESFile*> of every known file (F4SE `modList.modInfoList`, the list
        /// F4SE's co-save walks, RL-0043). Inline head node: item pointer at +0, next-node pointer at +8.
        std::uint64_t fileList = 0xFB0;
        std::uint64_t listItem = 0x0;
        std::uint64_t listNext = 0x8;
        std::uint32_t maxListNodes = 16384;      ///< sanity limit; also stops a corrupt (cyclic) list
    };

    struct ObservedFile
    {
        std::string name;
        std::uint8_t compileIndex = 0;
        std::uint16_t smallFileCompileIndex = 0;
        std::uint32_t recordFlags = 0;
        std::uint32_t position = 0;   ///< index in the array it was read from
        bool light = false;           ///< read from smallFiles
    };

    struct ObservedState
    {
        std::vector<ObservedFile> full;
        std::vector<ObservedFile> light;
        std::vector<std::string> problems;   ///< unreadable memory or implausible values; never guessed around
        [[nodiscard]] bool Complete() const noexcept { return problems.empty(); }
    };

    /// Reads both file arrays of the TESDataHandler at `dataHandler`.
    [[nodiscard]] ObservedState ReadLoadedFiles(const MemoryReader& memory, std::uint64_t dataHandler, const EngineLayout& layout = {});

    struct ListedFile
    {
        std::string name;
        std::uint8_t compileIndex = 0;
        std::uint16_t smallFileCompileIndex = 0;
        std::uint32_t recordFlags = 0;
        [[nodiscard]] bool Active() const noexcept { return compileIndex != 0xFF; }          ///< F4SE ModInfo::IsActive
        [[nodiscard]] bool Light() const noexcept { return (recordFlags & 0x200) != 0; }     ///< F4SE ModInfo::IsLight
        /// How the MediumMasters mod leaves a medium plugin in memory: index FD, medium flag, not light (RL-0050).
        [[nodiscard]] bool Medium() const noexcept { return compileIndex == 0xFD && (recordFlags & 0x600) == 0x400; }
    };

    struct FileListState
    {
        std::vector<ListedFile> files;       ///< in list order (the order F4SE writes its co-save plugin list)
        std::vector<std::string> problems;
    };

    /// Reads TESDataHandler's file list (read-only, bounded). Gate G1 evidence: which order F4SE saves plugins in.
    [[nodiscard]] FileListState ReadFileList(const MemoryReader& memory, std::uint64_t dataHandler, const EngineLayout& layout = {});

    struct FileListReport
    {
        std::uint32_t listed = 0;
        std::uint32_t active = 0;
        std::uint32_t activeFull = 0;
        std::uint32_t activeLight = 0;
        std::uint32_t activeMedium = 0;   ///< in the list but, by the mod's design, in neither array; not compared
        bool fullOrderMatches = false;    ///< active full files appear in the files array's order
        bool lightOrderMatches = false;   ///< active light files appear in the smallFiles array's order
        bool fullBeforeLight = false;     ///< every active full file comes before every active light file
        std::vector<std::string> differences;            ///< first few order differences, readable
        std::map<std::uint16_t, std::uint32_t> fullSmallIndexValues;   ///< +0x372 on full files: value -> count
    };

    /// Compares the list with the arrays. Pure; never reads memory.
    [[nodiscard]] FileListReport CompareFileList(const FileListState& list, const ObservedState& arrays, std::size_t maxDifferences = 10);

    /// Usable full-plugin slots: 0x00..0xFD. 0xFE marks light plugins and 0xFF forms created in game (RL-0027).
    inline constexpr std::uint32_t kMaxFullPlugins = 0xFE;
    /// Light plugins: 12 bits of the form ID hold the light index (0x131FA0, RL-0025).
    inline constexpr std::uint32_t kMaxLightPlugins = 0x1000;

    /// A loaded file whose array position does not fit its form ID slot. The engine does not check this: the slot
    /// is the position truncated (RL-0027), so the file's form IDs collide with another file or a reserved prefix.
    struct LimitFinding
    {
        std::string name;
        bool light = false;
        std::uint32_t position = 0;   ///< index in the engine's array
        std::string slot;             ///< the slot its form IDs actually get ("0x00", "FE:000")
        std::string collidesWith;     ///< what else uses that slot
    };

    struct LimitCheck
    {
        std::uint32_t fullCount = 0;
        std::uint32_t lightCount = 0;
        bool fullOver = false;
        bool lightOver = false;
        std::vector<LimitFinding> overLimit;   ///< every file past a limit, in array order (full first)
        /// Full files whose forms get index 0xFD, the prefix previs culling also uses for the engine's runtime
        /// precombined meshes (RL-0045). Within the limit this is the 254th full plugin.
        std::vector<LimitFinding> previsIndex;
    };

    inline constexpr const char* kPrevisIndexEffect =
        "previs culling also registers the engine's runtime precombined meshes under index FD, and looks FD IDs up "
        "directly, so this plugin's references share that ID space (RL-0045; effect in game unverified). "
        "Moving one full plugin earlier, merging or converting one to light (ESL) frees it";

    /// Read-only: compares the observed array sizes with the slot limits. Never changes anything.
    [[nodiscard]] LimitCheck CheckLimits(const ObservedState& observed);

    struct ComparisonLine
    {
        std::string name;
        std::string predicted;   ///< "0x2A", "FE:012" or "-"
        std::string observed;    ///< same notation, or "-"
        bool match = false;
    };

    struct Comparison
    {
        std::vector<ComparisonLine> lines;
        std::uint32_t matches = 0;
        std::uint32_t mismatches = 0;
        std::uint32_t onlyPredicted = 0;
        std::uint32_t onlyObserved = 0;
    };

    /// Compares predicted slots (atlas-inspect loadorder model) with what the engine assigned.
    [[nodiscard]] Comparison Compare(const research::Projection& predicted, const ObservedState& observed);

    [[nodiscard]] std::string SlotText(bool light, std::uint32_t index);
}
