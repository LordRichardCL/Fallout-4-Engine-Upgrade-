#pragma once
// Atlas.Identity: the pure logic of A4 index sharing (docs/atlas/PROPOSAL_A4_INDEX_SHARING.md, RL-0049).
//
// Portable and engine-free: no hook, no game memory, no file access. The dry run uses the registry in memory to measure
// a plan. The translator is what a future C2 hook would call; today only its tests do, against a model of the engine.
//
// Two rules make sharing safe:
//   1. A record keeps its own 24-bit local ID inside the slot whenever that ID is free. The engine names FaceGen, face
//      textures, SCOL meshes, voice files and previs entries after those bits, so a kept ID needs no further change.
//   2. An assignment never changes. A packed ID always means the same record, whatever the load order does later.

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace atlas::identity
{
    inline constexpr std::uint32_t kLocalMask = 0x00FFFFFF;
    inline constexpr std::uint32_t kFirstMovedLocal = 0x000800;   ///< moved records never go below this
    inline constexpr std::uint32_t kReservedLocal = 0xFFFFFF;     ///< "no such record": never assigned

    /// A record as its plugin file names it.
    struct RecordId
    {
        std::string plugin;        ///< as given when it was registered
        std::uint32_t local = 0;   ///< low 24 bits of its file form ID
        friend bool operator==(const RecordId&, const RecordId&) = default;
    };

    struct ShareRequest
    {
        std::string plugin;
        std::vector<std::uint32_t> mustKeep;   ///< records the engine finds by their local ID: they may not move
        std::vector<std::uint32_t> others;     ///< every other new record (may repeat mustKeep; ignored then)
    };

    struct ShareResult
    {
        std::string plugin;
        bool accepted = false;
        std::string refusal;                      ///< why not; nothing was assigned for this plugin
        std::optional<std::uint32_t> conflict;    ///< the first mustKeep ID that is taken
        std::uint64_t kept = 0;    ///< records whose packed ID equals their local ID
        std::uint64_t moved = 0;   ///< records that had to take another ID
    };

    /// (plugin, local ID) <-> packed ID in one slot's 24-bit space. Append-only. Plugin names compare case-insensitively.
    class Registry
    {
    public:
        /// Assigns the new records of `requests`, in order. All mustKeep IDs are placed before any other record, so an
        /// ordinary record never takes an ID that a later plugin in the same call must keep. A plugin with a mustKeep ID
        /// that is taken is refused as a whole. Records already registered keep their assignment.
        std::vector<ShareResult> Extend(const std::vector<ShareRequest>& requests);

        [[nodiscard]] std::optional<std::uint32_t> Packed(const std::string& plugin, std::uint32_t local) const;
        [[nodiscard]] std::optional<RecordId> Original(std::uint32_t packed) const;
        [[nodiscard]] bool Contains(const std::string& plugin) const;
        [[nodiscard]] std::size_t Records() const noexcept { return m_byPacked.size(); }

        /// Text form: a version line, then "plugin<TAB>local<TAB>packed" per record, sorted by packed ID.
        [[nodiscard]] std::string Serialize() const;
        /// Reads Serialize()'s text. Any malformed line, duplicate or out-of-range ID refuses the whole text: a registry
        /// that is partly wrong would hand a save's forms to the wrong records.
        [[nodiscard]] static std::optional<Registry> Parse(const std::string& text, std::vector<std::string>& errors);

    private:
        struct Plugin
        {
            std::string name;
            std::unordered_map<std::uint32_t, std::uint32_t> packedByLocal;
        };
        [[nodiscard]] std::size_t PluginIndex(const std::string& name);
        void Assign(std::size_t plugin, std::uint32_t local, std::uint32_t packed);
        [[nodiscard]] std::optional<std::uint32_t> NextMoved();

        std::vector<Plugin> m_plugins;
        std::map<std::string, std::size_t> m_pluginByName;                                       // lower case
        std::unordered_map<std::uint32_t, std::pair<std::size_t, std::uint32_t>> m_byPacked;   // packed -> plugin, local
        std::uint32_t m_nextMoved = kReservedLocal - 1;   // moved records fill the space from the top down
    };

    /// What the converter 0x131FA0 reads from the plugin file object it is given (TESFile offsets: RL-0025, RL-0030).
    struct OwnerFile
    {
        /// The ORIGINAL file object. The engine reads through per-thread copies while cells stream in (0x132B60), and each
        /// copy links to its original at +0x08. The caller must follow that link to the end first: a copy's own address
        /// is in no table, so its records would resolve to nothing, but only during play (RL-0049).
        const void* root = nullptr;
        std::uint8_t index = 0xFF;       ///< +0x370
        bool light = false;              ///< +0x334 bit 9
        std::uint16_t lightIndex = 0;    ///< +0x372
    };

    /// The engine's own conversion (RL-0025).
    [[nodiscard]] std::uint32_t EngineRuntimeId(const OwnerFile& owner, std::uint32_t id) noexcept;

    /// The C2 replacement for that conversion. Built after the indices are assigned; read-only (thread-safe) afterwards.
    class Translator
    {
    public:
        /// `registry` must outlive the translator.
        Translator(const Registry& registry, std::uint8_t slotIndex, const void* slotRoot) noexcept
            : m_registry(&registry), m_slotIndex(slotIndex), m_slotRoot(slotRoot) {}

        void AddSharing(const void* root, const std::string& plugin);
        /// A loaded plugin that has an index of its own. Needed only for plugins the registry knows: a save made while
        /// such a plugin shared names its forms under the slot.
        void AddOwnIndex(const std::string& plugin, const OwnerFile& file);

        /// File-local ID -> runtime ID.
        ///   - any file whose index is not the slot's, and light files: exactly the engine's result;
        ///   - a sharing plugin: its packed ID under the slot, or the reserved ID for a record it does not have;
        ///   - the slot itself (a packed ID read back from a save): the record's ID NOW, wherever its plugin is now.
        [[nodiscard]] std::uint32_t ToRuntime(const OwnerFile& owner, std::uint32_t id) const;

    private:
        [[nodiscard]] std::uint32_t Slot(std::uint32_t local) const noexcept
        { return static_cast<std::uint32_t>(m_slotIndex) << 24 | local; }

        const Registry* m_registry;
        std::uint8_t m_slotIndex;
        const void* m_slotRoot;
        std::unordered_map<const void*, std::string> m_sharing;
        std::unordered_set<std::string> m_sharingNames;   // lower case
        std::map<std::string, OwnerFile> m_ownIndex;   // lower case
    };
}
