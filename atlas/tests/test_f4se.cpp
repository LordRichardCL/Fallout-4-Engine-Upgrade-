// Atlas.PluginManager observer + Atlas Diagnostics plugin core, tested against fake engine memory and a fake F4SE.
#include "atlas/f4se/diagnostics_plugin.hpp"
#include "atlas/pluginmanager/observer.hpp"
#include "atlas_test.hpp"

#include <cstring>
#include <fstream>
#include <map>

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

    /// Engine state for: Fallout4.esm 0x00, A.esp 0x01, Light.esp FE:000.
    FakeMemory SampleEngine()
    {
        FakeMemory m;
        PutFile(m, 0x20000000, "Fallout4.esm", 0, 0, 0x1);
        PutFile(m, 0x20001000, "A.esp", 1, 0, 0);
        PutFile(m, 0x20002000, "Light.esp", 0, 0, 0x200);
        PutArray(m, kHandler + 0xFC0, 0x30000000, { 0x20000000, 0x20001000 });
        PutArray(m, kHandler + 0xFD8, 0x30001000, { 0x20002000 });
        return m;
    }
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

    std::filesystem::path AddressDir(const std::string& status)
    {
        const auto dir = std::filesystem::temp_directory_path() / ("atlas_f4se_tests_" + status);
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "1.10.163.0.tsv") << "runtime\tid\tkind\trva\tstatus\tconfidence\tsource\tevidence\n"
                                              << "1.10.163.0\tTESDataHandler::Singleton\tglobal\t0x00000100\t" << status << "\tmedium\ttest\t-\n";
        return dir;
    }

    struct Run
    {
        std::vector<std::string> lines;
        int observations = 0;
    };

    Run Simulate(const std::string& status, FakeMemory& memory, f4se::UInt32 runtime = f4se::kRuntime_1_10_163)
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
        settings.addressDirectory = AddressDir(status);
        CHECK(plugin.Load(&iface, settings, { &memory, 0x140000000 }, &Forward));
        Send(f4se::F4SEMessagingInterface::kMessage_PostLoad);
        Send(f4se::F4SEMessagingInterface::kMessage_GameDataReady, nullptr, 1);                         // false
        Send(f4se::F4SEMessagingInterface::kMessage_GameDataReady, reinterpret_cast<void*>(std::uintptr_t{ 1 }), 1);   // true
        Send(f4se::F4SEMessagingInterface::kMessage_GameLoaded);   // already observed: no second read
        char save[] = "Quick.fos";
        Send(f4se::F4SEMessagingInterface::kMessage_PreSaveGame, save, 9);
        g_current = nullptr;
        return { sink->Lines(), plugin.Observations() };
    }
}

TEST_CASE("plugin: documented address -> engine read refused, no memory touched")
{
    auto memory = SampleEngine();
    const auto r = Simulate("documented", memory);
    CHECK_EQ(r.observations, 0);
    CHECK_EQ(memory.reads, 0);
    CHECK(Contains(r.lines, "[ATLAS] [Runtime] Query | Runtime: 1.10.163.0 | Store: Bethesda/Steam | Generation: Old Gen"));
    CHECK(Contains(r.lines, "Listening for F4SE messages"));
    CHECK(Contains(r.lines, "F4SE message GameDataReady | Data: false"));
    CHECK(Contains(r.lines, "F4SE message GameDataReady | Data: true"));
    CHECK(Contains(r.lines, "Engine read refused by the address database | Address: TESDataHandler::Singleton"));
    CHECK(Contains(r.lines, "F4SE message PreSaveGame | Data: Quick.fos"));
}

TEST_CASE("plugin: located address -> loaded files observed once")
{
    auto memory = SampleEngine();
    memory.Put(std::uint64_t{ 0x140000000 + 0x100 }, kHandler);   // the singleton pointer at imageBase + RVA
    const auto r = Simulate("located", memory);
    CHECK_EQ(r.observations, 1);
    CHECK(Contains(r.lines, "[ATLAS] [PluginIndexing] Observed loaded files | Trigger: GameDataReady | Full: 2 | Light: 1 | Problems: 0"));
    CHECK(Contains(r.lines, "[ATLAS] [PluginIndexing] Plugin: A.esp | Assigned index: 0x01"));
    CHECK(Contains(r.lines, "[ATLAS] [PluginIndexing] Plugin: Light.esp | Assigned index: FE:000"));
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
    s.ApplyIni("[Diagnostics]\nbObserveLoadedFiles=0\nbFormLookup=1\n", warnings);
    CHECK(!s.observeLoadedFiles);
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
}

TEST_MAIN("f4se")
