#include "atlas/identity/identity.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>

namespace atlas::identity
{
    namespace
    {
        constexpr const char* kHeader = "# Atlas identity registry v1";

        std::string Lower(std::string s)
        {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }

        std::string Hex6(std::uint32_t v)
        {
            char b[16];
            std::snprintf(b, sizeof b, "%06X", v);
            return b;
        }

        std::optional<std::uint32_t> ParseHex6(const std::string& s)
        {
            if (s.size() != 6) return std::nullopt;
            std::uint32_t v = 0;
            for (const char c : s)
            {
                const auto u = static_cast<unsigned char>(c);
                if (!std::isxdigit(u)) return std::nullopt;
                v = v << 4 | static_cast<std::uint32_t>(std::isdigit(u) ? u - '0' : std::toupper(u) - 'A' + 10);
            }
            return v;
        }
    }

    std::size_t Registry::PluginIndex(const std::string& name)
    {
        const auto [it, added] = m_pluginByName.try_emplace(Lower(name), m_plugins.size());
        if (added) m_plugins.push_back({ name, {} });
        return it->second;
    }

    void Registry::Assign(std::size_t plugin, std::uint32_t local, std::uint32_t packed)
    {
        m_plugins[plugin].packedByLocal.emplace(local, packed);
        m_byPacked.emplace(packed, std::pair{ plugin, local });
    }

    std::optional<std::uint32_t> Registry::NextMoved()
    {
        while (m_nextMoved >= kFirstMovedLocal && m_byPacked.contains(m_nextMoved)) --m_nextMoved;
        if (m_nextMoved < kFirstMovedLocal) return std::nullopt;
        return m_nextMoved;
    }

    std::vector<ShareResult> Registry::Extend(const std::vector<ShareRequest>& requests)
    {
        std::vector<ShareResult> results(requests.size());

        // Pass 1: the IDs that may not move, all or nothing per plugin.
        for (std::size_t i = 0; i < requests.size(); ++i)
        {
            const auto& q = requests[i];
            auto& r = results[i];
            r.plugin = q.plugin;
            std::unordered_set<std::uint32_t> fresh;
            for (const auto id : q.mustKeep)
            {
                const std::uint32_t local = id & kLocalMask;
                if (const auto known = Packed(q.plugin, local))
                {
                    if (*known == local) continue;
                    r.refusal = "record " + Hex6(local) + " was registered as " + Hex6(*known) + " earlier and may not move now";
                }
                else if (local == 0 || local == kReservedLocal)
                    r.refusal = "record " + Hex6(local) + " uses a reserved local ID";
                else if (const auto taken = Original(local))
                    r.refusal = "record " + Hex6(local) + " must keep its ID, but " + taken->plugin + " already has it";
                else
                {
                    fresh.insert(local);
                    continue;
                }
                r.conflict = local;
                break;
            }
            if (r.conflict) continue;
            r.accepted = true;
            const auto plugin = PluginIndex(q.plugin);
            for (const auto local : fresh) Assign(plugin, local, local);
        }

        // Pass 2: everything else keeps its ID if it is still free, and moves otherwise.
        for (std::size_t i = 0; i < requests.size(); ++i)
        {
            auto& r = results[i];
            if (!r.accepted) continue;
            const auto plugin = PluginIndex(requests[i].plugin);
            for (const auto id : requests[i].others)
            {
                const std::uint32_t local = id & kLocalMask;
                if (m_plugins[plugin].packedByLocal.contains(local)) continue;
                if (local != 0 && local != kReservedLocal && !m_byPacked.contains(local)) { Assign(plugin, local, local); continue; }
                const auto moved = NextMoved();
                if (!moved)
                {
                    // Records already placed stay (nothing ever moves); the plugin as a whole may not share.
                    r.accepted = false;
                    r.refusal = "the slot is full";
                    break;
                }
                Assign(plugin, local, *moved);
            }
            for (const auto& [local, packed] : m_plugins[plugin].packedByLocal) ++(local == packed ? r.kept : r.moved);
        }
        return results;
    }

    std::optional<std::uint32_t> Registry::Packed(const std::string& plugin, std::uint32_t local) const
    {
        const auto p = m_pluginByName.find(Lower(plugin));
        if (p == m_pluginByName.end()) return std::nullopt;
        const auto& ids = m_plugins[p->second].packedByLocal;
        const auto it = ids.find(local & kLocalMask);
        if (it == ids.end()) return std::nullopt;
        return it->second;
    }

