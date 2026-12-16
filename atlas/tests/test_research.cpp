#include "atlas/research/load_order.hpp"
#include "atlas/research/plugin_file.hpp"
#include "atlas/research/save_scan.hpp"
#include "atlas_test.hpp"

#include <cstring>
#include <fstream>
#include <sstream>

using namespace atlas::research;

namespace
{
    // Builders for minimal Fallout 4 plugins (form version 131, the value in the repo's dummy ESPs).
    using Bytes = std::vector<unsigned char>;

    void Append(Bytes& b, const void* p, std::size_t n) { const auto* c = static_cast<const unsigned char*>(p); b.insert(b.end(), c, c + n); }
    void U16(Bytes& b, std::uint16_t v) { Append(b, &v, 2); }
    void U32(Bytes& b, std::uint32_t v) { Append(b, &v, 4); }
    void Sig(Bytes& b, const char* s) { Append(b, s, 4); }

    Bytes Sub(const char* type, const Bytes& body)
    {
        Bytes b; Sig(b, type); U16(b, static_cast<std::uint16_t>(body.size())); Append(b, body.data(), body.size()); return b;
    }

    Bytes Record(const char* type, std::uint32_t formId, const Bytes& body, std::uint32_t flags = 0)
    {
        Bytes b; Sig(b, type); U32(b, static_cast<std::uint32_t>(body.size())); U32(b, flags); U32(b, formId); U32(b, 0); U16(b, 131); U16(b, 0);
        Append(b, body.data(), body.size()); return b;
    }

    Bytes Group(const char* label, const Bytes& contents, std::uint32_t type = 0)
    {
        Bytes b; Sig(b, "GRUP"); U32(b, static_cast<std::uint32_t>(24 + contents.size())); Sig(b, label); U32(b, type); U32(b, 0); U32(b, 0);
        Append(b, contents.data(), contents.size()); return b;
    }

    Bytes Str(const std::string& s) { Bytes b(s.begin(), s.end()); b.push_back(0); return b; }

    Bytes Tes4(const std::vector<std::string>& masters, std::uint32_t flags = 0)
    {
        Bytes hedr; float v = 1.0f; Append(hedr, &v, 4); U32(hedr, 0); U32(hedr, 0x801);
        Bytes body = Sub("HEDR", hedr);
        const auto cnam = Sub("CNAM", Str(""));
        Append(body, cnam.data(), cnam.size());
        for (const auto& m : masters)
        {
            const auto mast = Sub("MAST", Str(m));
            const auto data = Sub("DATA", Bytes(8, 0));
            Append(body, mast.data(), mast.size());
            Append(body, data.data(), data.size());
        }
        return Record("TES4", 0, body, flags);
    }

    std::filesystem::path Write(const std::filesystem::path& dir, const std::string& name, const Bytes& bytes)
    {
        std::filesystem::create_directories(dir);
        const auto p = dir / name;
        std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return p;
    }

    Bytes Concat(std::initializer_list<Bytes> parts) { Bytes b; for (const auto& p : parts) Append(b, p.data(), p.size()); return b; }

    /// The same probe validated with LOOT's esplugin (1 override record, 3 records, master Fallout4.esm).
    Bytes Probe()
    {
        const auto cell = Record("CELL", 0x01000801, Sub("EDID", Str("AtlasTestCell")));
        int32_t block = 0;
        Bytes blockLabel(4); std::memcpy(blockLabel.data(), &block, 4);
        Bytes cellBlock; Sig(cellBlock, "GRUP"); U32(cellBlock, static_cast<std::uint32_t>(24 + cell.size()));
        Append(cellBlock, blockLabel.data(), 4); U32(cellBlock, 2); U32(cellBlock, 0); U32(cellBlock, 0); Append(cellBlock, cell.data(), cell.size());
        return Concat({ Tes4({ "Fallout4.esm" }),
                        Group("WEAP", Concat({ Record("WEAP", 0x01000800, Sub("EDID", Str("AtlasTestRifle"))),
                                               Record("WEAP", 0x00012345, Sub("EDID", Str("OverriddenBaseGameWeapon"))) })),
                        Group("CELL", cellBlock) });
    }

