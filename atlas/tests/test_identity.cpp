// Atlas.Identity tests: the registry's rules, and the translator run against a small model of the engine.
//
// The model reproduces only behaviour recorded in RESEARCH_LOG.md (index bytes, the FF skip, per-thread file copies, the page cache,
// ClearData and a second CompileFiles, the save's plugin list and ID conversion). It is a design check, not evidence
// about the game: what holds here must still be shown in game.
#include "atlas/identity/identity.hpp"
#include "atlas_test.hpp"

#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <set>

using namespace atlas::identity;

namespace
{
    struct File
    {
        std::string name;
        std::vector<std::uint32_t> records;   // new records, file-local
        bool light = false;
        std::uint8_t index = 0xFF;
        std::uint16_t lightIndex = 0;
        File* parent = nullptr;   // TESFile +0x08: set on per-thread copies
    };

    struct Save
    {
        std::vector<std::string> plugins;   // the full plugins written: an 8-bit count
        std::vector<std::uint32_t> ids;     // runtime IDs at save time
    };

    class Engine
    {
    public:
        std::vector<std::unique_ptr<File>> list;   // load order
        std::vector<File*> compiled;               // the full-plugin array
        std::map<std::uint32_t, std::string> forms;   // runtime ID -> "plugin:local"
        std::vector<std::string> collisions, neverLoaded;

        std::map<std::uint32_t, std::string> pageCache;   // 64 KB pages of plugin files, by key

        // The A4 changes; empty = the unmodified game.
        std::function<std::uint8_t(File&, std::uint8_t)> c1;
        std::function<void()> afterIndices;
        std::function<std::uint32_t(const File&, std::uint32_t)> c2;
        std::optional<std::uint8_t> c3;
        std::optional<std::uint8_t> c5;   // files with this index get no page cache

        File& Add(const std::string& name, std::vector<std::uint32_t> records, bool light = false)
        {
            list.push_back(std::make_unique<File>());
            auto& f = *list.back();
            f.name = name;
            f.records = std::move(records);
            f.light = light;
            return f;
        }

        // RL-0047 A: index = array position & 0xFF; then the records, in load order, skipping index FF.
        void CompileFiles()
        {
            std::uint16_t lights = 0;
            for (auto& f : list)
            {
                if (f->light) { f->index = 0xFE; f->lightIndex = lights++; continue; }
                compiled.push_back(f.get());
                const auto position = static_cast<std::uint8_t>(compiled.size() - 1);
                f->index = c1 ? c1(*f, position) : position;
            }
            if (afterIndices) afterIndices();
            for (auto& f : list)
            {
                if (f->index == 0xFF) { neverLoaded.push_back(f->name); continue; }
                for (const auto local : f->records)
                {
                    const auto id = ToRuntime(*f, local);
                    const auto [it, added] = forms.try_emplace(id, Label(f->name, local));
                    if (!added) collisions.push_back(it->second + " / " + Label(f->name, local));
                }
            }
        }

        // RL-0049: a game reset empties the array and sets every index to FF, then CompileFiles runs again.
        void ClearData()
        {
            for (auto* f : compiled) f->index = 0xFF;
            compiled.clear();
            forms.clear();
            collisions.clear();
            neverLoaded.clear();
        }

        // RL-0049: other threads read through a copy with the same index and a link to the original.
        std::unique_ptr<File> ThreadCopy(File& original) const
        {
            auto copy = std::make_unique<File>(original);
            copy->parent = &original;
            return copy;
        }

        std::uint32_t ToRuntime(const File& f, std::uint32_t id) const
        {
            return c2 ? c2(f, id) : EngineRuntimeId({ &f, f.index, f.light, f.lightIndex }, id);
        }

        // RL-0050: one cache for all plugin files. Its key is the file's index byte and the page number, not the file. A
        // light file is never attached to it (0x1304E0), and reads from disk.
        std::string ReadPage(const File& f, std::uint32_t page)
        {
            const auto onDisk = f.name + "@" + std::to_string(page);
            if (f.index == 0xFE || (c5 && f.index == *c5)) return onDisk;
            return pageCache.try_emplace((std::uint32_t{ f.index } << 24 | page) + 1, onDisk).first->second;
        }