    std::optional<RecordId> Registry::Original(std::uint32_t packed) const
    {
        const auto it = m_byPacked.find(packed & kLocalMask);
        if (it == m_byPacked.end()) return std::nullopt;
        return RecordId{ m_plugins[it->second.first].name, it->second.second };
    }

    bool Registry::Contains(const std::string& plugin) const { return m_pluginByName.contains(Lower(plugin)); }

    std::string Registry::Serialize() const
    {
        std::vector<std::uint32_t> packed;
        packed.reserve(m_byPacked.size());
        for (const auto& [id, owner] : m_byPacked) packed.push_back(id);
        std::sort(packed.begin(), packed.end());
        std::string out = std::string(kHeader) + "\n";
        for (const auto id : packed)
        {
            const auto& [plugin, local] = m_byPacked.at(id);
            out += m_plugins[plugin].name + "\t" + Hex6(local) + "\t" + Hex6(id) + "\n";
        }
        return out;
    }

    std::optional<Registry> Registry::Parse(const std::string& text, std::vector<std::string>& errors)
    {
        const auto before = errors.size();
        Registry r;
        std::istringstream in(text);
        std::string line;
        std::size_t number = 0;
        const auto fail = [&](const std::string& why) { errors.push_back("registry line " + std::to_string(number) + ": " + why); };
        while (std::getline(in, line))
        {
            ++number;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (number == 1)
            {
                if (line != kHeader) { fail("not an Atlas identity registry v1"); return std::nullopt; }
                continue;
            }
            const auto a = line.find('\t');
            const auto b = a == std::string::npos ? a : line.find('\t', a + 1);
            if (b == std::string::npos || a == 0) { fail("expected plugin, local ID, packed ID"); continue; }
            const auto local = ParseHex6(line.substr(a + 1, b - a - 1));
            const auto packed = ParseHex6(line.substr(b + 1));
            if (!local || !packed) { fail("bad ID"); continue; }
            if (*packed == 0 || *packed == kReservedLocal) { fail("packed ID " + Hex6(*packed) + " is reserved"); continue; }
            const std::string plugin = line.substr(0, a);
            if (r.Original(*packed)) { fail("packed ID " + Hex6(*packed) + " is used twice"); continue; }
            if (r.Packed(plugin, *local)) { fail(plugin + " " + Hex6(*local) + " is registered twice"); continue; }
            r.Assign(r.PluginIndex(plugin), *local, *packed);
        }
        if (number == 0) fail("empty");
        if (errors.size() != before) return std::nullopt;
        return r;
    }

    std::uint32_t EngineRuntimeId(const OwnerFile& owner, std::uint32_t id) noexcept
    {
        if (owner.light) return 0xFE000000u | static_cast<std::uint32_t>(owner.lightIndex) << 12 | (id & 0xFFFu);
        return static_cast<std::uint32_t>(owner.index) << 24 | (id & kLocalMask);
    }

    void Translator::AddSharing(const void* root, const std::string& plugin)
    {
        m_sharing[root] = plugin;
        m_sharingNames.insert(Lower(plugin));
    }

    void Translator::AddOwnIndex(const std::string& plugin, const OwnerFile& file)
    {
        if (m_registry->Contains(plugin)) m_ownIndex[Lower(plugin)] = file;
    }

    std::uint32_t Translator::ToRuntime(const OwnerFile& owner, std::uint32_t id) const
    {
        // The fast path: one byte compare for every file that does not have the slot's index.
        if (owner.light || owner.index != m_slotIndex) return EngineRuntimeId(owner, id);
        const std::uint32_t local = id & kLocalMask;
        if (local == 0) return EngineRuntimeId(owner, id);   // a null reference stays what it is today

        if (owner.root == m_slotRoot)
        {
            // The slot has no records of its own, so this is a packed ID from a save.
            const auto record = m_registry->Original(local);
            if (!record) return Slot(kReservedLocal);
            const std::string name = Lower(record->plugin);
            if (m_sharingNames.contains(name)) return Slot(local);
            const auto own = m_ownIndex.find(name);
            return own == m_ownIndex.end() ? Slot(kReservedLocal) : EngineRuntimeId(own->second, record->local);
        }

        const auto sharing = m_sharing.find(owner.root);
        if (sharing == m_sharing.end()) return Slot(kReservedLocal);   // the slot's index, but not a planned plugin
        return Slot(m_registry->Packed(sharing->second, local).value_or(kReservedLocal));
    }
}
