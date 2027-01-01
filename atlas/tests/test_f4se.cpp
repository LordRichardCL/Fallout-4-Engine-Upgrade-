// Atlas.PluginManager observer + Atlas Diagnostics plugin core, tested against fake engine memory and a fake F4SE.
#include "atlas/f4se/diagnostics_plugin.hpp"
#include "atlas/pluginmanager/observer.hpp"
#include "atlas_test.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <span>

using namespace atlas;

namespace
{
    /// Sparse fake address space: only bytes that were written are readable.
    class FakeMemory final : public pluginmanager::MemoryReader
    {
    public:
        template <class T> void Put(std::uint64_t address, const T& value) { PutBytes(address, &value, sizeof value); }
        void PutBytes(std::uint64_t address, const void* data, std::size_t size)
        {
            const auto* p = static_cast<const unsigned char*>(data);
            for (std::size_t i = 0; i < size; ++i) m_bytes[address + i] = p[i];
        }
        bool Read(std::uint64_t address, void* out, std::size_t size) const override
        {
            auto* p = static_cast<unsigned char*>(out);
            for (std::size_t i = 0; i < size; ++i)
            {
                const auto it = m_bytes.find(address + i);
                if (it == m_bytes.end()) return false;
                p[i] = it->second;
            }
            ++reads;
            return true;
        }
        mutable int reads = 0;
    private:
        std::map<std::uint64_t, unsigned char> m_bytes;
    };

    constexpr std::uint64_t kHandler = 0x10000000;

    /// Writes a TESFile at `address` using the documented layout.
    void PutFile(FakeMemory& m, std::uint64_t address, const std::string& name, std::uint8_t index, std::uint16_t small, std::uint32_t flags)
    {
        std::vector<char> buf(260, '\0');
        std::memcpy(buf.data(), name.data(), name.size());
        m.PutBytes(address + 0x70, buf.data(), buf.size());
        m.Put(address + 0x334, flags);
        m.Put(address + 0x370, index);
        m.Put(address + 0x372, small);
    }

    void PutArray(FakeMemory& m, std::uint64_t at, std::uint64_t data, const std::vector<std::uint64_t>& files)
    {
        m.Put(at + 0x00, data);
        m.Put(at + 0x08, static_cast<std::uint32_t>(files.size()));   // capacity
        m.Put(at + 0x10, static_cast<std::uint32_t>(files.size()));
        for (std::size_t i = 0; i < files.size(); ++i) m.Put(data + 8 * i, files[i]);
    }

    /// BSSimpleList<TESFile*> with its head node inline at `at`; further nodes at `nodes`, 16 bytes apart.
    void PutList(FakeMemory& m, std::uint64_t at, std::uint64_t nodes, const std::vector<std::uint64_t>& files)
    {
        for (std::size_t i = 0; i < files.size(); ++i)
        {
            const std::uint64_t node = i == 0 ? at : nodes + 16 * (i - 1);
            const std::uint64_t next = i + 1 < files.size() ? nodes + 16 * i : 0;
            m.Put(node + 0, files[i]);
            m.Put(node + 8, next);
        }
    }

    /// Engine state for: Fallout4.esm 0x00, A.esp 0x01, Light.esp FE:000.
    FakeMemory SampleEngine()
    {
        FakeMemory m;
        PutFile(m, 0x20000000, "Fallout4.esm", 0, 0, 0x1);
        PutFile(m, 0x20001000, "A.esp", 1, 0, 0);
        PutFile(m, 0x20002000, "Light.esp", 0, 0, 0x200);
        PutArray(m, kHandler + 0xFC0, 0x30000000, { 0x20000000, 0x20001000 });
        PutArray(m, kHandler + 0xFD8, 0x30001000, { 0x20002000 });
        PutList(m, kHandler + 0xFB0, 0x31000000, { 0x20000000, 0x20001000, 0x20002000 });
        return m;
    }

    constexpr std::uint64_t kBase = 0x140000000;

    /// A minimal mapped PE32+ image: .text (RX) 0x1000-0x41000, .pdata 0x50000, .data (RW) 0x60000-0x70000.
    /// Exception directory: functions at 0x1000 and 0x2000 (0x2000-0x2400), and a chained fragment at 0x3000.
    void PutImage(FakeMemory& m)
    {
        m.Put(kBase, std::uint16_t{ 0x5A4D });
        m.Put(kBase + 0x3C, std::uint32_t{ 0x80 });
        m.Put(kBase + 0x80, std::uint32_t{ 0x4550 });
        const std::uint64_t fh = kBase + 0x84, oh = fh + 20;
        m.Put(fh, std::uint16_t{ 0x8664 });
        m.Put(fh + 2, std::uint16_t{ 3 });
        m.Put(fh + 4, std::uint32_t{ 0x5D1A2B3C });
        m.Put(fh + 16, std::uint16_t{ 240 });
        m.Put(oh, std::uint16_t{ 0x20B });
        m.Put(oh + 56, std::uint32_t{ 0x100000 });
        m.Put(oh + 108, std::uint32_t{ 16 });
        m.Put(oh + 136, std::uint32_t{ 0x50000 });
        m.Put(oh + 140, std::uint32_t{ 36 });
        auto section = [&](int i, const char* name, std::uint32_t rva, std::uint32_t size, std::uint32_t flags) {
            unsigned char raw[40] = {};
            std::memcpy(raw, name, std::strlen(name));
            std::memcpy(raw + 8, &size, 4);
            std::memcpy(raw + 12, &rva, 4);
            std::memcpy(raw + 36, &flags, 4);
            m.PutBytes(oh + 240 + 40ull * static_cast<unsigned>(i), raw, sizeof raw);
        };
        section(0, ".text", 0x1000, 0x40000, 0x60000020);
        section(1, ".pdata", 0x50000, 0x1000, 0x40000040);
        section(2, ".data", 0x60000, 0x10000, 0xC0000040);
        const std::uint32_t pdata[] = { 0x1000, 0x1100, 0x51000, 0x2000, 0x2400, 0x51010, 0x3000, 0x3100, 0x51020 };
        m.PutBytes(kBase + 0x50000, pdata, sizeof pdata);
        m.Put(kBase + 0x51000, std::uint8_t{ 0x01 });   // version 1, no flags
        m.Put(kBase + 0x51010, std::uint8_t{ 0x01 });
        m.Put(kBase + 0x51020, std::uint8_t{ 0x21 });   // UNW_FLAG_CHAININFO
        std::uint8_t code[32];
        for (std::size_t i = 0; i < sizeof code; ++i) code[i] = static_cast<std::uint8_t>(0x40 + i);
        m.PutBytes(kBase + 0x2000, code, sizeof code);
    }

    core::AddressEntry Entry(const char* id, const char* kind, std::uint64_t rva)
    {
        core::AddressEntry e;
        e.runtime = core::kOldGen;
        e.id = id;
        e.kind = kind;
        e.rva = rva;
        return e;
    }

    bool HasFact(const f4se::ProbeResult& r, const std::string& name, const std::string& text)
    {
        for (const auto& [n, v] : r.facts) if (n == name && v.find(text) != std::string::npos) return true;
        return false;
    }
}

TEST_CASE("probe: PE headers of the mapped image")
{
    FakeMemory m;
    PutImage(m);
    const auto image = f4se::ReadImage(m, kBase);
    CHECK(image.valid);
    CHECK_EQ(image.sections.size(), 3u);
    CHECK_EQ(image.RuntimeFunctionCount(), 3u);
    CHECK_EQ(image.timeDateStamp, 0x5D1A2B3Cu);
    CHECK(image.HasSection(".pdata"));
    CHECK(!image.HasSection(".bind"));
    CHECK(image.SectionOf(0x2000)->Executable());
    CHECK(image.SectionOf(0x60100)->Writable());

    FakeMemory empty;
    const auto none = f4se::ReadImage(empty, kBase);
    CHECK(!none.valid);
    const auto r = f4se::ProbeFunction(empty, kBase, none, Entry("F", "function", 0x2000));
    CHECK(r.verdict == f4se::ProbeVerdict::Inconclusive);
}

TEST_CASE("probe: function evidence from the exception directory")
{
    FakeMemory m;
    PutImage(m);
    const auto image = f4se::ReadImage(m, kBase);
    auto verdict = [&](std::uint64_t rva) { return f4se::ProbeFunction(m, kBase, image, Entry("F", "function", rva)).verdict; };

    const auto ok = f4se::ProbeFunction(m, kBase, image, Entry("F", "function", 0x2000));
    CHECK(ok.verdict == f4se::ProbeVerdict::Consistent);
    CHECK(HasFact(ok, "Bytes", "40 41 42 43"));
    CHECK(HasFact(ok, "Section", ".text (RX)"));
    CHECK(HasFact(ok, "RUNTIME_FUNCTION", "0x00002000-0x00002400"));

    CHECK(verdict(0x1000) == f4se::ProbeVerdict::Consistent);     // first entry (binary-search edge)
    CHECK(verdict(0x2010) == f4se::ProbeVerdict::Inconsistent);   // mid-function
    CHECK(verdict(0x3000) == f4se::ProbeVerdict::Inconsistent);   // chained fragment, not an entry
    CHECK(verdict(0x5000) == f4se::ProbeVerdict::Inconclusive);   // no unwind data: leaf or wrong
    CHECK(verdict(0x800) == f4se::ProbeVerdict::Inconsistent);    // headers: no section
    CHECK(verdict(0x60000) == f4se::ProbeVerdict::Inconsistent);  // not executable
    CHECK(verdict(0x200000) == f4se::ProbeVerdict::Inconsistent); // outside the image
}

TEST_CASE("probe: global pointer evidence and the data-handler consistency check")
{
    auto m = SampleEngine();
    PutImage(m);
    const auto image = f4se::ReadImage(m, kBase);
    const auto g = Entry("TESDataHandler::Singleton", "global", 0x60100);
    auto probe = [&](bool ready) { return f4se::ProbeGlobal(m, kBase, image, g, ready, true); };

    m.Put(kBase + 0x60100, std::uint64_t{ 0 });
    CHECK(probe(false).verdict == f4se::ProbeVerdict::Inconclusive);   // not created yet
    CHECK(probe(true).verdict == f4se::ProbeVerdict::Inconsistent);    // still null when it must exist

    m.Put(kBase + 0x60100, kHandler);
    CHECK(probe(false).verdict == f4se::ProbeVerdict::Inconclusive);
    const auto ok = probe(true);
    CHECK(ok.verdict == f4se::ProbeVerdict::Consistent);
    CHECK(HasFact(ok, "First plugins", "Fallout4.esm, A.esp"));
    CHECK(HasFact(ok, "Value", "0x0000000010000000"));
    CHECK(f4se::ProbeGlobal(m, kBase, image, g, true, false).verdict == f4se::ProbeVerdict::Inconclusive);   // no check defined

    m.Put(kBase + 0x60100, kBase + 0x1000);   // points into the image, at something that is not a data handler
    CHECK(probe(true).verdict == f4se::ProbeVerdict::Inconsistent);

    // A data handler in the image's own data (static storage) is judged by its content alone (RL-0012).
    const std::uint64_t staticHandler = kBase + 0x61000;
    PutArray(m, staticHandler + 0xFC0, 0x30000000, { 0x20000000, 0x20001000 });
    PutArray(m, staticHandler + 0xFD8, 0x30001000, { 0x20002000 });
    m.Put(kBase + 0x60100, staticHandler);
    const auto inImage = probe(true);
    CHECK(inImage.verdict == f4se::ProbeVerdict::Consistent);
    CHECK(HasFact(inImage, "Points to", "image RVA 0x00061000 in .data (RW)"));
    m.Put(kBase + 0x60100, kHandler);
    CHECK(HasFact(probe(true), "Points to", "outside the image"));
    m.Put(kBase + 0x60100, std::uint64_t{ 0x50000000 });   // unmapped: the checks fail, nothing faults
    CHECK(probe(true).verdict == f4se::ProbeVerdict::Inconsistent);

    m.Put(kBase + 0x60100, kHandler);
    m.Put(0x20000000 + 0x70, std::uint8_t{ 'X' });   // first plugin renamed: Xallout4.esm
    CHECK(probe(true).verdict == f4se::ProbeVerdict::Inconsistent);

    CHECK(f4se::ProbeGlobal(m, kBase, image, Entry("G", "global", 0x2000), true, true).verdict == f4se::ProbeVerdict::Inconsistent);   // in code
    CHECK(f4se::ProbeGlobal(m, kBase, image, Entry("G", "global", 0x60104), true, true).verdict == f4se::ProbeVerdict::Inconsistent);  // misaligned
}