        // RL-0036/RL-0047 D: the count is one byte.
        Save SaveGame(const std::vector<std::uint32_t>& ids) const
        {
            Save s;
            const std::uint8_t count = c3 ? *c3 : static_cast<std::uint8_t>(compiled.size());
            for (std::size_t i = 0; i < count && i < compiled.size(); ++i) s.plugins.push_back(compiled[i]->name);
            s.ids = ids;
            return s;
        }

        // RL-0039: names -> files now; every saved ID through the converter; 0 when its plugin is missing.
        std::vector<std::uint32_t> LoadGame(const Save& s) const
        {
            std::vector<std::uint32_t> ids;
            for (const auto id : s.ids)
            {
                const auto position = id >> 24;
                const File* file = nullptr;
                if (position < s.plugins.size())
                    for (const auto* f : compiled)
                        if (f->name == s.plugins[position]) file = f;
                ids.push_back(file ? ToRuntime(*file, id) : 0);
            }
            return ids;
        }

        std::string At(std::uint32_t id) const
        {
            const auto it = forms.find(id);
            return it == forms.end() ? "" : it->second;
        }

        static std::string Label(const std::string& name, std::uint32_t local)
        {
            char b[16];
            std::snprintf(b, sizeof b, ":%06X", local);
            return name + b;
        }
    };

    // A4 on that engine. `keep` real plugins keep their index, the slot takes the next one, the rest share.
    struct Atlas
    {
        Registry registry;
        std::unique_ptr<Translator> translator;
        std::set<std::string> sharing;
        std::vector<ShareResult> results;

        void Install(Engine& e, std::size_t keep, bool followParent = true)
        {
            std::vector<ShareRequest> requests;
            std::size_t real = 0;
            File* slot = nullptr;
            sharing.clear();
            for (auto& f : e.list)
            {
                if (f->light) continue;
                if (f->name == "AtlasSlot01.esp") { slot = f.get(); continue; }
                if (real++ < keep) continue;
                sharing.insert(f->name);
                requests.push_back({ f->name, {}, f->records });
            }
            results = registry.Extend(requests);
            const auto slotIndex = static_cast<std::uint8_t>(keep);
            e.c1 = [this, slotIndex](File& f, std::uint8_t index) { return sharing.contains(f.name) ? slotIndex : index; };
            e.afterIndices = [this, &e, slot, slotIndex] {
                translator = std::make_unique<Translator>(registry, slotIndex, slot);
                for (auto& f : e.list)
                {
                    if (sharing.contains(f->name)) translator->AddSharing(f.get(), f->name);
                    else if (f.get() != slot) translator->AddOwnIndex(f->name, { f.get(), f->index, f->light, f->lightIndex });
                }
            };
            e.c2 = [this, followParent](const File& f, std::uint32_t id) {
                const File* root = &f;
                while (followParent && root->parent) root = root->parent;
                return translator->ToRuntime({ root, f.index, f.light, f.lightIndex }, id);
            };
            e.c3 = static_cast<std::uint8_t>(keep + 1);
            e.c5 = slotIndex;
        }
    };

    std::string Mod(int i)
    {
        auto n = std::to_string(i);
        while (n.size() < 3) n.insert(n.begin(), '0');
        return "Mod" + n + ".esp";
    }

    // `kept` plugins, the slot, then `extra` more: every one defines 000800 and one ID of its own.
    void Fill(Engine& e, int kept, int extra)
    {
        for (int i = 0; i < kept + extra; ++i)
        {
            if (i == kept) e.Add("AtlasSlot01.esp", {});
            e.Add(i == 0 ? "Fallout4.esm" : Mod(i), { 0x800, 0x1000u + static_cast<std::uint32_t>(i) });
        }
    }
}

TEST_MAIN("Atlas.Identity")

TEST_CASE("registry: a record keeps its local ID when it is free, and moves to the top of the slot when it is not")
{
    Registry r;
    const auto results = r.Extend({ { "A.esp", {}, { 0x800, 0x801 } }, { "B.esp", {}, { 0x801, 0x900 } } });
    CHECK(results[0].accepted && results[1].accepted);
    CHECK_EQ(results[0].kept, 2u);
    CHECK_EQ(results[1].kept, 1u);
    CHECK_EQ(results[1].moved, 1u);
    CHECK_EQ(*r.Packed("a.ESP", 0x801), 0x801u);
    CHECK_EQ(*r.Packed("B.esp", 0x801), 0xFFFFFEu);
    CHECK_EQ(*r.Packed("B.esp", 0x900), 0x900u);
    CHECK((r.Original(0xFFFFFE) == RecordId{ "B.esp", 0x801 }));
    CHECK(!r.Original(0x802));
    CHECK(!r.Packed("C.esp", 0x800));
}