    const auto kTmp = std::filesystem::temp_directory_path() / "atlas_research_tests";
}

TEST_CASE("records inside groups are found (the defect in the original scanner)")
{
    const auto r = ReadPlugin(Write(kTmp, "AtlasProbe.esp", Probe()));
    CHECK(r.problems.empty());
    CHECK(r.summary.has_value());
    const auto& s = *r.summary;
    CHECK_EQ(s.records, 3u);                    // esplugin: record count 3
    CHECK_EQ(s.overrideRecords, 1u);            // esplugin: count_override_records = 1
    CHECK_EQ(s.newRecords, 2u);
    CHECK_EQ(s.groups, 3u);                     // WEAP top group, CELL top group, cell block
    CHECK_EQ(s.recordsByType.at("WEAP"), 2u);
    CHECK(s.touchesWorldData);
    CHECK_EQ(s.minNewLocalId, 0x800u);
    CHECK_EQ(s.maxNewLocalId, 0x801u);
    CHECK_EQ(s.header.masters.size(), static_cast<std::size_t>(1));
    CHECK_EQ(s.header.masters[0], std::string("Fallout4.esm"));
    CHECK(!s.IsLight());
}

TEST_CASE("light detection uses flag 0x200 (esplugin and F4SE agree); 0x2 is not light")
{
    CHECK(ReadPlugin(Write(kTmp, "L200.esp", Tes4({ "Fallout4.esm" }, 0x200))).summary->IsLight());
    CHECK(!ReadPlugin(Write(kTmp, "L2.esp", Tes4({ "Fallout4.esm" }, 0x2))).summary->IsLight());
    CHECK(ReadPlugin(Write(kTmp, "Ext.esl", Tes4({ "Fallout4.esm" }))).summary->IsLight());   // .esl extension
    CHECK(ReadPlugin(Write(kTmp, "Ext.esl", Tes4({ "Fallout4.esm" }))).summary->IsMaster());
}

TEST_CASE("new records outside the light range are counted")
{
    const auto bytes = Concat({ Tes4({ "Fallout4.esm" }, 0x200),
                                Group("KYWD", Concat({ Record("KYWD", 0x01000800, {}), Record("KYWD", 0x01001000, {}),
                                                       Record("KYWD", 0x01000005, {}) })) });
    const auto s = *ReadPlugin(Write(kTmp, "TooWide.esp", bytes)).summary;
    CHECK_EQ(s.newRecordsAboveLightRange, 1u);
    CHECK_EQ(s.newRecordsBelow0x800, 1u);
}

TEST_CASE("malformed files are reported, not misread")
{
    auto bad = Probe();
    const auto weapGroupSizeField = Tes4({ "Fallout4.esm" }).size() + 4;
    bad[weapGroupSizeField + 3] = 0x7F;   // corrupt the WEAP group's size (now far beyond the file)
    const auto r = ReadPlugin(Write(kTmp, "Corrupt.esp", bad));
    CHECK(!r.problems.empty());
    CHECK(!ReadPlugin(Write(kTmp, "NotAPlugin.esp", Bytes(10, 0))).summary.has_value());
    CHECK(!ReadPlugin(kTmp / "DoesNotExist.esp").summary.has_value());
}

TEST_CASE("repo dummy ESP shape: header only, master Fallout4.esm, no records")
{
    const auto s = *ReadPlugin(Write(kTmp, "Dummy.esp", Tes4({ "Fallout4.esm" }))).summary;
    CHECK_EQ(s.records, 0u);
    CHECK_EQ(s.groups, 0u);
}

