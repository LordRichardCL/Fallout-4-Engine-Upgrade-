#include "atlas/research/a4_plan.hpp"
#include "atlas/research/load_order.hpp"
#include "atlas/research/medium.hpp"
#include "atlas/research/plugin_file.hpp"
#include "atlas/research/save_scan.hpp"
#include "atlas_test.hpp"

#include <algorithm>
#include <cstring>
#include <zlib.h>
#include <functional>
#include <fstream>
#include <sstream>

using namespace atlas::research;

// Stop the case on a failed precondition (the checks after it would read out of range).
#define REQUIRE(expr) do { if (!(expr)) { atlas_test::Fail(__FILE__, __LINE__, #expr); return; } } while (0)
#define REQUIRE_EQ(a, b) do { if (!((a) == (b))) { atlas_test::Fail(__FILE__, __LINE__, std::string(#a " == " #b)); return; } } while (0)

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
    // RL-0045: the plugin at FD is named, in its notes and in the warnings
    CHECK(!p.plugins[253].notes.empty() && p.plugins[253].notes[0].find("index FD") != std::string::npos);
    CHECK(std::any_of(p.warnings.begin(), p.warnings.end(), [](const std::string& w) {
        return w.find("P253.esp gets full index FD") != std::string::npos; }));
    CHECK(p.plugins[252].notes.empty());
    // RL-0047: what the engine does with the wrapped byte of each plugin beyond the limit
    REQUIRE_EQ(p.plugins[254].notes.size(), 2u);
    CHECK(p.plugins[254].notes[1].find("gets byte FE") != std::string::npos);
    REQUIRE_EQ(p.plugins[255].notes.size(), 2u);
    CHECK(p.plugins[255].notes[1].find("gets byte FF") != std::string::npos);
    CHECK(p.plugins[255].notes[1].find("records are skipped") != std::string::npos);
    REQUIRE_EQ(p.plugins[256].notes.size(), 2u);
    CHECK(p.plugins[256].notes[1].find("gets byte 00") != std::string::npos);
    CHECK(p.plugins[256].notes[1].find("BA2 archives are not registered") != std::string::npos);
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

namespace
{
    // A compressed record body as the Creation Kit writes it: decompressed size (u32), then a zlib stream.
    Bytes Compressed(const Bytes& body)
    {
        uLongf size = compressBound(static_cast<uLong>(body.size()));
        Bytes z(size);
        compress(z.data(), &size, body.data(), static_cast<uLong>(body.size()));
        z.resize(size);
        Bytes b;
        U32(b, static_cast<std::uint32_t>(body.size()));
        Append(b, z.data(), z.size());
        return b;
    }
}

TEST_CASE("cell scan: markers counted for new and override cells; compressed cells inflated; unreadable ones reported")
{
    const auto dir = kTmp / "cellscan";
    std::filesystem::remove_all(dir);
    const auto bytes = Concat({ Tes4({ "Fallout4.esm" }),
        Group("CELL", Concat({ Record("CELL", 0x01000801, Concat({ Sub("EDID", Str("A")), Sub("XCRI", Bytes(8, 0)) })),
                               Record("CELL", 0x01000802, Concat({ Sub("EDID", Str("B")), Sub("VISI", Bytes(4, 0)) })),
                               Record("CELL", 0x01000803, Sub("EDID", Str("C"))),
                               // overrides of Fallout4.esm cells: one compressed with PCMB, one plain, one corrupt
                               Record("CELL", 0x00001234, Compressed(Concat({ Sub("EDID", Str("D")), Sub("PCMB", Bytes(4, 0)) })), kFlagCompressed),
                               Record("CELL", 0x00001235, Sub("EDID", Str("E"))),
                               Record("CELL", 0x00001236, Bytes{ 16, 0, 0, 0, 1, 2, 3, 4 }, kFlagCompressed) })),
        Group("WEAP", Record("WEAP", 0x01000900, Sub("EDID", Str("W")))) });
    const auto path = Write(dir, "Cells.esp", bytes);

    ReadOptions ro;
    ro.collectNewLocalIds = true;
    ro.scanCells = true;
    const auto r = ReadPlugin(path, ro);
    REQUIRE(r.summary.has_value());
    const auto& sum = *r.summary;
    CHECK_EQ(sum.newCells.checked, 3u);
    CHECK_EQ(sum.newCells.precombine, 1u);
    CHECK_EQ(sum.newCells.previs, 1u);
    CHECK_EQ(sum.overrideCells.checked, 2u);
    CHECK_EQ(sum.overrideCells.precombine, 1u);   // found inside the compressed record
    CHECK_EQ(sum.overrideCells.previs, 0u);
    CHECK_EQ(sum.compressedCells, 1u);
    CHECK_EQ(sum.uncheckedCells, 1u);
    CHECK_EQ(r.problems.size(), 1u);   // the corrupt one, by form ID
    CHECK((sum.newLocalIds == std::vector<std::uint32_t>{ 0x801, 0x802, 0x803, 0x900 }));

    const auto plain = ReadPlugin(path);   // the default read collects none of it
    REQUIRE(plain.summary.has_value());
    CHECK(plain.summary->newLocalIds.empty());
    CHECK_EQ(plain.summary->newCells.checked + plain.summary->overrideCells.checked, 0u);
}