TEST_CASE("observer reads both file arrays with the documented layout")
{
    const auto m = SampleEngine();
    const auto s = pluginmanager::ReadLoadedFiles(m, kHandler);
    CHECK(s.Complete());
    CHECK_EQ(s.full.size(), 2u);
    CHECK_EQ(s.light.size(), 1u);
    CHECK_EQ(s.full[1].name, std::string("A.esp"));
    CHECK_EQ(s.full[1].compileIndex, 1);
    CHECK(s.light[0].light);
    CHECK_EQ(s.light[0].recordFlags, 0x200u);
}

TEST_CASE("observer reports, never guesses, on bad memory")
{
    FakeMemory empty;
    CHECK(!pluginmanager::ReadLoadedFiles(empty, kHandler).Complete());
    CHECK(!pluginmanager::ReadLoadedFiles(empty, 0).Complete());

    auto huge = SampleEngine();
    huge.Put(kHandler + 0xFC0 + 0x10, std::uint32_t{ 100000 });   // wrong layout would look like this
    const auto s = pluginmanager::ReadLoadedFiles(huge, kHandler);
    CHECK(s.full.empty());
    CHECK(!s.Complete());

    auto badName = SampleEngine();
    badName.Put(0x20001000 + 0x70, std::uint8_t{ 0x01 });
    CHECK_EQ(pluginmanager::ReadLoadedFiles(badName, kHandler).full.size(), 1u);

    auto wrongIndex = SampleEngine();
    wrongIndex.Put(0x20001000 + 0x370, std::uint8_t{ 5 });
    const auto w = pluginmanager::ReadLoadedFiles(wrongIndex, kHandler);
    CHECK_EQ(w.full.size(), 2u);   // still reported as read...
    CHECK(!w.Complete());          // ...with the inconsistency flagged
}

TEST_CASE("file list (G1): read in list order, compared with the arrays; bad lists are reported, not followed")
{
    auto m = SampleEngine();
    PutFile(m, 0x20003000, "Inactive.esp", 0xFF, 0, 0);   // known to the engine, not loaded
    PutList(m, kHandler + 0xFB0, 0x31000000, { 0x20000000, 0x20003000, 0x20001000, 0x20002000 });
    const auto list = pluginmanager::ReadFileList(m, kHandler);
    CHECK(list.problems.empty());
    CHECK_EQ(list.files.size(), 4u);
    CHECK(!list.files[1].Active());
    const auto r = pluginmanager::CompareFileList(list, pluginmanager::ReadLoadedFiles(m, kHandler));
    CHECK_EQ(r.listed, 4u);
    CHECK_EQ(r.active, 3u);
    CHECK_EQ(r.activeFull, 2u);
    CHECK_EQ(r.activeLight, 1u);
    CHECK(r.fullOrderMatches);
    CHECK(r.lightOrderMatches);
    CHECK(r.fullBeforeLight);
    CHECK_EQ(r.fullSmallIndexValues.size(), 1u);
    CHECK_EQ(r.fullSmallIndexValues.at(0), 2u);

    // A.esp listed before Fallout4.esm: the order differs from the files array.
    PutList(m, kHandler + 0xFB0, 0x31000000, { 0x20001000, 0x20000000, 0x20002000 });
    const auto swapped = pluginmanager::CompareFileList(pluginmanager::ReadFileList(m, kHandler), pluginmanager::ReadLoadedFiles(m, kHandler));
    CHECK(!swapped.fullOrderMatches);
    CHECK_EQ(swapped.differences.size(), 2u);

    // With the MediumMasters mod, a medium plugin is in the list and in neither array: counted, not a difference (RL-0051).
    PutFile(m, 0x20004000, "Medium.esp", 0xFD, 0x0010, 0x400);
    PutList(m, kHandler + 0xFB0, 0x31000000, { 0x20000000, 0x20004000, 0x20001000, 0x20002000 });
    const auto medium = pluginmanager::CompareFileList(pluginmanager::ReadFileList(m, kHandler), pluginmanager::ReadLoadedFiles(m, kHandler));
    CHECK_EQ(medium.activeMedium, 1u);
    CHECK_EQ(medium.active, 4u);
    CHECK_EQ(medium.activeFull, 2u);
    CHECK(medium.fullOrderMatches && medium.lightOrderMatches && medium.differences.empty());
    // A plugin with the flag that is in the files array (no mod) is an ordinary full plugin.
    pluginmanager::FileListState flagged{ { { "F.esp", 0xFD, 0, 0x400 } }, {} };
    pluginmanager::ObservedState arrays;
    arrays.full.resize(1);
    arrays.full[0].name = "F.esp";
    const auto plain = pluginmanager::CompareFileList(flagged, arrays);
    CHECK_EQ(plain.activeMedium, 0u);
    CHECK(plain.activeFull == 1 && plain.fullOrderMatches);
    PutList(m, kHandler + 0xFB0, 0x31000000, { 0x20001000, 0x20000000, 0x20002000 });

    // A cycle stops at the node limit; an unreadable node stops the walk.
    m.Put(0x31000000 + 8, std::uint64_t{ kHandler + 0xFB0 });   // second node points back to the head
    pluginmanager::EngineLayout small;
    small.maxListNodes = 10;
    CHECK(!pluginmanager::ReadFileList(m, kHandler, small).problems.empty());
    FakeMemory empty;
    CHECK(!pluginmanager::ReadFileList(empty, kHandler).problems.empty());
}

TEST_CASE("limit check: within limits, and files past the full and light limits")
{
    const auto ok = pluginmanager::CheckLimits(pluginmanager::ReadLoadedFiles(SampleEngine(), kHandler));
    CHECK_EQ(ok.fullCount, 2u);
    CHECK_EQ(ok.lightCount, 1u);
    CHECK(!ok.fullOver);
    CHECK(!ok.lightOver);
    CHECK(ok.overLimit.empty());
    CHECK(ok.previsIndex.empty());

    pluginmanager::ObservedState s;
    for (std::uint32_t i = 0; i < 257; ++i)
    {
        pluginmanager::ObservedFile f;
        f.name = i == 0 ? "Fallout4.esm" : "P" + std::to_string(i) + ".esp";
        f.position = i;
        f.compileIndex = static_cast<std::uint8_t>(i);
        s.full.push_back(f);
    }
    for (std::uint32_t i = 0; i < 4097; ++i)
    {
        pluginmanager::ObservedFile f;
        f.name = "L" + std::to_string(i) + ".esl";
        f.position = i;
        f.light = true;
        s.light.push_back(f);
    }
    const auto over = pluginmanager::CheckLimits(s);
    CHECK_EQ(over.fullCount, 257u);
    CHECK_EQ(over.lightCount, 4097u);
    CHECK(over.fullOver);
    CHECK(over.lightOver);
    CHECK_EQ(over.overLimit.size(), 4u);   // full positions 0xFE, 0xFF, 0x100 and light 0x1000
    CHECK_EQ(over.overLimit[0].slot, std::string("0xFE"));
    CHECK(over.overLimit[0].collidesWith.find("light-plugin prefix") != std::string::npos);
    CHECK(over.overLimit[1].collidesWith.find("runtime prefix") != std::string::npos);
    CHECK_EQ(over.overLimit[2].name, std::string("P256.esp"));
    CHECK_EQ(over.overLimit[2].slot, std::string("0x00"));
    CHECK_EQ(over.overLimit[2].collidesWith, std::string("Fallout4.esm"));
    CHECK(over.overLimit[3].light);
    CHECK_EQ(over.overLimit[3].slot, std::string("FE:000"));
    CHECK_EQ(over.overLimit[3].collidesWith, std::string("L0.esl"));
    CHECK_EQ(over.previsIndex.size(), 1u);   // RL-0045: the 254th full plugin gets index FD
    if (over.previsIndex.size() != 1) return;
    CHECK_EQ(over.previsIndex[0].name, std::string("P253.esp"));
    CHECK_EQ(over.previsIndex[0].slot, std::string("0xFD"));
    CHECK(over.previsIndex[0].collidesWith.find("precombined") != std::string::npos);

    pluginmanager::ObservedState exact;   // 254 full plugins: the last usable slot is 0xFD
    for (std::uint32_t i = 0; i < 254; ++i) { pluginmanager::ObservedFile f; f.name = "X"; f.position = i; exact.full.push_back(f); }
    CHECK(!pluginmanager::CheckLimits(exact).fullOver);
}

TEST_CASE("comparison of predicted and observed slots")
{
    research::Projection p;
    auto add = [&](const char* name, bool light, std::uint32_t index) {
        research::ProjectedPlugin pp; pp.name = name; pp.found = true; pp.slot = formid::RuntimeSlot{ light, index }; p.plugins.push_back(pp);
    };
    add("Fallout4.esm", false, 0);
    add("a.ESP", false, 2);           // mismatch (engine says 0x01); names compare case-insensitively
    add("Light.esp", true, 0);
    add("Missing.esp", false, 3);
    const auto c = pluginmanager::Compare(p, pluginmanager::ReadLoadedFiles(SampleEngine(), kHandler));
    CHECK_EQ(c.matches, 2u);
    CHECK_EQ(c.mismatches, 1u);
    CHECK_EQ(c.onlyPredicted, 1u);
    CHECK_EQ(c.onlyObserved, 0u);
    CHECK_EQ(c.lines[1].observed, std::string("0x01"));
    CHECK_EQ(c.lines[2].observed, std::string("FE:000"));
}

namespace
{
    std::vector<f4se::F4SEMessagingInterface::EventCallback> g_callbacks;
    bool FakeRegister(f4se::PluginHandle, const char* sender, f4se::F4SEMessagingInterface::EventCallback cb)
    {
        if (std::string(sender) != "F4SE") return false;
        g_callbacks.push_back(cb);
        return true;
    }
    f4se::F4SEMessagingInterface g_messaging{ 1, &FakeRegister, nullptr };
    void* FakeQuery(f4se::UInt32 id) { return id == f4se::kInterface_Messaging ? &g_messaging : nullptr; }
    f4se::PluginHandle FakeHandle() { return 3; }

    f4se::DiagnosticsPlugin* g_current = nullptr;

    std::function<void(f4se::PluginSettings&)> g_tweakSettings;   ///< optional: adjusts Simulate's settings
    void Forward(f4se::F4SEMessagingInterface::Message* m) { g_current->OnMessage(m); }

    void Send(f4se::UInt32 type, void* data = nullptr, f4se::UInt32 len = 0)
    {
        f4se::F4SEMessagingInterface::Message m{ "F4SE", type, len, data };
        for (auto cb : g_callbacks) cb(&m);
    }

    bool Contains(const std::vector<std::string>& lines, const std::string& text)
    {
        for (const auto& l : lines) if (l.find(text) != std::string::npos) return true;
        return false;
    }

    const std::string kTestSha = "55F57947DB9E05575122FAE1088F0B0247442F11E566B56036CAA0AC93329C36";