TEST_CASE("plugins.txt parsing honours '*' and comments")
{
    std::istringstream txt("# comment\n*Fallout4.esm\nInactive.esp\n*  Spaced.esp  \n\n");
    const auto entries = ParseLoadOrder(txt, true);
    CHECK_EQ(entries.size(), static_cast<std::size_t>(3));
    CHECK(entries[0].active && entries[0].name == "Fallout4.esm");
    CHECK(!entries[1].active);
    CHECK(entries[2].active && entries[2].name == "Spaced.esp");
    std::istringstream lo("Fallout4.esm\nA.esp\n");
    CHECK(ParseLoadOrder(lo, false)[1].active);
}

TEST_CASE("projection assigns full and light slots and flags ordering problems")
{
    const auto dir = kTmp / "projection";
    std::filesystem::remove_all(dir);
    Write(dir, "Fallout4.esm", Tes4({}, 0x1));
    Write(dir, "A.esp", Tes4({ "Fallout4.esm" }));
    Write(dir, "Light.esp", Tes4({ "Fallout4.esm" }, 0x200));
    Write(dir, "NeedsB.esp", Tes4({ "Fallout4.esm", "B.esp" }));   // B is ordered after it
    Write(dir, "B.esp", Tes4({ "Fallout4.esm" }));
    Write(dir, "LateMaster.esm", Tes4({ "Fallout4.esm" }, 0x1));
    const std::vector<LoadOrderEntry> order{ { "Fallout4.esm" }, { "A.esp" }, { "Light.esp" }, { "NeedsB.esp" },
                                             { "B.esp" }, { "Missing.esp" }, { "LateMaster.esm" } };
    const auto p = ProjectLoadOrder(order, dir);
    CHECK_EQ(p.fullPlugins, 5u);
    CHECK_EQ(p.lightPlugins, 1u);
    // Load order: masters first, each group in list order (observed in-engine, RL-0014).
    CHECK_EQ(p.plugins[0].name, std::string("Fallout4.esm"));
    CHECK_EQ(p.plugins[1].name, std::string("LateMaster.esm"));
    CHECK(p.plugins[0].slot->index == 0x00 && !p.plugins[0].slot->light);
    CHECK(p.plugins[1].slot->index == 0x01);                      // moved ahead of A.esp
    CHECK_EQ(p.plugins[2].name, std::string("A.esp"));
    CHECK(p.plugins[2].slot->index == 0x02);
    CHECK(p.plugins[3].slot->light && p.plugins[3].slot->index == 0x000);
    CHECK(p.plugins[4].slot->index == 0x03);                      // NeedsB.esp
    CHECK(p.plugins[5].slot->index == 0x04);                      // B.esp
    CHECK_EQ(p.plugins[6].name, std::string("Missing.esp"));
    CHECK(!p.plugins[6].found && !p.plugins[6].slot.has_value());
    bool orderingWarning = false, lateMaster = false;
    for (const auto& w : p.warnings) orderingWarning |= w.find("NeedsB.esp: master 'B.esp'") != std::string::npos;
    for (const auto& n : p.plugins[1].notes) lateMaster |= n.find("master listed after a non-master") != std::string::npos;
    CHECK(orderingWarning);
    CHECK(lateMaster);
}