namespace
{
    // Fallout4.esm plus `count` - 1 full plugins P1..Pn; `body(i)` gives plugin i's records after its TES4.
    std::vector<LoadOrderEntry> FullOrder(const std::filesystem::path& dir, int count, const std::function<Bytes(int)>& body)
    {
        std::filesystem::remove_all(dir);
        std::vector<LoadOrderEntry> order{ { "Fallout4.esm" } };
        Write(dir, "Fallout4.esm", Tes4({}, 0x1));
        for (int i = 1; i < count; ++i)
        {
            const auto name = "P" + std::to_string(i) + ".esp";
            Write(dir, name, Concat({ Tes4({ "Fallout4.esm" }), body(i) }));
            order.push_back({ name });
        }
        return order;
    }
}

TEST_CASE("cell scan fails closed: malformed subrecords make a cell unreadable, never 'checked'")
{
    const auto dir = kTmp / "cellbad";
    std::filesystem::remove_all(dir);
    // 1: a subrecord claims more bytes than the record has (the PCMB after it would be missed).
    Bytes overrun; Sig(overrun, "EDID"); U16(overrun, 200); Append(overrun, "AB", 2);
    // 2: two stray bytes after the last subrecord.
    Bytes trailing = Concat({ Sub("EDID", Str("T")), Bytes{ 1, 2 } });
    const auto path = Write(dir, "BadCells.esp", Concat({ Tes4({ "Fallout4.esm" }),
        Group("CELL", Concat({ Record("CELL", 0x01000801, overrun), Record("CELL", 0x01000802, trailing),
                               Record("CELL", 0x01000803, Concat({ Sub("EDID", Str("OK")), Sub("PCMB", Bytes(4, 0)) })) })) }));
    ReadOptions ro;
    ro.scanCells = true;
    const auto r = ReadPlugin(path, ro);
    REQUIRE(r.summary.has_value());
    CHECK_EQ(r.summary->uncheckedCells, 2u);
    CHECK_EQ(r.summary->newCells.checked, 1u);    // only the well-formed one
    CHECK_EQ(r.summary->newCells.precombine, 1u);
    REQUIRE_EQ(r.problems.size(), 2u);
    CHECK(r.problems[0].find("CELL 01000801 not checked: subrecord EDID overruns the record") != std::string::npos);
    CHECK(r.problems[1].find("2 trailing byte(s)") != std::string::npos);
}

TEST_CASE("A4 dry run: under the limit nothing would share")
{
    const auto dir = kTmp / "a4under";
    const auto order = FullOrder(dir, 10, [](int) { return Bytes{}; });
    const auto plan = PlanIndexSharing(ProjectLoadOrder(order, dir), dir);
    CHECK(!plan.needed);
    CHECK(!plan.simulated);
    CHECK_EQ(plan.fullPlugins, 10u);
    CHECK(plan.sharing.empty());
}

TEST_CASE("A4 dry run: 257 full plugins, slot at FC (FD left unused), five share, a record keeps its ID when it is free, precombines excluded")
{
    const auto dir = kTmp / "a4over";
    auto order = FullOrder(dir, 256, [](int i) {
        if (i == 254)   // the second sharing plugin defines a cell with precombines
            return Group("CELL", Record("CELL", 0x01000801, Concat({ Sub("EDID", Str("X")), Sub("PCMB", Bytes(4, 0)) })));
        return Group("WEAP", Concat({ Record("WEAP", 0x01000810, Sub("EDID", Str("A"))), Record("WEAP", 0x01000805, Sub("EDID", Str("B"))),
                                      Record("WEAP", 0x00012345, Sub("EDID", Str("Override"))) }));
    });
    // P256: a master of its own that is another sharing plugin (P253); its new records have master index 2.
    Write(dir, "P256.esp", Concat({ Tes4({ "Fallout4.esm", "P253.esp" }), Group("WEAP", Record("WEAP", 0x02000800, Sub("EDID", Str("C")))) }));
    order.push_back({ "P256.esp" });

    const auto plan = PlanIndexSharing(ProjectLoadOrder(order, dir), dir);
    REQUIRE(plan.needed);
    CHECK_EQ(plan.fullPlugins, 257u);
    CHECK(!plan.slotInstalled);
    CHECK_EQ(*plan.slotIndex, 0xFCu);   // not FD: previs culling uses FD (RL-0045)
    CHECK_EQ(plan.keep, 252u);           // 0x00-0xFB keep their index
    REQUIRE_EQ(plan.warnings.size(), 1u);
    CHECK(plan.warnings[0].find("index FD is left unused") != std::string::npos);
    CHECK(plan.warnings[0].find("sharing starts at 254 full plugins") != std::string::npos);
    CHECK_EQ(plan.usable, 253u);
    REQUIRE_EQ(plan.sharing.size(), 5u);
    CHECK_EQ(plan.sharing[0].name, std::string("P252.esp"));
    CHECK_EQ(plan.sharing[0].indexToday, 0xFCu);
    CHECK_EQ(plan.sharing[1].indexToday, 0xFDu);   // today: shares the previs ID space of precombined meshes
    CHECK_EQ(plan.sharing[2].indexToday, 0xFEu);   // today: the light marker
    CHECK_EQ(plan.sharing[3].indexToday, 0xFFu);   // today: runtime forms
    CHECK_EQ(plan.sharing[4].indexToday, 0x00u);   // today: collides with Fallout4.esm

    CHECK(!plan.sharing[0].excluded);
    CHECK_EQ(plan.sharing[0].newRecords, 2u);
    CHECK_EQ(plan.sharing[0].overrideRecords, 1u);
    // P252 is first, so both its IDs are free; P253 and P255 use the same two and move to the top of the slot.
    CHECK_EQ(plan.sharing[0].idsKept, 2u);
    REQUIRE_EQ(plan.sharing[0].sample.size(), 2u);
    CHECK_EQ(plan.sharing[0].sample[0].fileLocal, 0x805u);   // sorted by file-local ID
    CHECK_EQ(plan.sharing[0].sample[0].packed, 0x805u);
    CHECK_EQ(plan.sharing[1].idsMoved, 2u);
    REQUIRE_EQ(plan.sharing[1].sample.size(), 2u);
    CHECK_EQ(plan.sharing[1].sample[1].fileLocal, 0x810u);
    CHECK_EQ(plan.sharing[1].sample[1].packed, 0xFFFFFEu);

    CHECK(plan.sharing[2].excluded);
    CHECK_EQ(plan.sharing[2].newCells.precombine, 1u);
    CHECK(plan.sharing[2].exclusionReason.find("new cells it defines") != std::string::npos);
    CHECK(plan.sharing[2].exclusionReason.find("before full position 252") != std::string::npos);
    CHECK(!plan.sharing[2].idsFit);   // not considered: it takes no IDs

    CHECK_EQ(plan.sharing[3].idsMoved, 2u);
    CHECK((plan.sharing[4].sharingMasters == std::vector<std::string>{ "P253.esp" }));
    CHECK_EQ(plan.sharing[4].idsKept, 1u);
    CHECK_EQ(plan.registryRecords, 7u);
    CHECK_EQ(plan.registryMoved, 4u);
    CHECK(plan.registryFits);
}