TEST_CASE("registry: records that must keep their ID go first, and a clash refuses the plugin as a whole")
{
    Registry r;
    // A's ordinary 0x900 would take B's NPC's ID if it were placed first.
    const auto results = r.Extend({ { "A.esp", { 0x850 }, { 0x900 } }, { "B.esp", { 0x900 }, {} }, { "C.esp", { 0x851, 0x850 }, { 0x852 } } });
    CHECK(results[0].accepted && results[1].accepted);
    CHECK_EQ(*r.Packed("B.esp", 0x900), 0x900u);
    CHECK_EQ(*r.Packed("A.esp", 0x900), 0xFFFFFEu);
    CHECK(!results[2].accepted);
    CHECK_EQ(*results[2].conflict, 0x850u);
    CHECK_EQ(results[2].refusal, std::string("record 000850 must keep its ID, but A.esp already has it"));
    CHECK(!r.Contains("C.esp"));
    CHECK(!r.Original(0x851));
    CHECK(!r.Original(0x852));
}

TEST_CASE("registry: assignments never change when plugins are added, updated or reordered")
{
    Registry r;
    r.Extend({ { "A.esp", {}, { 0x800 } }, { "B.esp", {}, { 0x800, 0x801 } } });
    const auto before = r.Serialize();
    // B first now, with a new record; and a new plugin that wants IDs that are taken.
    const auto results = r.Extend({ { "B.esp", {}, { 0x800, 0x801, 0x802 } }, { "N.esp", {}, { 0x800, 0x802 } }, { "A.esp", {}, { 0x800 } } });
    CHECK(results[0].accepted && results[1].accepted && results[2].accepted);
    CHECK_EQ(*r.Packed("A.esp", 0x800), 0x800u);
    CHECK_EQ(*r.Packed("B.esp", 0x800), 0xFFFFFEu);
    CHECK_EQ(*r.Packed("B.esp", 0x801), 0x801u);
    CHECK_EQ(*r.Packed("B.esp", 0x802), 0x802u);
    CHECK_EQ(*r.Packed("N.esp", 0x800), 0xFFFFFDu);
    CHECK(before != r.Serialize());
    // A moved record that a later version must keep cannot be moved back.
    const auto late = r.Extend({ { "B.esp", { 0x800 }, {} } });
    CHECK(!late[0].accepted);
    CHECK(late[0].refusal.find("was registered as FFFFFE earlier") != std::string::npos);
}

TEST_CASE("registry: reserved IDs are never handed out")
{
    Registry r;
    const auto results = r.Extend({ { "A.esp", {}, { 0x000000, 0xFFFFFF, 0x000123 } }, { "B.esp", { 0xFFFFFF }, {} } });
    CHECK(results[0].accepted);
    CHECK_EQ(*r.Packed("A.esp", 0xFFFFFF), 0xFFFFFDu);
    CHECK_EQ(*r.Packed("A.esp", 0x000123), 0x000123u);
    CHECK(!r.Original(kReservedLocal));
    CHECK(!r.Original(0));
    CHECK(!results[1].accepted);
}

TEST_CASE("registry: text round trip, and a damaged file is refused as a whole")
{
    Registry r;
    r.Extend({ { "A.esp", {}, { 0x800, 0x801 } }, { "B with space.esp", {}, { 0x801 } } });
    std::vector<std::string> errors;
    const auto text = r.Serialize();
    const auto back = Registry::Parse(text, errors);
    CHECK(back.has_value());
    CHECK(errors.empty());
    if (back)
    {
        CHECK_EQ(back->Serialize(), text);
        CHECK_EQ(*back->Packed("b WITH space.esp", 0x801), 0xFFFFFEu);
    }
    const std::string header = "# Atlas identity registry v1\n";
    for (const std::string& bad : { std::string(""), std::string("A.esp\t000800\t000800\n"), header + "A.esp\t000800\n", header + "A.esp\t800\t000800\n",
                                   header + "A.esp\t000800\tFFFFFF\n", header + "A.esp\t000800\t000800\nB.esp\t000801\t000800\n",
                                   header + "A.esp\t000800\t000800\na.ESP\t000800\t000801\n" })
    {
        errors.clear();
        CHECK(!Registry::Parse(bad, errors));
        CHECK(!errors.empty());
    }
}