    std::filesystem::path AddressDir(const std::string& status, const std::string& rows, bool approveExe = true)
    {
        const auto dir = std::filesystem::temp_directory_path() /
                         ("atlas_f4se_tests_" + status + std::to_string(rows.size()) + (approveExe ? "a" : "n"));
        std::filesystem::create_directories(dir);
        std::filesystem::remove(dir / "1.10.163.0.executables.tsv");
        if (approveExe)
            std::ofstream(dir / "1.10.163.0.executables.tsv") << "# test\nsha256\tstore\tsource\n" << kTestSha << "\tSteam\ttest\n";
        std::ofstream out(dir / "1.10.163.0.tsv");
        out << "runtime\tid\tkind\trva\tstatus\tconfidence\tsource\tevidence\n";
        if (rows.empty()) out << "1.10.163.0\tTESDataHandler::Singleton\tglobal\t0x00000100\t" << status << "\tmedium\ttest\t-\n";
        else out << rows;
        return dir;
    }

    struct Run
    {
        std::vector<std::string> lines;
        int observations = 0;
    };

    Run Simulate(const std::string& status, FakeMemory& memory, f4se::UInt32 runtime = f4se::kRuntime_1_10_163,
                 bool probe = true, const std::string& rows = "", std::vector<f4se::ProbeResult>* probes = nullptr,
                 const std::string& signatureRows = "", bool approveExe = true)
    {
        g_callbacks.clear();
        auto sink = std::make_shared<diagnostics::MemorySink>();
        f4se::DiagnosticsPlugin plugin({ sink });
        g_current = &plugin;
        f4se::F4SEInterface iface{ f4se::MakeExeVersion(0, 6, 23), runtime, 0, 0, &FakeQuery, &FakeHandle, nullptr };
        f4se::PluginInfo info{};
        CHECK(plugin.Query(&iface, &info));
        CHECK_EQ(std::string(info.name), std::string("AtlasDiagnostics"));
        f4se::PluginSettings settings;
        settings.addressDirectory = AddressDir(status, rows, approveExe);
        settings.probeAddresses = probe;
        if (g_tweakSettings) g_tweakSettings(settings);
        if (!signatureRows.empty())
        {
            settings.signatureDirectory = std::filesystem::temp_directory_path() / ("atlas_f4se_sigs_" + std::to_string(signatureRows.size()));
            std::filesystem::create_directories(settings.signatureDirectory);
            std::ofstream(settings.signatureDirectory / "1.10.163.0.tsv") << "runtime\tid\trva\tpattern\tsource\n" << signatureRows;
        }
        CHECK(plugin.Load(&iface, settings, { &memory, 0x140000000, "C:\\Game\\Fallout4.exe", kTestSha }, &Forward));
        Send(f4se::F4SEMessagingInterface::kMessage_PostLoad);
        Send(f4se::F4SEMessagingInterface::kMessage_PostPostLoad);
        Send(f4se::F4SEMessagingInterface::kMessage_GameDataReady, nullptr, 1);                         // false
        Send(f4se::F4SEMessagingInterface::kMessage_GameDataReady, reinterpret_cast<void*>(std::uintptr_t{ 1 }), 1);   // true
        Send(f4se::F4SEMessagingInterface::kMessage_GameLoaded);   // already observed: no second read
        char save[] = "Quick.fos";
        Send(f4se::F4SEMessagingInterface::kMessage_PreSaveGame, save, 9);
        g_current = nullptr;
        if (probes) *probes = plugin.ProbeResults();
        return { sink->Lines(), plugin.Observations() };
    }
}

TEST_CASE("plugin: documented address -> engine read refused, no memory touched (probe off)")
{
    auto memory = SampleEngine();
    const auto r = Simulate("documented", memory, f4se::kRuntime_1_10_163, false);
    CHECK_EQ(r.observations, 0);
    CHECK_EQ(memory.reads, 0);
    CHECK(Contains(r.lines, "[ATLAS] [Runtime] Query | Runtime: 1.10.163.0 | Store: Bethesda/Steam | Generation: Old Gen"));
    CHECK(Contains(r.lines, "Listening for F4SE messages"));
    CHECK(Contains(r.lines, "F4SE message GameDataReady | Data: false"));
    CHECK(Contains(r.lines, "F4SE message GameDataReady | Data: true"));
    CHECK(Contains(r.lines, "Engine read refused by the address database | Address: TESDataHandler::Singleton"));
    CHECK(Contains(r.lines, "F4SE message PreSaveGame | Data: Quick.fos"));
}

TEST_CASE("plugin: the file list is not compared when the plugin arrays were not read completely")
{
    auto memory = SampleEngine();
    memory.Put(std::uint64_t{ 0x140000000 + 0x100 }, kHandler);
    memory.Put(0x20001000 + 0x370, std::uint8_t{ 5 });   // A.esp's index disagrees with its position: arrays incomplete
    const auto r = Simulate("located", memory);
    CHECK(Contains(r.lines, "File list (G1) not compared | Reason: the plugin arrays were not read completely"));
    CHECK(!Contains(r.lines, "File list (G1) | Listed"));
}

TEST_CASE("plugin: located address -> loaded files observed once")
{
    auto memory = SampleEngine();
    memory.Put(std::uint64_t{ 0x140000000 + 0x100 }, kHandler);   // the singleton pointer at imageBase + RVA
    const auto r = Simulate("located", memory);
    CHECK_EQ(r.observations, 1);
    CHECK(Contains(r.lines, "[ATLAS] [PluginIndexing] Observed loaded files | Trigger: GameDataReady | Full: 2 | Light: 1 | Problems: 0"));
    CHECK(Contains(r.lines, "File list (G1) | Listed: 3 | Active: 3 | Active full: 2 | Active light: 1 | Active medium: 0 | Full order = files array: yes | "
                            "Light order = smallFiles array: yes | All full before light: yes | +0x372 on full files: 0x000 x2"));
    CHECK(!Contains(r.lines, "File list problem"));
    CHECK(Contains(r.lines, "[ATLAS] [PluginIndexing] Plugin: A.esp | Assigned index: 0x01"));
    CHECK(Contains(r.lines, "[ATLAS] [PluginIndexing] Plugin: Light.esp | Assigned index: FE:000"));
    CHECK(Contains(r.lines, "[ATLAS] [PluginIndexing] Plugin limits | Full: 2 of 254 | Light: 1 of 4096"));
    CHECK(!Contains(r.lines, "WARNING: over"));
    CHECK(!Contains(r.lines, "WARNING: full plugin at index FD"));
}

TEST_CASE("plugin: probe collects evidence for documented addresses but never enables engine reads")
{
    auto memory = SampleEngine();
    PutImage(memory);
    memory.Put(kBase + 0x60100, kHandler);
    const std::string rows =
        "1.10.163.0\tTESForm::LookupByID\tfunction\t0x00002000\tdocumented\tmedium\ttest\t-\n"
        "1.10.163.0\tTESDataHandler::Singleton\tglobal\t0x00060100\tdocumented\tmedium\ttest\t-\n"
        "1.10.163.0\tOld::Wrong\tfunction\t0x00002010\trejected\thigh\ttest\t-\n";
    std::vector<f4se::ProbeResult> probes;
    const auto r = Simulate("documented", memory, f4se::kRuntime_1_10_163, true, rows, &probes);
    CHECK_EQ(r.observations, 0);   // the Read gate is unchanged
    CHECK(Contains(r.lines, "Engine read refused by the address database"));
    CHECK_EQ(probes.size(), 3u);   // function + global at startup, global again at GameDataReady; rejected never
    CHECK(Contains(r.lines, "[ATLAS] [Runtime] Address probe image | Base: 0x0000000140000000 | TimeDateStamp: 0x5D1A2B3C | SizeOfImage: 0x00100000 | Sections: 3 | Exception entries: 3 | SteamStub .bind: absent"));
    CHECK(Contains(r.lines, "Address probe | Stage: PostPostLoad | Id: TESForm::LookupByID | Kind: function | RVA: 0x00002000 | Status: documented | Verdict: consistent"));
    CHECK(Contains(r.lines, "Address probe detail | Id: TESForm::LookupByID | Bytes: 40 41 42"));
    CHECK(Contains(r.lines, "Address probe | Stage: PostPostLoad | Id: TESDataHandler::Singleton | Kind: global | RVA: 0x00060100 | Status: documented | Verdict: inconclusive"));
    CHECK(Contains(r.lines, "Address probe | Stage: GameDataReady | Id: TESDataHandler::Singleton | Kind: global | RVA: 0x00060100 | Status: documented | Verdict: consistent"));
    CHECK(Contains(r.lines, "Address probe summary | Stage: GameDataReady | Consistent: 1 | Inconsistent: 0 | Inconclusive: 0"));
    CHECK(Contains(r.lines, "Executable | Path: C:\\Game\\Fallout4.exe | SHA-256: " + kTestSha + " | Approved for engine reads: yes"));
    // Rejected addresses are probed only as controls, never as entries, and stay unresolvable.
    CHECK(Contains(r.lines, "Address probe control (rejected address) | Id: Old::Wrong | RVA: 0x00002010 | Verdict: INCONSISTENT"));
    CHECK(!Contains(r.lines, "Address probe | Stage: PostPostLoad | Id: Old::Wrong"));
    CHECK(!Contains(r.lines, "Observed loaded files"));
}

TEST_CASE("plugin: a recorded signature must still match at the probed function")
{
    auto memory = SampleEngine();
    PutImage(memory);
    const std::string rows = "1.10.163.0\tTESForm::LookupByID\tfunction\t0x00002000\tlocated\thigh\ttest\t-\n";
    std::vector<f4se::ProbeResult> probes;
    auto r = Simulate("located", memory, f4se::kRuntime_1_10_163, true, rows, &probes,
                      "1.10.163.0\tTESForm::LookupByID\t0x00002000\t40 41 ?? 43\ttest\n");
    CHECK(Contains(r.lines, "Signature database loaded"));
    CHECK(Contains(r.lines, "Address probe detail | Id: TESForm::LookupByID | Signature: match"));
    CHECK(!probes.empty() && probes[0].verdict == f4se::ProbeVerdict::Consistent);

    r = Simulate("located", memory, f4se::kRuntime_1_10_163, true, rows, &probes,
                 "1.10.163.0\tTESForm::LookupByID\t0x00002000\t40 41 ?? 99 E9\ttest\n");   // e.g. another mod's detour
    CHECK(!probes.empty() && probes[0].verdict == f4se::ProbeVerdict::Inconsistent);
    CHECK(Contains(r.lines, "Verdict: INCONSISTENT | Reason: the recorded signature does not match (mismatch)"));
}

TEST_CASE("plugin: located address but an unlisted executable -> engine read refused")
{
    auto memory = SampleEngine();
    memory.Put(std::uint64_t{ 0x140000000 + 0x100 }, kHandler);
    const auto r = Simulate("located", memory, f4se::kRuntime_1_10_163, false, "", nullptr, "", false);
    CHECK_EQ(r.observations, 0);
    CHECK(Contains(r.lines, "Approved for engine reads: no"));
    CHECK(Contains(r.lines, "Engine read refused by the address database | Address: TESDataHandler::Singleton | Reason: the running executable"));
    CHECK(!Contains(r.lines, "Observed loaded files"));
}

namespace
{
    /// Fake engine lookup: known forms return their address; `fault` simulates a contained access violation.
    class FakeLookup final : public f4se::FormLookupCaller
    {
    public:
        std::optional<std::uint64_t> Call(std::uint64_t address, std::uint32_t formId) const override
        {
            calls.emplace_back(address, formId);
            if (fault) return std::nullopt;
            const auto it = forms.find(formId);
            return it == forms.end() ? 0 : it->second;
        }
        std::map<std::uint32_t, std::uint64_t> forms;
        bool fault = false;
        mutable std::vector<std::pair<std::uint64_t, std::uint32_t>> calls;
    };

    void PutForm(FakeMemory& m, std::uint64_t at, std::uint32_t formId, std::uint8_t type)
    {
        m.Put(at + 0x14, formId);
        m.Put(at + 0x1A, type);
    }

    struct LookupRun
    {
        std::vector<std::string> lines;
        std::vector<f4se::LookupCallResult> results;
    };

    struct LookupSetup
    {
        bool verify = true;
        bool approved = true;
        std::string lookupStatus = "located";
        std::string signature = "40 41 ?? 43";
        bool withCaller = true;
    };