TEST_CASE("A4 dry run: override-only precombines and unreadable cells exclude too, with their own reason")
{
    const auto dir = kTmp / "a4cells";
    const auto order = FullOrder(dir, 5, [](int i) {
        if (i == 3)   // edits a Fallout4.esm cell that has previs (compressed, as the CK often writes it)
            return Group("CELL", Record("CELL", 0x00001234, Compressed(Concat({ Sub("EDID", Str("V")), Sub("XPRI", Bytes(8, 0)) })), kFlagCompressed));
        if (i == 4)   // a corrupt compressed cell
            return Group("CELL", Record("CELL", 0x00001235, Bytes{ 16, 0, 0, 0, 9, 9, 9, 9 }, kFlagCompressed));
        return Bytes{};
    });
    A4PlanOptions options;
    options.fullLimit = 3;
    const auto plan = PlanIndexSharing(ProjectLoadOrder(order, dir), dir, options);
    REQUIRE_EQ(plan.sharing.size(), 3u);   // P2, P3, P4
    CHECK(!plan.sharing[0].excluded);
    CHECK(plan.sharing[1].excluded);
    CHECK_EQ(plan.sharing[1].overrideCells.previs, 1u);
    CHECK_EQ(plan.sharing[1].compressedCells, 1u);
    CHECK(plan.sharing[1].exclusionReason.find("override cells only") != std::string::npos);
    // RL-0047 E: it only edits a Fallout4.esm cell, so it is a candidate (still excluded)
    CHECK(plan.sharing[1].baseGameCellCandidate);
    CHECK_EQ(plan.sharing[1].overrideCellsOfBaseGame.previs, 1u);
    CHECK(plan.sharing[1].exclusionReason.find("all of them Fallout4.esm cells") != std::string::npos);
    CHECK_EQ(plan.baseGameCellCandidates, 1u);
    CHECK(!plan.sharing[2].baseGameCellCandidate);   // unreadable cells: never a candidate
    CHECK_EQ(plan.savedFullCountToday, 5u);
    CHECK_EQ(plan.savedFullCountWithC3, 3u);   // limit 3: two kept plugins and the slot
    CHECK(plan.sharing[2].excluded);
    CHECK_EQ(plan.sharing[2].uncheckedCells, 1u);
    CHECK(plan.sharing[2].exclusionReason.find("could not be read") != std::string::npos);
}