TEST_CASE("model, unmodified game with 258 full plugins: one is never loaded, two collide, the save lists two names")
{
    Engine e;
    Fill(e, 257, 0);
    e.Add("Last.esp", { 0x800 });
    e.CompileFiles();
    CHECK_EQ(e.compiled.size(), 258u);
    CHECK_EQ(e.neverLoaded.size(), 1u);   // position 255 -> FF
    CHECK_EQ(e.neverLoaded.front(), Mod(255));
    CHECK_EQ(e.collisions.size(), 2u);    // positions 256 and 257 -> 00 and 01
    CHECK_EQ(e.SaveGame({}).plugins.size(), 2u);   // 258 & 0xFF
}

TEST_CASE("model, A4 with 300 full plugins: every record loads once, and the kept plugins' IDs do not change")
{
    Engine e;
    Fill(e, 252, 48);
    e.Add("Light.esl", { 0x800, 0x801 }, true);
    Atlas a;
    a.Install(e, 252);
    e.CompileFiles();
    CHECK(e.neverLoaded.empty());
    CHECK(e.collisions.empty());
    CHECK_EQ(e.forms.size(), 300u * 2 + 2);
    CHECK_EQ(e.At(0x00000800), std::string("Fallout4.esm:000800"));
    CHECK_EQ(e.At(0xFB0010FB), Mod(251) + ":0010FB");
    CHECK_EQ(e.At(0xFE000801), std::string("Light.esl:000801"));
    // The first sharing plugin keeps 000800; all of them keep the ID nobody else has.
    CHECK_EQ(e.At(0xFC000800), Mod(252) + ":000800");
    CHECK_EQ(e.At(0xFC0010FC), Mod(252) + ":0010FC");
    CHECK_EQ(e.At(0xFC00112B), Mod(299) + ":00112B");
    CHECK_EQ(e.At(0xFCFFFFFE), Mod(253) + ":000800");
    // A record the plugin does not have resolves to nothing, never to another plugin's record.
    CHECK_EQ(e.At(e.ToRuntime(*e.list[254], 0x0010FC)), std::string(""));
    CHECK_EQ(e.ToRuntime(*e.list[254], 0), 0xFC000000u);
    CHECK_EQ(e.SaveGame({}).plugins.size(), 253u);
    CHECK_EQ(e.SaveGame({}).plugins.back(), std::string("AtlasSlot01.esp"));
}

TEST_CASE("model, cell streaming: a per-thread file copy gives the same IDs only if its link to the original is followed (RL-0049)")
{
    for (const bool followParent : { true, false })
    {
        Engine e;
        Fill(e, 252, 5);
        Atlas a;
        a.Install(e, 252, followParent);
        e.CompileFiles();
        CHECK(e.collisions.empty());   // start-up looks fine either way
        auto& original = *e.list[254];
        const auto copy = e.ThreadCopy(original);
        const auto copyOfCopy = e.ThreadCopy(*copy);
        const bool same = e.ToRuntime(*copy, 0x800) == e.ToRuntime(original, 0x800) && e.ToRuntime(*copyOfCopy, 0x800) == e.ToRuntime(original, 0x800);
        CHECK_EQ(same, followParent);
        if (!followParent) CHECK_EQ(e.At(e.ToRuntime(*copy, 0x800)), std::string(""));
        // Kept plugins never depend on it.
        const auto keptCopy = e.ThreadCopy(*e.list[7]);
        CHECK_EQ(e.ToRuntime(*keptCopy, 0x800), 0x07000800u);
    }
}