    LookupRun RunLookup(FakeMemory& memory, FakeLookup& lookup, const LookupSetup& setup)
    {
        g_callbacks.clear();
        auto sink = std::make_shared<diagnostics::MemorySink>();
        f4se::DiagnosticsPlugin plugin({ sink });
        g_current = &plugin;
        f4se::F4SEInterface iface{ f4se::MakeExeVersion(0, 6, 23), f4se::kRuntime_1_10_163, 0, 0, &FakeQuery, &FakeHandle, nullptr };
        f4se::PluginInfo info{};
        CHECK(plugin.Query(&iface, &info));
        f4se::PluginSettings settings;
        const std::string rows =
            "1.10.163.0\tTESForm::LookupByID\tfunction\t0x00002000\t" + setup.lookupStatus + "\thigh\ttest\t-\n"
            "1.10.163.0\tTESDataHandler::Singleton\tglobal\t0x00060100\tlocated\thigh\ttest\t-\n";
        settings.addressDirectory = AddressDir("lookup" + setup.lookupStatus, rows, setup.approved);
        settings.signatureDirectory = std::filesystem::temp_directory_path() / ("atlas_f4se_lookup_sig_" + std::to_string(setup.signature.size()));
        std::filesystem::create_directories(settings.signatureDirectory);
        std::ofstream(settings.signatureDirectory / "1.10.163.0.tsv")
            << "runtime\tid\trva\tpattern\tsource\n1.10.163.0\tTESForm::LookupByID\t0x00002000\t" << setup.signature << "\ttest\n";
        settings.probeAddresses = false;
        settings.verifyLookup = setup.verify;
        f4se::HostServices host{ &memory, kBase, "C:\\Game\\Fallout4.exe", kTestSha, setup.withCaller ? &lookup : nullptr };
        CHECK(plugin.Load(&iface, settings, host, &Forward));
        Send(f4se::F4SEMessagingInterface::kMessage_PostLoad);
        Send(f4se::F4SEMessagingInterface::kMessage_GameDataReady, reinterpret_cast<void*>(std::uintptr_t{ 1 }), 1);
        Send(f4se::F4SEMessagingInterface::kMessage_GameDataReady, reinterpret_cast<void*>(std::uintptr_t{ 1 }), 1);   // once only
        g_current = nullptr;
        return { sink->Lines(), plugin.LookupResults() };
    }

    /// Image with the lookup's code at 0x2000, a located data handler (2 full plugins) and two forms.
    FakeMemory LookupWorld(FakeLookup& lookup)
    {
        auto m = SampleEngine();
        PutImage(m);
        m.Put(kBase + 0x60100, kHandler);
        PutForm(m, 0x50000000, 0x00000007, 0x2D);
        PutForm(m, 0x50001000, 0x00000014, 0x41);
        lookup.forms = { { 0x00000007, 0x50000000 }, { 0x00000014, 0x50001000 } };
        return m;
    }
}

TEST_CASE("lookup test: off by default - no call at all")
{
    FakeLookup lookup;
    auto m = LookupWorld(lookup);
    const auto r = RunLookup(m, lookup, LookupSetup{ .verify = false });
    CHECK(lookup.calls.empty());
    CHECK(r.results.empty());
    CHECK(!Contains(r.lines, "Lookup test"));

    f4se::PluginSettings s;
    std::vector<std::string> w;
    s.ApplyIni("bVerifyLookup=yes\n", w);
    CHECK(!s.verifyLookup);   // only an explicit 1 enables it
    s.ApplyIni("bVerifyLookup=1\n", w);
    CHECK(s.verifyLookup);
}

TEST_CASE("lookup test: every gate refuses before any call")
{
    struct Gate { LookupSetup setup; const char* reason; };
    const Gate gates[] = {
        { LookupSetup{ .withCaller = false }, "this build has no guarded caller" },
        { LookupSetup{ .lookupStatus = "documented" }, "purpose 'call' requires located" },
        { LookupSetup{ .approved = false }, "not one the address database was located against" },
        { LookupSetup{ .signature = "40 41 ?? 99" }, "signature check: mismatch" },
    };
    for (const auto& g : gates)
    {
        FakeLookup lookup;
        auto m = LookupWorld(lookup);
        const auto r = RunLookup(m, lookup, g.setup);
        CHECK(lookup.calls.empty());
        CHECK(Contains(r.lines, std::string("Lookup test refused | Reason: ")));
        CHECK(Contains(r.lines, g.reason));
        CHECK(!Contains(r.lines, "about to call"));
    }
}

TEST_CASE("lookup test: two present forms and one absent form, results read back")
{
    FakeLookup lookup;
    auto m = LookupWorld(lookup);
    const auto r = RunLookup(m, lookup, LookupSetup{});
    CHECK_EQ(lookup.calls.size(), 3u);
    CHECK_EQ(lookup.calls[0].first, kBase + 0x2000);
    CHECK_EQ(lookup.calls[2].second, 0x02000001u);   // first unused full index (2 full plugins loaded)
    CHECK_EQ(r.results.size(), 3u);
    for (const auto& x : r.results) CHECK(x.pass);
    CHECK(Contains(r.lines, "Lookup test: about to call | Function: TESForm::LookupByID | FormID: 0x00000007"));
    CHECK(Contains(r.lines, "Lookup test: result | FormID: 0x00000014 | Expected: present | Pointer: 0x0000000050001000 | formID read back: 0x00000014 | formType: 0x41 | Result: pass"));
    CHECK(Contains(r.lines, "Lookup test: result | FormID: 0x02000001 | Expected: absent | Pointer: 0x0000000000000000"));
    CHECK(Contains(r.lines, "Lookup test summary | Calls: 3 | Passed: 3"));
}

TEST_CASE("lookup test: wrong results are reported as FAIL; a fault stops the test")
{
    FakeLookup lookup;
    auto m = LookupWorld(lookup);
    PutForm(m, 0x50001000, 0x00000099, 0x41);           // object's formID does not match the argument
    lookup.forms[0x02000001] = 0x50000000;              // "absent" form returns an object
    lookup.forms.erase(0x00000007);                     // present form returns null
    auto r = RunLookup(m, lookup, LookupSetup{});
    CHECK_EQ(r.results.size(), 3u);
    for (const auto& x : r.results) CHECK(!x.pass);
    CHECK(Contains(r.lines, "returned null for a form expected to exist"));
    CHECK(Contains(r.lines, "formID read back at +0x14 differs from the argument"));
    CHECK(Contains(r.lines, "returned an object for a form expected to be absent"));
    CHECK(Contains(r.lines, "Lookup test summary | Calls: 3 | Passed: 0"));

    FakeLookup faulting;
    auto m2 = LookupWorld(faulting);
    faulting.fault = true;
    r = RunLookup(m2, faulting, LookupSetup{});
    CHECK_EQ(faulting.calls.size(), 1u);   // stopped after the first fault
    CHECK(r.results.size() == 1u && r.results[0].faulted);
    CHECK(Contains(r.lines, "the call faulted (contained); the test stops"));
}

TEST_CASE("plugin: other runtime -> no address database, no reads")
{
    auto memory = SampleEngine();
    memory.Put(std::uint64_t{ 0x140000000 + 0x100 }, kHandler);
    const auto r = Simulate("located", memory, f4se::MakeExeVersion(1, 10, 984));
    CHECK_EQ(r.observations, 0);
    CHECK(Contains(r.lines, "Runtime: 1.10.984.0"));
    CHECK(Contains(r.lines, "No address database for this runtime"));
}

TEST_CASE("plugin refuses the Creation Kit; settings and helpers")
{
    auto sink = std::make_shared<diagnostics::MemorySink>();
    f4se::DiagnosticsPlugin plugin({ sink });
    f4se::F4SEInterface editor{ 0, 0, f4se::MakeExeVersion(1, 10, 162), 1, &FakeQuery, &FakeHandle, nullptr };
    f4se::PluginInfo info{};
    CHECK(!plugin.Query(&editor, &info));

    CHECK_EQ(f4se::DecodeRuntime(0x010A0A30).ToString(), std::string("1.10.163.0"));
    CHECK_EQ(std::string(f4se::MessageName(10)), std::string("GameDataReady"));
    CHECK_EQ(std::string(f4se::MessageName(99)), std::string("Unknown"));

    f4se::PluginSettings s;
    std::vector<std::string> warnings;
    s.ApplyIni("[Diagnostics]\nbObserveLoadedFiles=0\nbProbeAddresses=0\nbFormLookup=1\n", warnings);
    CHECK(!s.observeLoadedFiles);
    CHECK(!s.probeAddresses);
    CHECK(warnings.empty());
    CHECK(s.diagnostics.channels[static_cast<std::size_t>(diagnostics::Channel::FormLookup)].enabled);
    CHECK(!s.diagnostics.channels[static_cast<std::size_t>(diagnostics::Channel::Runtime)].enabled);   // INI replaces defaults

    const auto dir = std::filesystem::temp_directory_path() / "atlas_f4se_tests_data";
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "Fallout4.esm") << "x";
    std::ofstream(dir / "DLCRobot.esm") << "x";
    const auto order = f4se::WithImplicitMasters({ { "dlcrobot.esm", true }, { "Mod.esp", true } }, dir);
    CHECK_EQ(order.size(), 3u);
    CHECK_EQ(order[0].name, std::string("Fallout4.esm"));
    CHECK_EQ(order[1].name, std::string("dlcrobot.esm"));

    // Creation Club: listed in Fallout4.ccc, loaded right after the implicit masters if present in Data, even when
    // plugins.txt lists them later (or inactive). Missing files are skipped.
    std::ofstream(dir / "ccBGSFO4001-PipBoy(Black).esl") << "x";
    std::ofstream(dir / "ccBGSFO4044-HellfirePowerArmor.esl") << "x";
    const auto cccPath = dir / "Fallout4.ccc";
    std::ofstream(cccPath) << "ccBGSFO4044-HellfirePowerArmor.esl\r\nccMissing.esl\r\n\nccBGSFO4001-PipBoy(Black).esl\r\n";
    const auto cc = f4se::ReadCreationClubList(cccPath);
    CHECK_EQ(cc.size(), 3u);
    const auto withCc = f4se::WithImplicitMasters({ { "Mod.esp", true }, { "ccbgsfo4001-pipboy(black).esl", false } }, dir, cc);
    CHECK_EQ(withCc.size(), 5u);
    CHECK_EQ(withCc[2].name, std::string("ccBGSFO4044-HellfirePowerArmor.esl"));
    CHECK_EQ(withCc[3].name, std::string("ccbgsfo4001-pipboy(black).esl"));   // plugins.txt spelling kept...
    CHECK(withCc[3].active);                                                  // ...but always active
    CHECK_EQ(withCc[4].name, std::string("Mod.esp"));
}

// ---- A3 lookup trace (PROPOSAL_A3_LOOKUP_TRACING.md) ---------------------------------------------------------