TEST_CASE("A4 dry run: records found by their local ID keep it or clash, and edits of a sharing plugin's references exclude (RL-0046, RL-0049)")
{
    const auto dir = kTmp / "a4localid";
    const auto cell = [](std::uint32_t id, std::uint16_t flags) {
        Bytes data;
        U16(data, flags);
        return Record("CELL", id, Concat({ Sub("EDID", Str("C")), Sub("DATA", data) }));
    };
    auto order = FullOrder(dir, 7, [&](int i) {
        switch (i)
        {
        case 2: return Group("WEAP", Record("WEAP", 0x01000800, Sub("EDID", Str("A"))));   // shares
        case 3: return Concat({ Group("NPC_", Record("NPC_", 0x01000800, Sub("EDID", Str("N")))),
                                Group("INFO", Concat({ Record("INFO", 0x01000801, Bytes{}), Record("INFO", 0x01000802, Bytes{}) })),
                                Group("NPC_", Record("NPC_", 0x00012345, Sub("EDID", Str("Override")))) });   // an override does not count
        case 4: return Group("CELL", cell(0x01000800, 0x0001));   // a new interior cell
        case 5: return Group("CELL", cell(0x01000800, 0x0002));   // a new exterior cell
        default: return Bytes{};
        }
    });
    // P6 edits a reference of P2 (a sharing plugin) and one of Fallout4.esm (keeps its index).
    Write(dir, "P6.esp", Concat({ Tes4({ "Fallout4.esm", "P2.esp" }),
                                  Group("REFR", Concat({ Record("REFR", 0x01000900, Bytes{}), Record("REFR", 0x00001000, Bytes{}) })) }));
    A4PlanOptions options;
    options.fullLimit = 3;
    const auto plan = PlanIndexSharing(ProjectLoadOrder(order, dir), dir, options);
    REQUIRE_EQ(plan.sharing.size(), 5u);   // P2-P6

    CHECK(!plan.sharing[0].excluded);
    CHECK(!plan.sharing[0].localIdNamed.Any());

    // All four define 000800. P4's interior cell must keep it, so P2's weapon moves. P5's exterior cell must keep it too
    // (it labels its children's group, RL-0050), and so must P3's NPC: both clash. P3 also has dialogue, so it is placed
    // after the plugins that need no hook.
    CHECK_EQ(plan.sharing[0].idsMoved, 1u);
    const auto& npc = plan.sharing[1];
    CHECK(npc.excluded);
    CHECK(npc.exclusion == A4Exclusion::LocalIdClash);
    CHECK_EQ(npc.localIdNamed.npcs, 1u);
    CHECK_EQ(npc.localIdNamed.dialogue, 2u);
    CHECK_EQ(npc.idClash, std::string("record 000800 must keep its ID, but P4.esp already has it"));
    CHECK(npc.exclusionReason.find("ID clash (decision 5): record 000800") != std::string::npos);
    CHECK(npc.exclusionReason.find("move it before full position 2") != std::string::npos);

    CHECK(!plan.sharing[2].excluded);   // an interior cell shares now: its ID, and so its cell block, does not change
    CHECK_EQ(plan.sharing[2].localIdNamed.interiorCells, 1u);
    CHECK_EQ(plan.sharing[2].idsKept, 1u);

    CHECK(plan.sharing[3].exclusion == A4Exclusion::LocalIdClash);
    CHECK(plan.sharing[3].clashNeedsOnlyFindHooks);   // no file is named after an exterior cell of a plugin without previs
    CHECK(!npc.clashNeedsOnlyFindHooks);              // but one is after an NPC
    CHECK_EQ(plan.sharing[3].newCells.checked, 1u);
    CHECK_EQ(plan.sharing[3].localIdNamed.interiorCells, 0u);
    CHECK_EQ(plan.sharing[3].localIdNamed.cells, 1u);

    const auto& refs = plan.sharing[4];
    CHECK(refs.excluded);
    CHECK(refs.exclusion == A4Exclusion::NeedsReferenceHook);
    CHECK((refs.sharedReferenceOverrides == std::vector<std::string>{ "P2.esp (1)" }));
    CHECK(refs.exclusionReason.find("edits placed references of sharing plugins: P2.esp (1)") != std::string::npos);

    CHECK_EQ(plan.registryRecords, 2u);
    CHECK_EQ(plan.registryMoved, 1u);
    CHECK_EQ(plan.totals.withC1toC3, 2u);
    CHECK_EQ(plan.totals.withVoiceHook, 2u);
    CHECK_EQ(plan.totals.withReferenceHook, 3u);
    CHECK_EQ(plan.totals.withPrevisTest, 3u);
    CHECK_EQ(plan.totals.clashes, 2u);
    CHECK_EQ(plan.totals.clashesOnlyFind, 1u);
    CHECK_EQ(plan.totals.mediumAsIs, 5u);   // every ID is below 010000
    CHECK_EQ(plan.totals.mediumRenumber, 0u);

    // atlas-inspect a4plan prints the same plan offline
    const auto text = FormatA4Plan(plan);
    CHECK(text.find("7 full plugins, limit 3 (SIMULATED), usable 3") != std::string::npos);
    CHECK(text.find("Slot AtlasSlot01.esp at index 02 (would be added); 2 plugins keep their index") != std::string::npos);
    CHECK(text.find("the save stores 7 of 7 full plugin names today; 3 with C3") != std::string::npos);
    CHECK(text.find("EXCL") != std::string::npos && text.find("P3.esp") != std::string::npos);
    CHECK(text.find("ID clash (decision 5): record 000800 must keep its ID, but P4.esp already has it") != std::string::npos);
    CHECK(text.find("IDs: 0 kept, 1 moved") != std::string::npos);
    CHECK(text.find("Would share 2, excluded 3:") != std::string::npos);
    CHECK(text.find("ID clash 2, dialogue (needs L5) 0, edits of shared references (needs L10) 1") != std::string::npos);
    CHECK(text.find("Would share: 2 now; 2 with the voice hook (L5); 3 with the reference hook (L10) too; 3 if the previs test passes (0 Fallout4.esm-cell candidates). ID clashes: 2") != std::string::npos);
    CHECK(text.find("Of the clashes, 1 would go with the hooks L11 and L12.") != std::string::npos);
    CHECK(text.find("Medium format (RL-0050), for the same 5 plugins: 5 fit as they are, 0 after new IDs.") != std::string::npos);
    CHECK(text.find("Registry: 2 records (1 moved)") != std::string::npos);
}