TEST_CASE("model, page cache: plugins with one index read each other's pages unless they stay out of the cache (RL-0050)")
{
    for (const bool withC5 : { true, false })
    {
        Engine e;
        Fill(e, 252, 5);
        e.Add("Light.esl", { 0x800 }, true);
        Atlas a;
        a.Install(e, 252);
        if (!withC5) e.c5.reset();
        e.CompileFiles();
        int wrong = 0;
        for (int pass = 0; pass < 2; ++pass)
            for (const auto& f : e.list)
                for (const std::uint32_t page : { 0u, 1u })
                {
                    const auto copy = e.ThreadCopy(*f);   // a copy carries the index too
                    if (e.ReadPage(*f, page) != f->name + "@" + std::to_string(page)) ++wrong;
                    if (e.ReadPage(*copy, page) != f->name + "@" + std::to_string(page)) ++wrong;
                }
        // Without C5, all 5 sharing plugins get the slot plugin's pages: 5 files, 2 pages, 2 passes, original and copy.
        CHECK_EQ(wrong, withC5 ? 0 : 40);
    }
}

TEST_CASE("model, game reset: ClearData and a second CompileFiles give the same IDs again (RL-0049)")
{
    Engine e;
    Fill(e, 252, 10);
    Atlas a;
    a.Install(e, 252);
    e.CompileFiles();
    const auto first = e.forms;
    e.ClearData();
    CHECK_EQ(static_cast<int>(e.list[254]->index), 0xFF);
    e.CompileFiles();
    CHECK(e.collisions.empty() && e.neverLoaded.empty());
    CHECK(first == e.forms);
}

TEST_CASE("model, saves: forms survive a changed load order, also when a sharing plugin gets its own index back")
{
    Atlas a;
    Save save;
    std::vector<std::string> expected;
    {
        Engine e;
        Fill(e, 20, 5);
        a.Install(e, 20);
        e.CompileFiles();
        std::vector<std::uint32_t> ids;
        for (const auto& [id, name] : e.forms) { ids.push_back(id); expected.push_back(name); }
        save = e.SaveGame(ids);
        CHECK_EQ(save.plugins.size(), 21u);
        CHECK_EQ(e.LoadGame(save) == ids, true);   // same session, same IDs
    }

    // Next session: Mod003 and Mod022 are gone, so two former sharing plugins (Mod020, Mod021) fit below the slot.
    Engine e;
    for (int i = 0; i < 25; ++i)
    {
        if (i == 3 || i == 22) continue;
        if (i == 23) e.Add("AtlasSlot01.esp", {});
        e.Add(i == 0 ? "Fallout4.esm" : Mod(i), { 0x800, 0x1000u + static_cast<std::uint32_t>(i) });
    }
    a.Install(e, 21);
    e.CompileFiles();
    CHECK(e.collisions.empty());
    CHECK(!a.sharing.contains(Mod(20)) && !a.sharing.contains(Mod(21)) && a.sharing.contains(Mod(23)));
    const auto loaded = e.LoadGame(save);
    for (std::size_t i = 0; i < loaded.size(); ++i)
    {
        const bool removed = expected[i].rfind(Mod(3), 0) == 0 || expected[i].rfind(Mod(22), 0) == 0;
        CHECK_EQ(e.At(loaded[i]), removed ? std::string("") : expected[i]);
    }
}

TEST_CASE("model, saves: a plugin that starts sharing later keeps its forms, and the slot may change index")
{
    Atlas a;
    Save save;
    std::vector<std::string> expected;
    {
        Engine e;
        Fill(e, 12, 0);
        e.Add("AtlasSlot01.esp", {});
        a.Install(e, 12);
        e.CompileFiles();
        std::vector<std::uint32_t> ids;
        for (const auto& [id, name] : e.forms) { ids.push_back(id); expected.push_back(name); }
        save = e.SaveGame(ids);
    }
    Engine e;   // the same plugins, but now only 8 keep their index
    Fill(e, 8, 4);
    a.Install(e, 8);
    e.CompileFiles();
    CHECK(a.sharing.contains(Mod(11)));
    const auto loaded = e.LoadGame(save);
    for (std::size_t i = 0; i < loaded.size(); ++i) CHECK_EQ(e.At(loaded[i]), expected[i]);
}

TEST_CASE("model, saves: without C3 the save loses almost every plugin once there are more than 255")
{
    Engine e;
    Fill(e, 252, 5);
    Atlas a;
    a.Install(e, 252);
    e.c3.reset();
    e.CompileFiles();
    CHECK_EQ(e.SaveGame({}).plugins.size(), 2u);   // 258 files with the slot: & 0xFF
}
