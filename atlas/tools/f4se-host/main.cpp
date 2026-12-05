// f4se-host: loads AtlasDiagnostics.dll the way F4SE 0.6.23 does (F4SEPlugin_Query, then F4SEPlugin_Load), hands
// it a fake F4SEInterface + messaging interface, dispatches the lifecycle messages F4SE sends, then checks the log.
// Windows CI smoke test for the real DLL binary: exports, ABI, message handling and the address-database gate
// (the host is not Fallout4.exe and the shipped database has no 'located' entries, so reads must be refused), and
// that the read-only address probe runs through the real ReadProcessMemory reader.
//
// Usage: f4se-host <AtlasDiagnostics.dll> <log file>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "atlas/f4se/f4se_abi.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace atlas::f4se;

namespace
{
    struct Listener { PluginHandle handle; std::string sender; F4SEMessagingInterface::EventCallback callback; };
    std::vector<Listener> g_listeners;

    bool RegisterListener(PluginHandle handle, const char* sender, F4SEMessagingInterface::EventCallback callback)
    {
        g_listeners.push_back({ handle, sender ? sender : "", callback });
        return true;
    }

    bool Dispatch(PluginHandle, UInt32, void*, UInt32, const char*) { return true; }

    F4SEMessagingInterface g_messaging{ F4SEMessagingInterface::kInterfaceVersion, &RegisterListener, &Dispatch };

    void* QueryInterface(UInt32 id) { return id == kInterface_Messaging ? &g_messaging : nullptr; }
    PluginHandle GetPluginHandle() { return 7; }
    UInt32 GetReleaseIndex() { return 0; }

    void Send(UInt32 type, void* data, UInt32 length)
    {
        for (const auto& l : g_listeners)
            if (l.sender == "F4SE")
            {
                F4SEMessagingInterface::Message m{ "F4SE", type, length, data };
                l.callback(&m);
            }
    }

    int Fail(const char* what) { std::printf("f4se-host: FAIL %s\n", what); return 1; }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 3) { std::printf("usage: f4se-host <AtlasDiagnostics.dll> <log file>\n"); return 2; }
    SetEnvironmentVariableW(L"ATLAS_DIAGNOSTICS_LOG", argv[2]);
    DeleteFileW(argv[2]);

    HMODULE dll = LoadLibraryW(argv[1]);
    if (!dll) return Fail("LoadLibrary");
    using QueryFn = bool (*)(const F4SEInterface*, PluginInfo*);
    using LoadFn = bool (*)(const F4SEInterface*);
    auto query = reinterpret_cast<QueryFn>(reinterpret_cast<void*>(GetProcAddress(dll, "F4SEPlugin_Query")));
    auto load = reinterpret_cast<LoadFn>(reinterpret_cast<void*>(GetProcAddress(dll, "F4SEPlugin_Load")));
    if (!query || !load) return Fail("exports F4SEPlugin_Query / F4SEPlugin_Load missing (undecorated names required)");

    F4SEInterface f4se{ MakeExeVersion(0, 6, 23), kRuntime_1_10_163, 0, 0, &QueryInterface, &GetPluginHandle, &GetReleaseIndex };
    PluginInfo info{};
    if (!query(&f4se, &info)) return Fail("Query returned false");
    if (info.infoVersion != PluginInfo::kInfoVersion || !info.name || std::string(info.name) != "AtlasDiagnostics") return Fail("PluginInfo");
    if (!load(&f4se)) return Fail("Load returned false");
    if (g_listeners.empty()) return Fail("no messaging listener registered");

    char save[] = "AtlasHostTest.fos";
    Send(F4SEMessagingInterface::kMessage_PostLoad, nullptr, 0);
    Send(F4SEMessagingInterface::kMessage_PostPostLoad, nullptr, 0);
    Send(F4SEMessagingInterface::kMessage_InputLoaded, nullptr, 0);
    Send(F4SEMessagingInterface::kMessage_GameDataReady, reinterpret_cast<void*>(static_cast<std::uintptr_t>(false)), 1);
    Send(F4SEMessagingInterface::kMessage_GameDataReady, reinterpret_cast<void*>(static_cast<std::uintptr_t>(true)), 1);
    Send(F4SEMessagingInterface::kMessage_GameLoaded, nullptr, 0);
    Send(F4SEMessagingInterface::kMessage_PreSaveGame, save, static_cast<UInt32>(sizeof save - 1));
    FreeLibrary(dll);   // the file sink flushes on every line

    std::ifstream in(argv[2]);
    std::stringstream text;
    text << in.rdbuf();
    const std::string log = text.str();
    std::printf("%s", log.c_str());

    const char* expected[] = {
        "[ATLAS] [Runtime] Query | Runtime: 1.10.163.0",
        "[ATLAS] [Runtime] Address database loaded | File: 1.10.163.0.tsv",
        "[ATLAS] [Runtime] Signature database loaded | File: 1.10.163.0.tsv",
        "[ATLAS] [Runtime] Listening for F4SE messages",
        "[ATLAS] [Runtime] F4SE message PostLoad",
        "[ATLAS] [Runtime] F4SE message GameDataReady | Data: false",
        "[ATLAS] [Runtime] F4SE message GameDataReady | Data: true",
        "[ATLAS] [PluginIndexing] Engine read refused by the address database | Address: TESDataHandler::Singleton",
        // The probe runs against the HOST's own image here (f4se-host.exe, not Fallout4.exe): only check that it ran
        // through the real ReadProcessMemory reader without faulting. Its verdicts are meaningless for this host.
        "[ATLAS] [Runtime] Address probe image | Base: 0x",
        "| SHA-256: ",   // the host's own executable, hashed through CNG
        "[ATLAS] [Runtime] Address probe | Stage: PostPostLoad | Id: TESForm::LookupByID | Kind: function | RVA: 0x00152C90",
        "[ATLAS] [Runtime] Address probe summary | Stage: PostPostLoad",
        "[ATLAS] [Runtime] Address probe summary | Stage: GameDataReady",
        "[ATLAS] [Runtime] F4SE message PreSaveGame | Data: AtlasHostTest.fos",
    };
    for (const char* e : expected)
        if (log.find(e) == std::string::npos) { std::printf("missing: %s\n", e); return Fail("log content"); }
    if (log.find("Observed loaded files") != std::string::npos) return Fail("engine memory was read although the gate should refuse");
    std::printf("f4se-host: PASS\n");
    return 0;
}