TEST_CASE("A4 dry run: NPCs and SCOLs share, dialogue waits for the voice hook, and a previs candidate must keep its references (RL-0049)")
{
    const auto dir = kTmp / "a4kept";
    const auto order = FullOrder(dir, 7, [](int i) {
        switch (i)
        {
        case 2: return Concat({ Group("NPC_", Record("NPC_", 0x01000900, Sub("EDID", Str("N")))), Group("SCOL", Record("SCOL", 0x01000901, Bytes{})) });
        case 3: return Group("INFO", Record("INFO", 0x01000902, Bytes{}));
        case 4: return Concat({ Group("CELL", Record("CELL", 0x00001234, Concat({ Sub("EDID", Str("B")), Sub("XPRI", Bytes(8, 0)) }))),
                                Group("REFR", Record("REFR", 0x01000903, Bytes{})) });   // a candidate, its reference fits
        case 5: return Concat({ Group("CELL", Record("CELL", 0x00001234, Concat({ Sub("EDID", Str("B")), Sub("XPRI", Bytes(8, 0)) }))),
                                Group("REFR", Record("REFR", 0x01000902, Bytes{})) });   // a candidate whose reference clashes with P3
        case 6: return Group("CELL", Record("CELL", 0x01000A00, Concat({ Sub("EDID", Str("X")), Sub("PCMB", Bytes(4, 0)) })));
        default: return Bytes{};
        }
    });
    A4PlanOptions options;
    options.fullLimit = 3;
    const auto plan = PlanIndexSharing(ProjectLoadOrder(order, dir), dir, options);
    REQUIRE_EQ(plan.sharing.size(), 5u);   // P2-P6
    CHECK(!plan.sharing[0].excluded);
    CHECK_EQ(plan.sharing[0].idsKept, 2u);
    CHECK(plan.sharing[1].exclusion == A4Exclusion::NeedsVoiceHook);
    CHECK(plan.sharing[1].idsFit);
    CHECK(plan.sharing[1].exclusionReason.find("1 INFO (voice files)") != std::string::npos);
    CHECK(plan.sharing[2].exclusion == A4Exclusion::OverrideCellPrecombines && plan.sharing[2].idsFit);
    CHECK(plan.sharing[3].exclusion == A4Exclusion::OverrideCellPrecombines && !plan.sharing[3].idsFit);
    CHECK_EQ(plan.sharing[3].idClash, std::string("record 000902 must keep its ID, but P3.esp already has it"));
    CHECK(!plan.sharing[4].idsFit && plan.sharing[4].idClash.empty());   // precombines in a new cell: not considered
    CHECK_EQ(plan.baseGameCellCandidates, 2u);
    CHECK_EQ(plan.totals.withC1toC3, 1u);
    CHECK_EQ(plan.totals.withVoiceHook, 2u);
    CHECK_EQ(plan.totals.withReferenceHook, 2u);
    CHECK_EQ(plan.totals.withPrevisTest, 3u);
    CHECK_EQ(plan.totals.clashes, 1u);
    CHECK_EQ(plan.registryRecords, 2u);   // only the plugin that would share now
}

TEST_CASE("A4 dry run: a plugin that cannot be read to its end is excluded, and its unknown master bytes count as its own records")
{
    const auto dir = kTmp / "a4damaged";
    auto order = FullOrder(dir, 5, [](int i) {
        // Master byte 07 with one master: the engine takes the record as this plugin's own (RL-0031).
        if (i == 3) return Group("NPC_", Concat({ Record("NPC_", 0x01000800, Bytes{}), Record("NPC_", 0x07000801, Bytes{}) }));
        return Group("WEAP", Record("WEAP", 0x01000800, Sub("EDID", Str("A"))));
    });
    // P4: a good record, then one that claims more bytes than the file has. A cell after it would never be seen.
    auto damaged = Concat({ Tes4({ "Fallout4.esm" }), Record("WEAP", 0x01000800, Bytes{}), Record("WEAP", 0x01000801, Bytes(8, 0)) });
    damaged.resize(damaged.size() - 4);
    Write(dir, "P4.esp", damaged);
    A4PlanOptions options;
    options.fullLimit = 3;
    const auto plan = PlanIndexSharing(ProjectLoadOrder(order, dir), dir, options);
    REQUIRE_EQ(plan.sharing.size(), 3u);   // P2, P3, P4
    CHECK(!plan.sharing[0].excluded);
    CHECK_EQ(plan.sharing[1].localIdNamed.npcs, 2u);
    CHECK_EQ(plan.sharing[1].newRecords, 1u);
    CHECK_EQ(plan.sharing[1].idsKept, 2u);
    CHECK(!plan.sharing[1].excluded);
    CHECK(plan.sharing[2].excluded);
    CHECK(plan.sharing[2].exclusion == A4Exclusion::Unreadable);
    CHECK(plan.sharing[2].exclusionReason.find("could not be read to its end") != std::string::npos);
    CHECK(!plan.sharing[2].idsFit);
    CHECK(!plan.sharing[2].problems.empty());
}