namespace
{
    // The entry bytes observed in-game at 0x00152C90 (RL-0012..RL-0016), placed at the fake image's 0x2000.
    const std::uint8_t kPrologue[32] = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x8B,
                                         0xF9, 0x48, 0x8D, 0x0D, 0x88, 0x14, 0x78, 0x05, 0xE8, 0x83, 0xDC, 0x9B, 0x01, 0x48, 0x8B, 0x1D };
    const std::string kPrologueSignature =
        "48 89 5C 24 08 48 89 74 24 18 57 48 83 EC 20 8B F9 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 1D";
    constexpr std::uint64_t kEntry = kBase + 0x2000;
    constexpr std::uint64_t kCallerInExe = kBase + 0x1234;
    constexpr std::uint64_t kCallerElsewhere = 0x7FF0AAAA0000;

    std::uint64_t g_fakeTick = 0;
    std::uint64_t FakeTicks()
    {
        return g_fakeTick += 500;   // 500 ms per reading at 1,000 ticks per second
    }
    constexpr std::uint64_t kFakeCyclesPerMs = 3'000'000;   // a 3 GHz time-stamp counter
    class FakeTraceHost final : public f4se::TraceHost
    {
    public:
        explicit FakeTraceHost(FakeMemory& m) : memory(m) {}
        std::uint64_t AllocateNear(std::uint64_t, std::size_t) override { ++allocations; return stub; }
        bool WriteStub(std::uint64_t a, std::span<const std::uint8_t> b) override { memory.PutBytes(a, b.data(), b.size()); return true; }
        bool PatchWord(std::uint64_t a, std::uint64_t expected, std::uint64_t replacement) override
        {
            ++patchAttempts;
            std::uint64_t current = 0;
            if (!memory.Read(a, &current, 8) || current != expected) return false;
            memory.Put(a, replacement);
            return true;
        }
        std::uint64_t DetourAddress() const override { return 0x7FF012340000; }
        void SetTrampoline(std::uint64_t a) override { trampoline = a; }
        f4se::LookupTraceRecorder& Recorder() override { return recorder; }
        std::uint32_t CurrentThreadId() const override { return thread; }
        std::string ModuleOf(std::uint64_t) const override { return "OtherMod.dll"; }
        std::uint64_t Cycles() const override { return g_fakeTick * kFakeCyclesPerMs; }

        FakeMemory& memory;
        std::uint64_t stub = 0x150000000;
        std::uint64_t trampoline = 0;
        std::uint32_t thread = 1;
        int allocations = 0, patchAttempts = 0;
        f4se::LookupTraceRecorder recorder;
    };

    struct TraceSetup
    {
        bool trace = true;
        bool verify = false;
        bool approved = true;
        bool withHost = true;
        bool prologue = true;
        std::string status = "verified";
        std::string signature = kPrologueSignature;
        std::string siteRow = "1.10.163.0\tTESForm::LookupByID\t0x00002000\t48 89 5C 24 08\ttest\n";
        std::uint64_t stub = 0x150000000;
    };

    struct TraceRun
    {
        std::unique_ptr<FakeMemory> memory;
        std::unique_ptr<FakeTraceHost> host;
        std::vector<std::string> lines;
        bool installed = false;
        std::uint64_t originalWord = 0;
    };

    TraceRun RunTrace(const TraceSetup& setup, const std::function<void(FakeTraceHost&)>& during = {},
                      const std::function<void(FakeMemory&)>& beforeSave = {},
                      const std::function<void(FakeTraceHost&)>& duringLoad = {})
    {
        TraceRun run;
        run.memory = std::make_unique<FakeMemory>(SampleEngine());
        auto& m = *run.memory;
        PutImage(m);
        if (setup.prologue) m.PutBytes(kEntry, kPrologue, sizeof kPrologue);
        m.Read(kEntry, &run.originalWord, 8);
        m.Put(kBase + 0x60100, kHandler);
        run.host = std::make_unique<FakeTraceHost>(m);
        run.host->stub = setup.stub;
        FakeLookup lookup;
        lookup.forms = { { 0x00000007, 0x50000000 } };

        g_callbacks.clear();
        auto sink = std::make_shared<diagnostics::MemorySink>();
        f4se::DiagnosticsPlugin plugin({ sink });
        g_current = &plugin;
        f4se::F4SEInterface iface{ f4se::MakeExeVersion(0, 6, 23), f4se::kRuntime_1_10_163, 0, 0, &FakeQuery, &FakeHandle, nullptr };
        f4se::PluginInfo info{};
        CHECK(plugin.Query(&iface, &info));
        f4se::PluginSettings settings;
        const std::string rows =
            "1.10.163.0\tTESForm::LookupByID\tfunction\t0x00002000\t" + setup.status + "\thigh\ttest\tRL-test\n"
            "1.10.163.0\tTESDataHandler::Singleton\tglobal\t0x00060100\tlocated\thigh\ttest\t-\n";
        settings.addressDirectory = AddressDir("trace" + setup.status, rows, setup.approved);
        const auto dir = std::filesystem::temp_directory_path() / "atlas_f4se_trace";
        settings.signatureDirectory = dir / "signatures";
        settings.hookSiteDirectory = dir / "hooksites";
        std::filesystem::create_directories(settings.signatureDirectory);
        std::filesystem::create_directories(settings.hookSiteDirectory);
        std::ofstream(settings.signatureDirectory / "1.10.163.0.tsv")
            << "runtime\tid\trva\tpattern\tsource\n1.10.163.0\tTESForm::LookupByID\t0x00002000\t" << setup.signature << "\ttest\n";
        std::ofstream(settings.hookSiteDirectory / "1.10.163.0.tsv") << "runtime\tid\trva\tstolen_bytes\tnote\n" << setup.siteRow;
        settings.probeAddresses = false;
        settings.traceLookup = setup.trace;
        settings.verifyLookup = setup.verify;
        f4se::HostServices host{ &m, kBase, "C:\\Game\\Fallout4.exe", kTestSha, &lookup };
        if (setup.withHost) host.trace = run.host.get();
        host.ticks = &FakeTicks;
        host.tickFrequency = 1000;
        CHECK(plugin.Load(&iface, settings, host, &Forward));

        using M = f4se::F4SEMessagingInterface;
        Send(M::kMessage_PostLoad);
        Send(M::kMessage_PostPostLoad);
        Send(M::kMessage_PostPostLoad);   // installs once only
        Send(M::kMessage_GameDataReady, reinterpret_cast<void*>(std::uintptr_t{ 1 }), 1);
        if (during) during(*run.host);
        Send(M::kMessage_GameLoaded);
        char save[] = "Test";
        Send(M::kMessage_PreLoadGame, save, 4);
        if (duringLoad) duringLoad(*run.host);
        Send(M::kMessage_PostLoadGame, reinterpret_cast<void*>(std::uintptr_t{ 1 }), 1);
        if (beforeSave) beforeSave(m);
        Send(M::kMessage_PreSaveGame, save, 4);
        g_current = nullptr;
        run.lines = sink->Lines();
        run.installed = plugin.LookupTraceInstalled();
        return run;
    }

    std::uint64_t WordAt(FakeMemory& m, std::uint64_t a)
    {
        std::uint64_t w = 0;
        m.Read(a, &w, 8);
        return w;
    }
}

TEST_CASE("lookup trace: off by default - nothing allocated or written")
{
    TraceSetup setup;
    setup.trace = false;
    auto r = RunTrace(setup);
    CHECK(!r.installed);
    CHECK_EQ(r.host->allocations, 0);
    CHECK_EQ(r.host->patchAttempts, 0);
    CHECK_EQ(WordAt(*r.memory, kEntry), r.originalWord);
    for (const char* t : { "Lookup trace refused", "Lookup trace installed", "Lookup trace summary" }) CHECK(!Contains(r.lines, t));
    CHECK(Contains(r.lines, "Save load time | Milliseconds: 500 | Lookup trace: off"));   // the comparison run   // the comparison run

    f4se::PluginSettings s;
    std::vector<std::string> w;
    s.ApplyIni("bTraceLookup=true\n", w);
    CHECK(!s.traceLookup);   // only an explicit 1 enables it
    s.ApplyIni("bTraceLookup=1\n", w);
    CHECK(s.traceLookup);
}

TEST_CASE("lookup trace: every gate refuses before anything is written")
{
    struct Gate { TraceSetup setup; const char* reason; };
    std::vector<Gate> gates;
    auto add = [&](auto change, const char* reason) { TraceSetup s; change(s); gates.push_back({ s, reason }); };
    add([](TraceSetup& s) { s.withHost = false; }, "this build has no hook installer");
    add([](TraceSetup& s) { s.approved = false; }, "not one the address database was located against");
    add([](TraceSetup& s) { s.status = "located"; }, "purpose 'hook' requires verified");
    add([](TraceSetup& s) { s.prologue = false; }, "hook gate: signature: mismatch");   // other build / another mod's hook
    add([](TraceSetup& s) { s.siteRow = ""; }, "no reviewed hook site");
    add([](TraceSetup& s) { s.siteRow = "1.10.163.0\tTESForm::LookupByID\t0x00002008\t48 89 5C 24 08\ttest\n"; }, "hook site RVA differs");
    add([](TraceSetup& s) { s.siteRow = "1.10.163.0\tTESForm::LookupByID\t0x00002000\t48 89 5C 24 09\ttest\n"; }, "differ from the reviewed stolen bytes");
    add([](TraceSetup& s) { s.signature = "48 ?? 5C 24 08 48 89 74"; }, "does not pin stolen byte +1");
    add([](TraceSetup& s) { s.stub = 0; }, "no memory for the trampoline");
    add([](TraceSetup& s) { s.stub = kEntry + 0x90000000ull; }, "out of rel32 range");
    for (const auto& g : gates)
    {
        auto r = RunTrace(g.setup);
        CHECK(!r.installed);
        CHECK_EQ(r.host->patchAttempts, 0);
        CHECK_EQ(WordAt(*r.memory, kEntry), r.originalWord);
        CHECK(Contains(r.lines, "Lookup trace refused | Reason: "));
        CHECK(Contains(r.lines, g.reason));
        if (!Contains(r.lines, g.reason)) std::printf("    expected reason: %s\n", g.reason);
        CHECK(!Contains(r.lines, "Lookup trace installed"));
        CHECK(!Contains(r.lines, "Lookup trace summary"));
    }
}

TEST_CASE("lookup trace: installs once, patches exactly the planned word, reports every bucket and caller")
{
    auto r = RunTrace(TraceSetup{}, [](FakeTraceHost& h) {
        auto& rec = h.recorder;
        for (int i = 0; i < 3; ++i) rec.Record(0x00000007, true, kCallerInExe, 1);
        rec.Record(0x01000800, false, kCallerInExe, 2);       // A.esp, missing form, another thread
        rec.Record(0x05000001, false, kCallerElsewhere, 1);   // above the 2 loaded full plugins
        rec.Record(0xFE000123, true, kCallerInExe, 1);        // light FE:000
        rec.Record(0xFF000001, false, kCallerElsewhere, 1);   // runtime-created
    });
    CHECK(r.installed);
    CHECK_EQ(r.host->allocations, 1);
    CHECK_EQ(r.host->patchAttempts, 1);
    // E9 rel32(stub - (entry + 5)), then the original bytes +5..+7 (48 89 74).
    const auto rel = static_cast<std::uint32_t>(0x150000000ull - (kEntry + 5));
    const std::uint64_t expected = 0xE9ull | (static_cast<std::uint64_t>(rel) << 8) | (0x48ull << 40) | (0x89ull << 48) | (0x74ull << 56);
    CHECK_EQ(WordAt(*r.memory, kEntry), expected);
    CHECK_EQ(r.host->trampoline, 0x150000010ull);
    std::uint8_t stolen[5] = {};
    CHECK(r.memory->Read(0x150000010, stolen, 5));
    CHECK(std::memcmp(stolen, kPrologue, 5) == 0);
    CHECK(Contains(r.lines, "Hook site database loaded | File: 1.10.163.0.tsv | Entries: 1"));
    CHECK(Contains(r.lines, "Lookup trace installed | Function: TESForm::LookupByID | RVA: 0x00002000 | Trampoline: 0x0000000150000010 | Original bytes: 48 89 5C 24 08 48 89 74 | Patched bytes: E9"));
    CHECK(Contains(r.lines, "| Read-back: match | Install thread: 1 |"));

    CHECK(Contains(r.lines, "Lookup trace summary | Trigger: GameLoaded | Calls: 7 | Install thread: 6 | Other threads: 1 | Distinct callers: 2 | Caller overflow: 0 | Entry intact: yes | Reporting thread: 1 (install thread)"));
    CHECK(Contains(r.lines, "Lookup trace summary | Trigger: PostLoadGame"));
    CHECK(Contains(r.lines, "Lookup trace summary | Trigger: PreSaveGame"));
    CHECK(Contains(r.lines, "Lookup trace space | Space: full (00-FD) | Calls: 5 | Null: 2"));
    CHECK(Contains(r.lines, "Lookup trace space | Space: full, index >= loaded count 0x02 | Calls: 1 | Null: 1"));
    CHECK(Contains(r.lines, "Lookup trace space | Space: light (FE) | Calls: 1 | Null: 0"));
    CHECK(Contains(r.lines, "Lookup trace space | Space: runtime-created (FF) | Calls: 1 | Null: 1"));
    CHECK(Contains(r.lines, "Lookup trace index | Index: 0x00 | Plugin: Fallout4.esm | Calls: 3 | Null: 0"));
    CHECK(Contains(r.lines, "Lookup trace index | Index: 0x01 | Plugin: A.esp | Calls: 1 | Null: 1"));
    CHECK(Contains(r.lines, "Lookup trace index | Index: 0x05 | Plugin: - | Calls: 1 | Null: 1"));
    CHECK(Contains(r.lines, "Lookup trace caller | Rank: 1 | Module: Fallout4.exe | Return RVA: 0x00001234 | Calls: 5"));
    CHECK(Contains(r.lines, "Lookup trace caller | Rank: 2 | Module: OtherMod.dll | Return address: 0x00007FF0AAAA0000 | Calls: 2"));
    CHECK(Contains(r.lines, "Save load time | Milliseconds: 500 | Lookup trace: on"));
    // 1000: the install reads the clock once (trace calibration) before the PostPostLoad reading.
    CHECK(Contains(r.lines, "Startup timing | Plugin load to PostPostLoad ms: 1000 | PostPostLoad to GameDataReady ms: 500 | GameDataReady to GameLoaded ms: 500 | Lookup trace: on"));
    CHECK(Contains(r.lines, "Lookup trace out-of-range index | Index: 0x05 | Calls: 1 | Null: 1 | First: 0x05000001 from OtherMod.dll at 0x00007FF0AAAA0000 | Latest: 0x05000001 from OtherMod.dll at 0x00007FF0AAAA0000"));
    CHECK(!Contains(r.lines, "Lookup trace out-of-range index | Index: 0x01"));   // A.esp is loaded
    CHECK(Contains(r.lines, "Lookup trace threads | Distinct: 2 | Overflow: 0"));
    CHECK(Contains(r.lines, "Lookup trace thread | Thread: 1 | Calls: 6 | Role: install thread"));
    CHECK(Contains(r.lines, "Lookup trace thread | Thread: 2 | Calls: 1 | Role: -"));
    CHECK(Contains(r.lines, "Lookup trace callers outside the exe | Count: 1"));
    CHECK(Contains(r.lines, "Lookup trace outside caller | Module: OtherMod.dll | Return address: 0x00007FF0AAAA0000 | Calls: 2"));
}

