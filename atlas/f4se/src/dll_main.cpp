// AtlasDiagnostics.dll - F4SE 0.6.23 plugin shell (Windows only). All logic lives in diagnostics_plugin.cpp.
//
// Install:  Data\F4SE\Plugins\AtlasDiagnostics.dll
//           Data\F4SE\Plugins\AtlasDiagnostics.ini              (optional)
//           Data\F4SE\Plugins\AtlasDiagnostics\addresses\*.tsv  (atlas/data/addresses)
// Log:      Documents\My Games\Fallout4\F4SE\AtlasDiagnostics.log  (override: ATLAS_DIAGNOSTICS_LOG)
//
// Passive: no hooks, no writes to game memory, no save-file access. No exception ever crosses into F4SE.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#include "atlas/f4se/diagnostics_plugin.hpp"

#include <fstream>
#include <memory>
#include <sstream>

namespace
{
    using namespace atlas;

    /// ReadProcessMemory on our own process: an unmapped or protected page makes the call fail instead of faulting.
    class ProcessMemoryReader final : public pluginmanager::MemoryReader
    {
    public:
        bool Read(std::uint64_t address, void* out, std::size_t size) const override
        {
            SIZE_T read = 0;
            return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(static_cast<std::uintptr_t>(address)), out, size, &read) &&
                   read == size;
        }
    };

    std::filesystem::path ThisModuleDirectory()
    {
        HMODULE module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&ThisModuleDirectory), &module);
        wchar_t path[MAX_PATH * 4] = {};
        GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
        return std::filesystem::path(path).parent_path();
    }

    std::filesystem::path KnownFolder(REFKNOWNFOLDERID id)
    {
        PWSTR raw = nullptr;
        std::filesystem::path result;
        if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &raw))) result = raw;
        CoTaskMemFree(raw);
        return result;
    }

    std::filesystem::path LogPath()
    {
        wchar_t overridePath[MAX_PATH * 4] = {};
        const DWORD n = GetEnvironmentVariableW(L"ATLAS_DIAGNOSTICS_LOG", overridePath, static_cast<DWORD>(std::size(overridePath)));
        if (n > 0 && n < std::size(overridePath)) return overridePath;
        return KnownFolder(FOLDERID_Documents) / "My Games" / "Fallout4" / "F4SE" / "AtlasDiagnostics.log";
    }

    std::unique_ptr<f4se::DiagnosticsPlugin> g_plugin;
    ProcessMemoryReader g_memory;

    void OnF4seMessage(f4se::F4SEMessagingInterface::Message* message)
    {
        try { if (g_plugin) g_plugin->OnMessage(message); }
        catch (...) {}
    }

    f4se::DiagnosticsPlugin& Plugin()
    {
        if (!g_plugin)
        {
            const auto log = LogPath();
            std::error_code ec;
            std::filesystem::create_directories(log.parent_path(), ec);
            // One log per game session; the previous one is kept for comparison.
            std::filesystem::rename(log, std::filesystem::path(log).replace_extension(".previous.log"), ec);
            std::vector<std::shared_ptr<diagnostics::Sink>> sinks;
            sinks.push_back(std::shared_ptr<diagnostics::Sink>(diagnostics::MakeFileSink(log)));
            g_plugin = std::make_unique<f4se::DiagnosticsPlugin>(std::move(sinks));
        }
        return *g_plugin;
    }
}

extern "C" __declspec(dllexport) bool F4SEPlugin_Query(const atlas::f4se::F4SEInterface* f4se, atlas::f4se::PluginInfo* info)
{
    try { return Plugin().Query(f4se, info); }
    catch (...) { return false; }
}

extern "C" __declspec(dllexport) bool F4SEPlugin_Load(const atlas::f4se::F4SEInterface* f4se)
{
    try
    {
        const auto pluginDir = ThisModuleDirectory();   // Data\F4SE\Plugins
        atlas::f4se::PluginSettings settings;
        settings.addressDirectory = pluginDir / "AtlasDiagnostics" / "addresses";
        settings.dataDirectory = pluginDir.parent_path().parent_path();   // Data
        if (const auto local = KnownFolder(FOLDERID_LocalAppData); !local.empty())
            settings.loadOrderFile = local / "Fallout4" / "plugins.txt";

        std::vector<std::string> warnings;
        if (std::ifstream ini(pluginDir / "AtlasDiagnostics.ini"); ini)
        {
            std::stringstream text;
            text << ini.rdbuf();
            settings.ApplyIni(text.str(), warnings);
        }

        atlas::f4se::HostServices host;
        host.memory = &g_memory;
        host.imageBase = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        auto& plugin = Plugin();
        const bool ok = plugin.Load(f4se, std::move(settings), host, &OnF4seMessage);
        for (const auto& w : warnings) plugin.Log().Emit(atlas::diagnostics::Channel::Runtime, "INI warning", { { "Detail", w } });
        return ok;
    }
    catch (...) { return false; }
}