TEST_CASE("cell scan: a cell without DATA counts as interior (fail closed)")
{
    const auto dir = kTmp / "celldata";
    std::filesystem::remove_all(dir);
    const auto path = Write(dir, "NoData.esp", Concat({ Tes4({ "Fallout4.esm" }), Group("CELL", Record("CELL", 0x01000801, Sub("EDID", Str("X")))) }));
    ReadOptions ro;
    ro.scanCells = true;
    const auto r = ReadPlugin(path, ro);
    REQUIRE(r.summary.has_value());
    CHECK_EQ(r.summary->newCells.interior, 1u);
    CHECK_EQ(r.summary->newRecordsByType.at("CELL"), 1u);
}

TEST_CASE("A4 dry run: records the engine reads again by local ID must keep it (RL-0050)")
{
    // P2 and P3 define 000800 as `first` and `second`. The ID can only stay with P2.
    const auto plan = [](const char* first, const char* second) {
        const auto dir = kTmp / (std::string("a4find_") + first + second);
        auto order = FullOrder(dir, 4, [&](int i) {
            const auto one = [](const char* type) { return Group(type, Record(type, 0x01000800, Sub("EDID", Str("X")))); };
            return i == 2 ? one(first) : i == 3 ? one(second) : Bytes{};
        });
        A4PlanOptions options;
        options.fullLimit = 3;
        return PlanIndexSharing(ProjectLoadOrder(order, dir), dir, options);
    };
    for (const char* type : { "WRLD", "QUST", "DIAL", "REFR", "ACHR" })
    {
        const auto p = plan("KYWD", type);   // the keyword moves, the record that is read again keeps its ID
        REQUIRE_EQ(p.sharing.size(), 2u);
        CHECK_EQ(p.sharing[0].idsMoved, 1u);
        CHECK(p.sharing[1].idsFit && p.sharing[1].idsKept == 1 && p.sharing[1].localIdNamed.Any());
        const auto both = plan(type, type);
        CHECK(both.sharing[0].idsFit);
        CHECK(both.sharing[1].exclusion == A4Exclusion::LocalIdClash);
        CHECK(both.sharing[1].clashNeedsOnlyFindHooks);
    }
    CHECK(!plan("SCOL", "SCOL").sharing[1].clashNeedsOnlyFindHooks);
}

TEST_CASE("medium format: which plugins fit it, and what it would take (RL-0050)")
{
    const auto dir = kTmp / "medium";
    const auto read = [&](const char* name, std::uint32_t flags, const Bytes& body, std::uint32_t nextId = 0x801) {
        auto tes4 = Tes4({ "Fallout4.esm" }, flags);
        // HEDR is the first subrecord: type 4, size 2, version 4, count 4, next object ID 4
        for (std::size_t i = 0; i < 4; ++i) tes4[24 + 6 + 8 + i] = static_cast<unsigned char>(nextId >> (8 * i));
        ReadOptions options;
        options.collectNewLocalIds = true;
        options.scanCells = true;
        const auto r = ReadPlugin(Write(dir, name, Concat({ tes4, body })), options);
        CHECK(r.summary.has_value());
        if (!r.summary) return MediumCheck{};
        CHECK_EQ(r.summary->header.nextObjectId, nextId);
        return CheckMedium(*r.summary);
    };
    const auto weapon = [](std::uint32_t id) { return Record("WEAP", id, Sub("EDID", Str("W"))); };

    auto c = read("fits.esp", 0, Group("WEAP", Concat({ weapon(0x01000001), weapon(0x0100FFFF), weapon(0x00FFFFFF) })));   // the last is an override
    CHECK(c.fit == MediumFit::FlagOnly);
    CHECK_EQ(c.records, 2u);
    CHECK(Describe(c).find("fits as it is: only the header changes (the flag)") != std::string::npos);

    // The mod takes a flagged plugin with a next object ID above 010000 as a full one.
    CHECK(!read("next.esp", 0, Group("WEAP", weapon(0x01000800)), 0x10000).nextObjectIdTooHigh);
    c = read("next2.esp", 0x400, Group("WEAP", weapon(0x01000800)), 0x10001);
    CHECK(c.fit == MediumFit::FlagOnly && c.nextObjectIdTooHigh);

    c = read("over.esp", 0, Concat({ Group("WEAP", Concat({ weapon(0x01010000), weapon(0x01000800), weapon(0x01000000) })),
                                     Group("NPC_", Record("NPC_", 0x01012345, Sub("EDID", Str("N")))) }));
    CHECK(c.fit == MediumFit::Renumber);
    CHECK_EQ(c.outOfRange, 3u);   // 010000, 012345 and 000000
    CHECK_EQ(c.namedOutOfRange, 1u);
    CHECK(Describe(c).find("needs new IDs for 3 of 4 records, 1 of them with files named after the ID") != std::string::npos);

    CHECK(read("light.esp", 0x200, Bytes{}).fit == MediumFit::AlreadyLight);
    CHECK(read("both.esp", 0x600, Bytes{}).fit == MediumFit::AlreadyLight);   // light wins
    CHECK(read("medium.esp", 0x400, Group("WEAP", weapon(0x01000800))).fit == MediumFit::AlreadyMedium);

    Bytes many;
    for (std::uint32_t id = 1; id <= 0x10000; ++id)
    {
        const auto r = Record("KYWD", 0x01000000 | id, Bytes{});
        many.insert(many.end(), r.begin(), r.end());
    }
    c = read("many.esp", 0, Group("KYWD", many));
    CHECK(c.fit == MediumFit::TooManyRecords);
    CHECK_EQ(c.records, 0x10000u);
    CHECK(read("cut.esp", 0, Bytes(7, 0)).fit == MediumFit::Unreadable);
}