TEST_CASE("an ESM-flagged .esp listed late joins the master block; light masters too (RL-0014 shape)")
{
    const auto dir = kTmp / "esmflag";
    std::filesystem::remove_all(dir);
    Write(dir, "Fallout4.esm", Tes4({}, 0x1));
    Write(dir, "JMShared.esp", Tes4({ "Fallout4.esm" }, 0x1));
    Write(dir, "the library.esp", Tes4({ "Fallout4.esm" }));
    Write(dir, "LightA.esp", Tes4({ "Fallout4.esm" }, 0x200));
    Write(dir, "Dummy_Plugin_01.esp", Tes4({ "Fallout4.esm" }, 0x1));
    Write(dir, "Dummy_Plugin_06.esp", Tes4({ "Fallout4.esm" }, 0x201));
    const std::vector<LoadOrderEntry> order{ { "Fallout4.esm" }, { "JMShared.esp" }, { "the library.esp" }, { "LightA.esp" },
                                             { "Dummy_Plugin_01.esp" }, { "Dummy_Plugin_06.esp" } };
    const auto p = ProjectLoadOrder(order, dir);
    auto slot = [&](const char* name) {
        for (const auto& pp : p.plugins)
            if (pp.name == name && pp.slot) return *pp.slot;
        return atlas::formid::RuntimeSlot{ false, 0xFFFF };
    };
    CHECK(slot("Dummy_Plugin_01.esp").index == 0x02 && !slot("Dummy_Plugin_01.esp").light);   // engine: right after JMShared
    CHECK(slot("the library.esp").index == 0x03);
    CHECK(slot("Dummy_Plugin_06.esp").light && slot("Dummy_Plugin_06.esp").index == 0x000);   // light master first
    CHECK(slot("LightA.esp").light && slot("LightA.esp").index == 0x001);
}

TEST_CASE("projection reports plugins beyond the documented 254 full-plugin capacity")
{
    const auto dir = kTmp / "capacity";
    std::filesystem::remove_all(dir);
    std::vector<LoadOrderEntry> order{ { "Fallout4.esm" } };
    Write(dir, "Fallout4.esm", Tes4({}, 0x1));
    for (int i = 1; i < 257; ++i)
    {
        const auto name = "P" + std::to_string(i) + ".esp";
        Write(dir, name, Tes4({ "Fallout4.esm" }));
        order.push_back({ name });
    }
    const auto p = ProjectLoadOrder(order, dir);
    CHECK_EQ(p.fullPlugins, 257u);
    CHECK_EQ(p.fullOverCapacity, 3u);   // 257 full plugins, 254 slots (0x00-0xFD)
    CHECK(p.plugins[253].slot.has_value() && p.plugins[253].slot->index == 0xFD);
    CHECK(!p.plugins[254].slot.has_value());
}

namespace
{
    void AddName(std::vector<std::uint8_t>& b, const std::string& n)
    {
        b.push_back(static_cast<std::uint8_t>(n.size() & 0xFF));
        b.push_back(static_cast<std::uint8_t>(n.size() >> 8));
        b.insert(b.end(), n.begin(), n.end());
    }
}

TEST_CASE("save scan: finds runs of plugin names and reports the bytes before them, assuming no layout")
{
    std::vector<std::uint8_t> b = { 'F', 'O', '4', '_', 'S', 'A', 'V', 'E', 0x11, 0x22, 0x03 };   // ... u8 count 3
    AddName(b, "Fallout4.esm");
    AddName(b, "DLCRobot.esm");
    AddName(b, "Mod.esp");
    b.push_back(0x02); b.push_back(0x00);                                                        // u16 count 2
    AddName(b, "Light.esl");
    AddName(b, "Other.ESP");                                                                     // case-insensitive
    b.push_back(0xAB);
    AddName(b, "notaplugin.txt");                                                                // ignored
    const auto s = atlas::research::ScanSave(b);
    CHECK_EQ(s.names, 5u);
    CHECK_EQ(s.runs.size(), 2u);
    CHECK_EQ(s.runs[0].offset, 11u);
    CHECK(s.runs[0].names.size() == 3 && s.runs[0].names[2] == "Mod.esp");
    CHECK(s.runs[0].byteBeforeIsCount);
    CHECK(!s.runs[0].u16BeforeIsCount);
    CHECK(s.runs[1].u16BeforeIsCount);
    CHECK(s.runs[1].byteBeforeIsCount == false);   // the byte before is 0x00 (high byte of the u16)
    CHECK_EQ(s.head.size(), 64u);
    CHECK(s.afterLastRun.size() > 0 && s.afterLastRun[0] == 0xAB);

    const auto empty = atlas::research::ScanSave({ 1, 2, 3 });
    CHECK(empty.runs.empty() && empty.names == 0);
}

TEST_MAIN("Atlas.Research")