TEST_CASE("lookup trace: a rare caller in another DLL is listed even when it is not in the top 25")
{
    auto r = RunTrace(TraceSetup{}, [](FakeTraceHost& h) {
        for (std::uint64_t c = 0; c < 30; ++c)
            for (int i = 0; i < 10; ++i) h.recorder.Record(0x00000007, true, kBase + 0x1000 + c * 16, 1);
        h.recorder.Record(0x00000007, true, kCallerElsewhere, 2);   // one call from another module
        h.thread = 9;                                               // reports come from another thread
    });
    CHECK(!Contains(r.lines, "Lookup trace caller | Rank: 26"));
    CHECK(!Contains(r.lines, "Lookup trace caller | Rank: 25 | Module: OtherMod.dll"));
    CHECK(Contains(r.lines, "Lookup trace outside caller | Module: OtherMod.dll | Return address: 0x00007FF0AAAA0000 | Calls: 1"));
    CHECK(Contains(r.lines, "| Reporting thread: 9 (another thread)"));
}

TEST_CASE("lookup trace: an entry overwritten after install is reported, and the lookup test steps aside")
{
    TraceSetup setup;
    setup.verify = true;
    auto r = RunTrace(setup, {}, [](FakeMemory& m) { m.Put(kEntry, std::uint64_t{ 0x9090909090909090ull }); });
    CHECK(r.installed);
    CHECK(Contains(r.lines, "Lookup trace summary | Trigger: PostLoadGame | Calls: 0"));
    CHECK(Contains(r.lines, "| Entry intact: yes |"));
    CHECK(Contains(r.lines, "Entry intact: NO: overwritten since install; later counts are incomplete"));
    CHECK(Contains(r.lines, "Lookup test refused | Reason: the lookup trace hook is installed"));
    CHECK(!Contains(r.lines, "about to call"));
}

TEST_CASE("lookup trace recorder: buckets, null counts, threads, caller table overflow")
{
    auto rec = std::make_unique<f4se::LookupTraceRecorder>();
    rec->SetMainThread(7);
    rec->Record(0x00000014, true, 0x1000, 7);
    rec->Record(0xFD000001, false, 0x1000, 8);
    rec->Record(0xFEFFF001, false, 0x2000, 7);   // light index 0xFFF
    rec->Record(0xFF123456, true, 0, 7);         // no caller recorded for a null return address
    auto s = rec->Take();
    CHECK_EQ(s.Calls(), 4u);
    CHECK_EQ(s.mainThread, 3u);
    CHECK_EQ(s.otherThreads, 1u);
    CHECK_EQ(s.full[0x00], 1u);
    CHECK_EQ(s.fullNull[0xFD], 1u);
    CHECK_EQ(s.light[0xFFF], 1u);
    CHECK_EQ(s.LightNull(), 1u);
    CHECK_EQ(s.runtime, 1u);
    CHECK_EQ(s.AboveLoaded(0xFD, false), 1u);
    CHECK_EQ(s.AboveLoaded(0xFE, false), 0u);
    CHECK_EQ(s.callers.size(), 2u);
    CHECK(s.callers[0].returnAddress == 0x1000 && s.callers[0].calls == 2);

    for (std::uint64_t i = 1; i <= 2 * f4se::kTraceCallerSlots; ++i) rec->Record(1, true, 0x10000 + i * 16, 7);
    s = rec->Take();
    CHECK(s.callerOverflow > 0);
    CHECK(s.callers.size() <= f4se::kTraceCallerSlots);
    CHECK_EQ(s.callers.size() + s.callerOverflow, 2 + 2 * f4se::kTraceCallerSlots);
}

TEST_CASE("lookup trace: callers are placed in their function and their call instruction is decoded")
{
    auto r = RunTrace(TraceSetup{}, [](FakeTraceHost& h) {
        auto& m = h.memory;
        // 0x1080 (function 0x1000-0x1100): call rel32 straight to the lookup at 0x2000.
        const std::int32_t rel = 0x2000 - 0x1080;
        const std::uint8_t direct[] = { 0x90, 0x90, 0xE8 };
        m.PutBytes(kBase + 0x1079, direct, sizeof direct);
        m.PutBytes(kBase + 0x107C, &rel, 4);
        // 0x3050 (chained fragment 0x3000 whose parent is 0x2000): call [rip+disp32].
        const std::uint8_t indirect[] = { 0x90, 0xFF, 0x15, 0x10, 0x00, 0x00, 0x00 };
        m.PutBytes(kBase + 0x3049, indirect, sizeof indirect);
        const std::uint8_t unwind[] = { 0x21, 0x00, 0x00, 0x00 };   // UNW_FLAG_CHAININFO, no codes; the parent follows
        m.PutBytes(kBase + 0x51020, unwind, sizeof unwind);
        const std::uint32_t parent[] = { 0x2000, 0x2400, 0x51010 };
        m.PutBytes(kBase + 0x51024, parent, sizeof parent);
        // 0x10C0: call rel32 to another function (which reaches the lookup by itself).
        const std::int32_t other = 0x1000 - 0x10C0;
        const std::uint8_t call[] = { 0x90, 0x90, 0xE8 };
        m.PutBytes(kBase + 0x10B9, call, sizeof call);
        m.PutBytes(kBase + 0x10BC, &other, 4);
        // 0x10E0: call [rax+0x18] (virtual call); 0x10F0: call rax.
        const std::uint8_t vcall[] = { 0x90, 0x90, 0x90, 0x90, 0xFF, 0x50, 0x18 };
        m.PutBytes(kBase + 0x10D9, vcall, sizeof vcall);
        const std::uint8_t rcall[] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0xFF, 0xD0 };
        m.PutBytes(kBase + 0x10E9, rcall, sizeof rcall);
        for (int i = 0; i < 5; ++i) h.recorder.Record(7, true, kBase + 0x1080, 1);
        for (int i = 0; i < 4; ++i) h.recorder.Record(7, true, kBase + 0x3050, 1);
        for (int i = 0; i < 3; ++i) h.recorder.Record(7, true, kBase + 0x10C0, 1);
        for (int i = 0; i < 2; ++i) h.recorder.Record(7, true, kBase + 0x10E0, 1);
        h.recorder.Record(7, true, kBase + 0x10F0, 1);
    });
    CHECK(Contains(r.lines, "Lookup trace caller | Rank: 1 | Module: Fallout4.exe | Return RVA: 0x00001080 | Calls: 5 | Function: 0x00001000 +128 | Call: direct call"));
    CHECK(Contains(r.lines, "Lookup trace caller | Rank: 2 | Module: Fallout4.exe | Return RVA: 0x00003050 | Calls: 4 | Function: 0x00002000 (via chained fragment 0x00003000) +4176 | Call: indirect call through the pointer at RVA 0x00003060"));
    CHECK(Contains(r.lines, "Return RVA: 0x000010C0 | Calls: 3 | Function: 0x00001000 +192 | Call: call to RVA 0x00001000 (reaches the lookup from there; e.g. a tail jump)"));
    CHECK(Contains(r.lines, "Return RVA: 0x000010E0 | Calls: 2 | Function: 0x00001000 +224 | Call: call through [register+0x18] (virtual or table call)"));
    CHECK(Contains(r.lines, "Return RVA: 0x000010F0 | Calls: 1 | Function: 0x00001000 +240 | Call: call through a register"));
}

TEST_CASE("lookup trace recorder: null samples per index and per-thread counts")
{
    auto rec = std::make_unique<f4se::LookupTraceRecorder>();
    rec->Record(0xE3000001, false, 0x1111, 5);
    rec->Record(0xE3000002, true, 0x2222, 5);    // found: not a null sample
    rec->Record(0xE3000003, false, 0x3333, 6);
    auto s = rec->Take();
    CHECK_EQ(s.nullSamples[0xE3].firstId, 0xE3000001u);
    CHECK_EQ(s.nullSamples[0xE3].firstCaller, 0x1111u);
    CHECK_EQ(s.nullSamples[0xE3].lastId, 0xE3000003u);
    CHECK_EQ(s.nullSamples[0xE3].lastCaller, 0x3333u);
    CHECK_EQ(s.nullSamples[0x00].firstId, 0u);
    CHECK_EQ(s.threads.size(), 2u);
    CHECK(s.threads[0].id == 5 && s.threads[0].calls == 2);
    for (std::uint32_t t = 100; t < 100 + 2 * f4se::kTraceThreadSlots; ++t) rec->Record(1, true, 0, t);
    s = rec->Take();
    CHECK(s.threadOverflow > 0);
    CHECK_EQ(s.threads.size() + s.threadOverflow, 2 + 2 * f4se::kTraceThreadSlots);
}

TEST_CASE("lookup trace: light IDs above the loaded light count are counted per index")
{
    auto r = RunTrace(TraceSetup{}, [](FakeTraceHost& h) {
        h.recorder.Record(0xFE000123, true, kCallerInExe, 1);   // FE:000, Light.esp: loaded
        for (int i = 0; i < 3; ++i) h.recorder.Record(0xFE005001, false, kCallerInExe, 1);
        h.recorder.Record(0xFEFFF001, false, kCallerInExe, 1);
    });
    CHECK(Contains(r.lines, "Lookup trace space | Space: light, index >= loaded count FE:001 | Calls: 4 | Null: 4 | Indices: 2"));
    CHECK(Contains(r.lines, "Lookup trace out-of-range light index | Index: FE:005 | Calls: 3 | Null: 3"));
    CHECK(Contains(r.lines, "Lookup trace out-of-range light index | Index: FE:FFF | Calls: 1 | Null: 1"));
    CHECK(!Contains(r.lines, "Lookup trace out-of-range light index | Index: FE:000"));
}