TEST_CASE("medium plugins take no full index, but only with the mod installed (RL-0050)")
{
    const auto dir = kTmp / "mediumorder";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const auto build = [&](int mediums, int fulls) {
        std::vector<LoadOrderEntry> order{ { "Fallout4.esm", true } };
        Write(dir, "Fallout4.esm", Tes4({}, 0x1));
        for (int i = 0; i < mediums; ++i)
        {
            const auto name = "M" + std::to_string(i) + ".esp";
            Write(dir, name.c_str(), Tes4({ "Fallout4.esm" }, 0x400));
            order.push_back({ name, true });
        }
        for (int i = 1; i < fulls; ++i)
        {
            const auto name = "F" + std::to_string(i) + ".esp";
            Write(dir, name.c_str(), Tes4({ "Fallout4.esm" }));
            order.push_back({ name, true });
        }
        return order;
    };
    auto p = ProjectLoadOrder(build(2, 3), dir);
    CHECK(!p.mediumModInstalled);
    CHECK_EQ(p.fullPlugins, 5u);   // the plain game takes a medium plugin as a full one
    CHECK_EQ(p.mediumPlugins, 0u);
    CHECK(p.plugins[1].notes.back().find("not installed") != std::string::npos);

    Write(dir / "F4SE" / "Plugins", "MediumMasters.dll", Bytes(4, 0));
    p = ProjectLoadOrder(build(257, 253), dir);
    CHECK(p.mediumModInstalled);
    CHECK_EQ(p.mediumPlugins, 256u);
    CHECK_EQ(p.fullPlugins, 254u);   // the 257th medium plugin is loaded as a full one
    CHECK(p.plugins[1].medium && !p.plugins[1].slot);
    CHECK_EQ(p.plugins[2].notes.back(), std::string("medium, FD010001-FD01FFFF"));
    CHECK(!p.plugins[257].medium);
    CHECK_EQ(p.plugins[257].slot->index, 1u);
    CHECK(std::any_of(p.warnings.begin(), p.warnings.end(), [](const auto& w) { return w.find("only 253 full plugins fit") != std::string::npos; }));

    const auto plan = PlanIndexSharing(p, dir);
    CHECK(std::any_of(plan.warnings.begin(), plan.warnings.end(), [](const auto& w) { return w.find("cannot run together") != std::string::npos; }));
    CHECK_EQ(plan.fullPlugins, 254u);

    const auto report = ReportMedium(ProjectLoadOrder(build(1, 4), dir), dir);
    CHECK_EQ(report.rows.size(), 3u);   // F1-F3: not the game's own master, and not the medium plugin
    CHECK_EQ(report.Count(MediumFit::FlagOnly), 3u);
    const auto text = FormatMediumReport(report);
    CHECK(text.find("4 full, 0 light, 1 medium plugins") != std::string::npos);
    CHECK(text.find("Making the 3 that fit medium would leave 1 full plugins.") != std::string::npos);
}

TEST_CASE("A4 dry run: precombines in edits of a cell from another master are not a Fallout4.esm-cell candidate (RL-0047 E)")
{
    const auto dir = kTmp / "a4basecells";
    auto order = FullOrder(dir, 5, [](int) { return Bytes{}; });
    // P3: edits P1's cell (master index 1) with PCMB, and a Fallout4.esm cell without markers.
    Write(dir, "P3.esp", Concat({ Tes4({ "Fallout4.esm", "P1.esp" }),
        Group("CELL", Concat({ Record("CELL", 0x01000801, Concat({ Sub("EDID", Str("M")), Sub("PCMB", Bytes(4, 0)) })),
                               Record("CELL", 0x00001234, Sub("EDID", Str("B"))) })) }));
    // P4: edits a Fallout4.esm cell with PCMB, and defines NPCs: a candidate, but local-ID records would still exclude it.
    Write(dir, "P4.esp", Concat({ Tes4({ "Fallout4.esm" }),
        Group("CELL", Record("CELL", 0x00001234, Concat({ Sub("EDID", Str("B")), Sub("PCMB", Bytes(4, 0)) }))),
        Group("NPC_", Record("NPC_", 0x01000800, Sub("EDID", Str("N")))) }));
    A4PlanOptions options;
    options.fullLimit = 3;
    const auto plan = PlanIndexSharing(ProjectLoadOrder(order, dir), dir, options);
    REQUIRE_EQ(plan.sharing.size(), 3u);   // P2, P3, P4
    const auto& p3 = plan.sharing[1];
    CHECK(p3.exclusion == A4Exclusion::OverrideCellPrecombines);
    CHECK_EQ(p3.overrideCells.checked, 2u);
    CHECK_EQ(p3.overrideCellsOfBaseGame.checked, 1u);
    CHECK_EQ(p3.overrideCellsOfBaseGame.precombine, 0u);
    CHECK(!p3.baseGameCellCandidate);
    const auto& p4 = plan.sharing[2];
    CHECK(p4.baseGameCellCandidate);
    CHECK_EQ(p4.localIdNamed.npcs, 1u);
    CHECK_EQ(plan.baseGameCellCandidates, 1u);
    CHECK(p4.idsFit);
}

TEST_CASE("A4 dry run: sharing starts at 254 full plugins, so the 254th never gets FD")
{
    const auto dir = kTmp / "a4at254";
    auto order = FullOrder(dir, 254, [](int) { return Group("WEAP", Record("WEAP", 0x01000800, Sub("EDID", Str("A")))); });
    auto plan = PlanIndexSharing(ProjectLoadOrder(order, dir), dir);   // Fallout4.esm + P1-P253: 254 full plugins
    CHECK_EQ(plan.fullPlugins, 254u);
    REQUIRE(plan.needed);
    CHECK_EQ(*plan.slotIndex, 0xFCu);
    CHECK_EQ(plan.keep, 252u);
    REQUIRE_EQ(plan.sharing.size(), 2u);   // P252 (today FC) and P253 (today FD)
    CHECK_EQ(plan.sharing[0].indexToday, 0xFCu);
    CHECK_EQ(plan.sharing[1].indexToday, 0xFDu);

    order.pop_back();   // 253 full plugins: 00-FC, nothing at FD, no sharing
    plan = PlanIndexSharing(ProjectLoadOrder(order, dir), dir);
    CHECK_EQ(plan.fullPlugins, 253u);
    CHECK(!plan.needed);
    CHECK(plan.sharing.empty());
}

TEST_CASE("A4 dry run: the slot plugin installed at FD is planned at FC instead, with a warning")
{
    const auto dir = kTmp / "a4slotfd";
    auto order = FullOrder(dir, 256, [](int) { return Bytes{}; });   // Fallout4.esm + P1-P255
    Write(dir, "AtlasSlot01.esp", Tes4({ "Fallout4.esm" }));
    order.insert(order.begin() + 253, { "AtlasSlot01.esp" });       // full position 253 = FD
    const auto plan = PlanIndexSharing(ProjectLoadOrder(order, dir), dir);
    REQUIRE(plan.needed);
    CHECK(plan.slotInstalled);
    CHECK_EQ(*plan.slotIndex, 0xFCu);
    CHECK_EQ(plan.keep, 252u);
    REQUIRE_EQ(plan.warnings.size(), 2u);
    CHECK(plan.warnings[1].find("AtlasSlot01.esp is at full position 253; it must load at position 252 or earlier") != std::string::npos);
    REQUIRE_EQ(plan.sharing.size(), 4u);   // P252-P255 (the slot is not one of them)
    CHECK_EQ(plan.sharing[0].name, std::string("P252.esp"));
    CHECK_EQ(plan.sharing[1].position, 254u);   // P253, after the slot at 253

    // A slot installed at FC or earlier keeps its place, and the kept plugins fill 0x00-0xFC around it.
    auto early = order;
    early.erase(early.begin() + 253);
    early.insert(early.begin() + 10, { "AtlasSlot01.esp" });
    const auto ok = PlanIndexSharing(ProjectLoadOrder(early, dir), dir);
    CHECK_EQ(*ok.slotIndex, 10u);
    CHECK_EQ(ok.keep, 252u);
    REQUIRE_EQ(ok.warnings.size(), 1u);   // only the FD note
    CHECK_EQ(ok.sharing[0].name, std::string("P252.esp"));
    CHECK_EQ(ok.sharing[0].position, 253u);
}

TEST_CASE("A4 dry run: a simulated limit, with the slot plugin installed, keeps the slot's own position")
{
    const auto dir = kTmp / "a4sim";
    auto order = FullOrder(dir, 6, [](int) { return Group("WEAP", Record("WEAP", 0x01000800, Sub("EDID", Str("A")))); });
    Write(dir, "AtlasSlot01.esp", Tes4({ "Fallout4.esm" }));
    order.insert(order.begin() + 2, { "AtlasSlot01.esp" });   // full position 2

    A4PlanOptions options;
    options.fullLimit = 4;
    const auto plan = PlanIndexSharing(ProjectLoadOrder(order, dir), dir, options);
    REQUIRE(plan.needed);
    CHECK(plan.simulated);
    CHECK(plan.slotInstalled);
    CHECK_EQ(*plan.slotIndex, 2u);
    CHECK_EQ(plan.keep, 3u);   // Fallout4.esm, P1, P2 (the slot sits between P1 and P2)
    REQUIRE_EQ(plan.sharing.size(), 3u);
    CHECK_EQ(plan.sharing[0].name, std::string("P3.esp"));
    CHECK_EQ(plan.sharing[0].position, 4u);   // counted with the slot before it
    CHECK(plan.warnings.empty());

    options.fullLimit = 1;   // out of range: clamped, with a warning
    const auto clamped = PlanIndexSharing(ProjectLoadOrder(order, dir), dir, options);
    CHECK_EQ(clamped.limit, 2u);
    CHECK(!clamped.warnings.empty());
}

TEST_MAIN("Atlas.Research")