TEST_CASE("lookup trace: measured time in the lookup and in the recording, overall and during the save load")
{
    auto timed = [](FakeTraceHost& h, int calls, std::uint32_t thread) {
        for (int i = 0; i < calls; ++i)
        {
            const auto slot = h.recorder.Record(7, true, kCallerInExe, thread);
            h.recorder.AddTicks(slot, kFakeCyclesPerMs, 300);   // 1 ms in the lookup, 100 ns recording
        }
    };
    auto r = RunTrace(TraceSetup{}, [&](FakeTraceHost& h) { timed(h, 10, 1); }, {}, [&](FakeTraceHost& h) { timed(h, 4, 2); });
    CHECK(Contains(r.lines, "Lookup trace cost | In the lookup ms (summed over threads): 10.0 | Recording ms (summed over threads): 0.0 | "
                            "Recording per lookup ns: 100 | Timed calls: 10 | Clock MHz: 3000"));
    CHECK(Contains(r.lines, "Lookup trace save-load cost | Lookups: 4 | In the lookup ms (summed over threads): 4.0 | "
                            "Recording ms (summed over threads): 0.0 | Recording as % of save load: 0.00 | Save load ms: 500"));
    CHECK(Contains(r.lines, "Lookup trace thread | Thread: 1 | Calls: 10 | Role: install thread | Lookup ms: 10.0 | Recording ms: 0.0"));
    CHECK(Contains(r.lines, "Lookup trace thread | Thread: 2 | Calls: 4 | Role: - | Lookup ms: 4.0"));

    // Totals and snapshot agree; a call on an untracked thread is counted but not timed.
    f4se::LookupTraceRecorder rec;
    const auto a = rec.Record(1, true, 0, 9);
    rec.AddTicks(a, 50, 5);
    rec.AddTicks(a, 50, 5);
    rec.AddTicks(f4se::kTraceNoThreadSlot, 1000, 1000);   // ignored
    CHECK_EQ(rec.Record(1, true, 0, 0), f4se::kTraceNoThreadSlot);
    const auto totals = rec.Totals();
    CHECK(totals.calls == 1 && totals.lookupTicks == 100 && totals.recordTicks == 10);
    const auto snap = rec.Take();
    CHECK(snap.LookupTicks() == 100 && snap.RecordTicks() == 10 && snap.TimedCalls() == 1 && snap.Calls() == 2);
}

TEST_CASE("F4SE message lines carry the wall-clock time when the host provides it")
{
    g_callbacks.clear();
    auto sink = std::make_shared<diagnostics::MemorySink>();
    f4se::DiagnosticsPlugin plugin({ sink });
    g_current = &plugin;
    f4se::F4SEInterface iface{ f4se::MakeExeVersion(0, 6, 23), f4se::kRuntime_1_10_163, 0, 0, &FakeQuery, &FakeHandle, nullptr };
    f4se::PluginInfo info{};
    CHECK(plugin.Query(&iface, &info));
    f4se::PluginSettings settings;
    settings.probeAddresses = false;
    f4se::HostServices host;
    host.clock = [] { return std::string("12/15/2026 - 10:00:00.250"); };
    CHECK(plugin.Load(&iface, settings, host, &Forward));
    char save[] = "Test";
    Send(f4se::F4SEMessagingInterface::kMessage_PreLoadGame, save, 4);
    Send(f4se::F4SEMessagingInterface::kMessage_PostLoad);
    g_current = nullptr;
    CHECK(Contains(sink->Lines(), "F4SE message PreLoadGame | Data: Test | Clock: 12/15/2026 - 10:00:00.250"));
    CHECK(Contains(sink->Lines(), "F4SE message PostLoad | Clock: 12/15/2026 - 10:00:00.250"));
}

TEST_CASE("lookup trace recorder: up to four distinct callers per index on the null path")
{
    auto rec = std::make_unique<f4se::LookupTraceRecorder>();
    for (std::uint64_t c = 1; c <= 6; ++c)
        for (std::uint64_t k = 0; k < c; ++k) rec->Record(0xF6000001, false, 0x1000 * c, 1);
    rec->Record(0xF6000002, true, 0x9000, 1);   // found: not a null caller
    const auto s = rec->Take();
    const auto& n = s.nullSamples[0xF6];
    CHECK(n.callers[0].returnAddress == 0x1000 && n.callers[0].calls == 1);
    CHECK(n.callers[3].returnAddress == 0x4000 && n.callers[3].calls == 4);
    CHECK_EQ(n.otherCallers, 11u);   // callers 5 and 6
    CHECK_EQ(n.ids.size(), f4se::kTraceNullIds);   // 21 null lookups; the first 16 kept
    CHECK(n.ids[0] == 0xF6000001 && n.ids[15] == 0xF6000001);
}

TEST_CASE("lookup trace: the code of a caller that looks up IDs above the loaded count is logged once, with its references")
{
    auto r = RunTrace(TraceSetup{}, [](FakeTraceHost& h) {
        auto& m = h.memory;
        // Make the whole .text readable (the reference scan reads it in chunks), keeping the entry and its code.
        std::vector<std::uint8_t> zeros(0x40000, 0x00);
        m.PutBytes(kBase + 0x1000, zeros.data(), 0x1000);
        m.PutBytes(kBase + 0x2020, zeros.data(), 0x41000 - 0x2020);
        // 0x1080 (function 0x1000-0x1100): call rel32 to the lookup at 0x2000.
        const std::int32_t rel = 0x2000 - 0x1080;
        m.Put(kBase + 0x107B, std::uint8_t{ 0xE8 });
        m.PutBytes(kBase + 0x107C, &rel, 4);
        // Two references to the caller's function 0x1000: a call at 0x2500 (no .pdata entry) and a jmp at 0x3010.
        const std::int32_t toCall = 0x1000 - (0x2500 + 5), toJump = 0x1000 - (0x3010 + 5);
        m.Put(kBase + 0x2500, std::uint8_t{ 0xE8 });
        m.PutBytes(kBase + 0x2501, &toCall, 4);
        m.Put(kBase + 0x3010, std::uint8_t{ 0xE9 });
        m.PutBytes(kBase + 0x3011, &toJump, 4);
        for (int i = 0; i < 3; ++i) h.recorder.Record(0x05000010 + static_cast<std::uint32_t>(i), false, kBase + 0x1080, 1);
    });
    CHECK(Contains(r.lines, "Lookup trace out-of-range index | Index: 0x05 | Calls: 3 | Null: 3"));
    CHECK(Contains(r.lines, "Null callers: Fallout4.exe+0x00001080 (3)"));
    CHECK(Contains(r.lines, "Lookup trace out-of-range IDs | Index: 0x05 | First null IDs: 0x05000010 0x05000011 0x05000012"));
    CHECK(Contains(r.lines, "Lookup caller | Caller: Fallout4.exe+0x00001080 | Out-of-range null lookups: 3 | Function: 0x00001000 | Fragment: 0x00001000-0x00001100 | Call: direct call"));
    CHECK(Contains(r.lines, "Lookup caller code | Caller: 0x00001080 | Part: fragment with the call | RVA: 0x00001060 | Bytes: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 E8 80 0F 00 00"));
    CHECK(Contains(r.lines, "Lookup caller references | Function: 0x00001000 | Direct references: 2"));
    CHECK(Contains(r.lines, "Lookup caller reference | Function: 0x00001000 | Site: 0x00002500 | Kind: call | In function: -"));
    CHECK(Contains(r.lines, "Lookup caller reference | Function: 0x00001000 | Site: 0x00003010 | Kind: jmp | In function: 0x00003000"));   // chain parent not written here
    // Logged once per session: three summaries (GameLoaded, PostLoadGame, PreSaveGame), one dump.
    std::size_t dumps = 0;
    for (const auto& line : r.lines)
        if (line.find("Lookup caller | Caller:") != std::string::npos) ++dumps;
    CHECK_EQ(dumps, 1u);
}

TEST_CASE("lookup trace: no save-load cost line with the trace off")
{
    TraceSetup setup;
    setup.trace = false;
    auto r = RunTrace(setup);
    CHECK(!Contains(r.lines, "Lookup trace save-load cost"));
    CHECK(!Contains(r.lines, "Lookup trace cost"));
}

TEST_CASE("code comparison: SHA-256 test vectors")
{
    auto hex = [](const std::string& t) {
        return f4se::Sha256Hex(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(t.data()), t.size()));
    };
    CHECK_EQ(hex(""), std::string("E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855"));
    CHECK_EQ(hex("abc"), std::string("BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"));
    CHECK_EQ(hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
             std::string("248D6A61D20638B8E5C026930C3E6039A33CE45964FF2167F6ECEDD419DB06C1"));
    CHECK_EQ(hex("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu"),
             std::string("CF5B16A778AF8380036CE59E7B0492370B249B11E8F07A51AFAC45037AFEE9D1"));
}

TEST_CASE("code identity: exact ranges are hashed and compared with published hashes, in any case")
{
    FakeMemory m;
    PutImage(m);
    std::vector<std::uint8_t> code(0x400);
    for (std::size_t i = 0; i < code.size(); ++i) code[i] = static_cast<std::uint8_t>(i * 7);
    m.PutBytes(kBase + 0x2000, code.data(), code.size());
    const auto image = f4se::ReadImage(m, kBase);

    // An exact range ignores the .pdata entry that starts at 0x2000.
    f4se::CodeTarget exact;
    exact.rva = 0x2000;
    exact.window = 0x20;
    exact.exact = true;
    const auto fp = f4se::FingerprintCode(m, kBase, image, exact);
    CHECK(fp.ok);
    CHECK_EQ(fp.source, std::string("exact range"));
    CHECK_EQ(fp.end, 0x2020u);

    std::string lower = f4se::Sha256Hex(std::span<const std::uint8_t>(code.data(), 0x20));
    for (auto& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const std::vector<f4se::KnownCodeHash> known{ { 0x2000, 0x20, lower },
                                                  { 0x2020, 0x10, std::string(64, '0') },   // wrong hash
                                                  { 0x9000, 0x10, std::string(64, '0') } };  // not readable
    const auto r = f4se::CheckCodeIdentity(m, kBase, image, known);
    CHECK_EQ(r.total, 3u);
    CHECK_EQ(r.read, 2u);
    CHECK_EQ(r.matched, 1u);
    CHECK_EQ(r.mismatches.size(), 2u);
    if (r.mismatches.size() != 2) return;
    CHECK(r.mismatches[0].find("0x00002020: expected 0000") != std::string::npos);
    CHECK(r.mismatches[1].find("0x00009000: unreadable") != std::string::npos);

    // Every default target is a whole function of a stated length, listed once, and its bytes fit in the log.
    const auto& defaults = f4se::DefaultCodeTargets();
    CHECK(defaults.size() <= f4se::kMaxCompareTargets);
    std::set<std::uint32_t> seen;
    for (const auto& t : defaults)
    {
        CHECK(t.exact && t.window > 0 && t.window <= f4se::kMaxCompareBytes);
        CHECK(seen.insert(t.rva).second);
    }
    // The functions the MediumMasters mod patches are all in the list, and none is needed for the identity check.
    CHECK_EQ(std::count_if(defaults.begin(), defaults.end(), [](const auto& t) { return f4se::PatchedByMediumMod(t.rva); }), 17);
    for (const auto& t : f4se::DecompImageProbes()) CHECK(!f4se::PatchedByMediumMod(t.rva));
    CHECK_EQ(f4se::DecompImageProbes().size(), 16u);
    CHECK_EQ(f4se::kDecompImageProbesNeeded, 15u);
}

TEST_CASE("code comparison: range rule and parsing")
{
    FakeMemory m;
    PutImage(m);
    std::vector<std::uint8_t> code(0x400);
    for (std::size_t i = 0; i < code.size(); ++i) code[i] = static_cast<std::uint8_t>(i * 7);
    m.PutBytes(kBase + 0x2000, code.data(), code.size());
    std::vector<std::uint8_t> leaf(0x40, 0xCC);
    m.PutBytes(kBase + 0x5000, leaf.data(), leaf.size());
    const auto image = f4se::ReadImage(m, kBase);

    const auto entry = f4se::FingerprintCode(m, kBase, image, { 0x2000, 0, "entry" });
    CHECK(entry.ok);
    CHECK_EQ(entry.source, std::string(".pdata"));
    CHECK_EQ(entry.begin, 0x2000u);
    CHECK_EQ(entry.end, 0x2400u);
    CHECK_EQ(entry.sha256, f4se::Sha256Hex(code));

    const auto window = f4se::FingerprintCode(m, kBase, image, { 0x5000, 16, "leaf" });
    CHECK(window.ok);
    CHECK_EQ(window.source, std::string("fixed window (no .pdata entry)"));
    CHECK_EQ(window.end, 0x5010u);

    const auto inside = f4se::FingerprintCode(m, kBase, image, { 0x2010, 0, "inside" });
    CHECK(inside.ok);
    CHECK_EQ(inside.source, std::string("fixed window (RVA is inside another .pdata entry)"));
    CHECK_EQ(inside.end, 0x2050u);

    CHECK(!f4se::FingerprintCode(m, kBase, image, { 0x60010, 0, "data" }).ok);
    CHECK(!f4se::FingerprintCode(m, kBase, image, { 0x9000, 0, "unwritten" }).ok);

    std::vector<std::string> w;
    const auto parsed = f4se::ParseCodeTargets(" 0x131FA0:55, 1549F0 ,0x14012F980, zz, 0x10:999999", w);
    CHECK_EQ(parsed.size(), 3u);
    CHECK_EQ(parsed[0].rva, 0x131FA0u);
    CHECK_EQ(parsed[0].window, 55u);
    CHECK_EQ(parsed[1].rva, 0x1549F0u);
    CHECK_EQ(parsed[2].rva, 0x12F980u);
    CHECK_EQ(w.size(), 2u);

    f4se::PluginSettings s;
    std::vector<std::string> w2;
    s.ApplyIni("bCompareCode=yes\nsCompareCode=0x2000\n", w2);
    CHECK(!s.compareCode);
    CHECK_EQ(s.compareTargets.size(), 1u);
    s.ApplyIni("bCompareCode=1\n", w2);
    CHECK(s.compareCode);
}

TEST_CASE("code comparison: functions the MediumMasters mod patches are marked when it is installed (RL-0051)")
{
    auto memory = SampleEngine();
    PutImage(memory);
    std::vector<std::uint8_t> code(0x400, 0x90);
    memory.PutBytes(kBase + 0x2000, code.data(), code.size());
    const auto dir = std::filesystem::temp_directory_path() / "atlas_medium_mod";
    std::filesystem::create_directories(dir / "F4SE" / "Plugins");
    std::ofstream(dir / "F4SE" / "Plugins" / "MediumMasters.dll") << "x";
    static std::filesystem::path data;
    data = dir;
    g_tweakSettings = [](f4se::PluginSettings& s) {
        s.compareCode = true;
        s.compareTargets = { { 0x2000, 0, "test entry" }, { 0x131FA0, 55, "converter" } };   // the second is outside this small image
        s.dataDirectory = data;
    };
    const auto on = Simulate("documented", memory);
    g_tweakSettings = nullptr;
    std::filesystem::remove_all(dir);
    CHECK(Contains(on.lines, "Code comparison: MediumMasters.dll is installed (RL-0051)"));
    CHECK(Contains(on.lines, "| Name: test entry"));
    CHECK(!Contains(on.lines, "test entry (patched by MediumMasters)"));
    CHECK(Contains(on.lines, "Name: converter (patched by MediumMasters)"));
    CHECK(f4se::PatchedByMediumMod(0x131FA0) && !f4se::PatchedByMediumMod(0x152C90));   // the lookup trace's function is not patched
}

TEST_CASE("code comparison: off by default; on, it logs fingerprints and bytes without changing anything")
{
    auto memory = SampleEngine();
    PutImage(memory);
    std::vector<std::uint8_t> code(0x400, 0x90);
    memory.PutBytes(kBase + 0x2000, code.data(), code.size());

    auto off = Simulate("documented", memory);
    CHECK(!Contains(off.lines, "Code comparison"));

    g_tweakSettings = [](f4se::PluginSettings& s) {
        s.compareCode = true;
        s.compareTargets = { { 0x2000, 0, "test entry" }, { 0x9000, 0, "missing" } };
    };
    const auto on = Simulate("documented", memory);
    g_tweakSettings = nullptr;
    CHECK(Contains(on.lines, "Code comparison | Targets: 2 | Image: valid"));
    CHECK(Contains(on.lines, "Code fingerprint | RVA: 0x00002000 | Range: 0x00002000-0x00002400 | Bytes: 1024 | Source: .pdata | SHA-256: " + f4se::Sha256Hex(code) + " | Name: test entry"));
    CHECK(Contains(on.lines, "Code fingerprint bytes | RVA: 0x00002000 | At: 0x000023E0 | Bytes: 90 90"));
    CHECK(Contains(on.lines, "Code fingerprint | RVA: 0x00009000 | Problem: code unreadable"));
    CHECK(Contains(on.lines, "Code comparison done | Fingerprinted: 1 of 2"));
    CHECK(!Contains(on.lines, "MediumMasters"));
    // The decomp's ranges are not in this small fake image: none match, each is listed, and the result says so.
    CHECK(Contains(on.lines, "Code identity check (f4_decomp image_check) | Matched: 0 of 16 | Needed: 15 | Result: NOT the code the decomp describes"));
    CHECK(Contains(on.lines, "Code identity mismatch | Detail: 0x0002B110: unreadable"));
    CHECK_EQ(on.observations, 0);   // documented address: still no engine read
}

TEST_CASE("code comparison: refused on another runtime")
{
    auto memory = SampleEngine();
    PutImage(memory);
    g_tweakSettings = [](f4se::PluginSettings& s) { s.compareCode = true; };
    const auto r = Simulate("documented", memory, f4se::MakeExeVersion(1, 10, 984));
    g_tweakSettings = nullptr;
    CHECK(Contains(r.lines, "Code comparison refused"));
    CHECK(!Contains(r.lines, "Code fingerprint"));
}

namespace
{
    // A header-only plugin: TES4 with HEDR and the given masters, then optional record bytes.
    void WriteFakePlugin(const std::filesystem::path& path, const std::vector<std::string>& masters, std::uint32_t flags,
                         const std::vector<std::uint8_t>& records = {})
    {
        std::vector<std::uint8_t> body;
        auto put = [&](const void* p, std::size_t n) { const auto* c = static_cast<const std::uint8_t*>(p); body.insert(body.end(), c, c + n); };
        auto sub = [&](const char* type, const void* p, std::uint16_t n) { put(type, 4); put(&n, 2); put(p, n); };
        const std::uint8_t hedr[12] = { 0, 0, 0x80, 0x3F, 0, 0, 0, 0, 0x01, 0x08, 0, 0 };
        sub("HEDR", hedr, 12);
        for (const auto& m : masters)
        {
            sub("MAST", m.c_str(), static_cast<std::uint16_t>(m.size() + 1));
            const std::uint8_t data[8] = {};
            sub("DATA", data, 8);
        }
        std::vector<std::uint8_t> file;
        auto fput = [&](const void* p, std::size_t n) { const auto* c = static_cast<const std::uint8_t*>(p); file.insert(file.end(), c, c + n); };
        const auto size = static_cast<std::uint32_t>(body.size());
        const std::uint32_t zero = 0;
        const std::uint16_t formVersion = 131, zero16 = 0;
        fput("TES4", 4); fput(&size, 4); fput(&flags, 4); fput(&zero, 4); fput(&zero, 4); fput(&formVersion, 2); fput(&zero16, 2);
        fput(body.data(), body.size());
        fput(records.data(), records.size());
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    }
}

TEST_CASE("A4 dry run: off by default; on with a simulated limit, it logs the plan and changes nothing")
{
    const auto dir = std::filesystem::temp_directory_path() / "atlas_f4se_a4";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    WriteFakePlugin(dir / "Fallout4.esm", {}, 0x1);
    std::ofstream list(dir / "plugins.txt");
    for (int i = 1; i <= 5; ++i)
    {
        const auto name = "P" + std::to_string(i) + ".esp";
        WriteFakePlugin(dir / name, { "Fallout4.esm" }, 0);
        list << "*" << name << "\n";
    }
    list.close();

    auto memory = SampleEngine();
    auto off = Simulate("documented", memory);
    CHECK(!Contains(off.lines, "A4 dry run"));

    g_tweakSettings = [&](f4se::PluginSettings& s) {
        s.a4DryRun = true;
        s.a4DryRunLimit = 4;
        s.loadOrderFile = dir / "plugins.txt";
        s.dataDirectory = dir;
    };
    const auto on = Simulate("documented", memory);
    g_tweakSettings = nullptr;
    CHECK(Contains(on.lines, "A4 dry run | Full plugins: 6 | Limit: 4 | Usable: 4 | Mode: SIMULATED"));
    CHECK(Contains(on.lines, "A4 slot | Plugin: AtlasSlot01.esp | Installed: no (it would be added here) | Index: 0x03 | Keep own index: 3 full plugins"));
    CHECK(Contains(on.lines, "A4 would share: P3.esp | Position: 3 | Index today: 0x03 | New records: 0"));
    CHECK(Contains(on.lines, "A4 would share: P5.esp | Position: 5"));
    CHECK(Contains(on.lines, "A4 gate G1 (source reviewed, RL-0043)"));
    CHECK(Contains(on.lines, "A4 dry run done | Would share: 3 | Excluded: 0"));
    CHECK(Contains(on.lines, "Named by local ID: NPC_ 0, INFO 0, SCOL 0, interior CELL 0 | Read again by local ID: WRLD 0, CELL 0, QUST 0, DIAL 0, references 0 | "
                             "Medium format: fits as it is: only the header changes (the flag) | Status: would share"));
    CHECK(Contains(on.lines, "A4 sharing totals (decision 5, RL-0049) | Would share now: 3 | With the voice hook (L5): 3"));
    CHECK(Contains(on.lines, "By ID clash: 0 | By dialogue (needs L5): 0 | By edits of shared references (needs L10): 0"));
    CHECK(Contains(on.lines, "A4 save plugin list (C3, RL-0047) | Today: the save stores 6 of 6 full plugin names (8-bit count) | With C3: 4"));
    CHECK(Contains(on.lines, "If the previs test passes: 3 (0 Fallout4.esm-cell candidates, RL-0047 E) | ID clashes: 0 (0 would go with"));
    CHECK(Contains(on.lines, "Medium format instead of sharing (RL-0050) | Plugins past the limit: 3 | Fit as they are: 3 | Fit after new IDs: 0 | MediumMasters.dll: not installed"));
    CHECK(!Contains(on.lines, "Medium plugins (MediumMasters.dll installed"));
    CHECK(Contains(on.lines, "| Took ms: unavailable"));   // the test host has no clock
    CHECK_EQ(on.observations, 0);   // documented address: no engine read at all

    f4se::PluginSettings s;
    std::vector<std::string> w;
    s.ApplyIni("bA4DryRun=yes\niA4DryRunLimit=999\n", w);
    CHECK(!s.a4DryRun);
    CHECK_EQ(s.a4DryRunLimit, 0u);
    CHECK_EQ(w.size(), 1u);
    s.ApplyIni("bA4DryRun=1\niA4DryRunLimit=200\n", w);
    CHECK(s.a4DryRun);
    CHECK_EQ(s.a4DryRunLimit, 200u);
}

TEST_MAIN("f4se")
