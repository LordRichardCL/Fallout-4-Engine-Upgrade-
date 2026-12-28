// AtlasDiagnostics.dll - F4SE 0.6.23 plugin shell (Windows only). All logic lives in diagnostics_plugin.cpp.
//
// Install:  Data\F4SE\Plugins\AtlasDiagnostics.dll
//           Data\F4SE\Plugins\AtlasDiagnostics.ini              (optional)
//           Data\F4SE\Plugins\AtlasDiagnostics\addresses\*.tsv  (atlas/data/addresses)
//           Data\F4SE\Plugins\AtlasDiagnostics\signatures\*.tsv (atlas/data/signatures)
//           Data\F4SE\Plugins\AtlasDiagnostics\hooksites\*.tsv  (atlas/data/hooksites)
// Log:      Documents\My Games\Fallout4\F4SE\AtlasDiagnostics.log  (override: ATLAS_DIAGNOSTICS_LOG)
//
// By default: no hooks, no writes to game memory, no save-file access. Reads Fallout4.exe from disk once to hash it.
// Opt-in, gated, MSVC builds only:
//   bVerifyLookup=1  three engine calls of TESForm::LookupByID inside an SEH guard;
//   bTraceLookup=1   one read-only tracing hook on TESForm::LookupByID (win_trace_host.cpp; PROPOSAL_A3_LOOKUP_TRACING.md).
// No save-file access in any mode. No exception ever crosses into F4SE.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>

#include "atlas/f4se/diagnostics_plugin.hpp"
#include "atlas/f4se/win_trace_host.hpp"

#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <vector>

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

    /// SHA-256 of a file (uppercase hex), read-only through CNG. Empty on any failure.
    std::string Sha256OfFile(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in) return {};
        BCRYPT_ALG_HANDLE alg = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        std::string result;
        if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
            BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0)
        {
            std::vector<char> buffer(1 << 20);
            bool ok = true;
            while (ok && in)
            {
                in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                const auto n = static_cast<ULONG>(in.gcount());
                if (n > 0) ok = BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer.data()), n, 0) == 0;
            }
            UCHAR digest[32] = {};
            if (ok && BCryptFinishHash(hash, digest, sizeof digest, 0) == 0)
                for (UCHAR b : digest)
                {
                    char hex[3];
                    std::snprintf(hex, sizeof hex, "%02X", b);
                    result += hex;
                }
        }
        if (hash) BCryptDestroyHash(hash);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
        return result;
    }

    std::filesystem::path HostExecutable()
    {
        wchar_t path[MAX_PATH * 4] = {};
        GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
        return path;
    }

#if defined(_MSC_VER)
    using LookupFn = std::uint64_t (*)(std::uint32_t);   // TESForm* (*)(UInt32), Microsoft x64 convention

    /// One engine call inside a structured-exception guard. No C++ objects live in this frame (SEH requirement).
    bool GuardedLookup(LookupFn fn, std::uint32_t formId, std::uint64_t* out)
    {
        __try
        {
            *out = fn(formId);
            return true;
        }
        __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
        {
            return false;
        }
    }

    /// The opt-in lookup test's caller (only reached after every gate in DiagnosticsPlugin::VerifyLookup passed).
    class GuardedLookupCaller final : public f4se::FormLookupCaller
    {
    public:
        std::optional<std::uint64_t> Call(std::uint64_t address, std::uint32_t formId) const override
        {
            std::uint64_t result = 0;
            if (!GuardedLookup(reinterpret_cast<LookupFn>(static_cast<std::uintptr_t>(address)), formId, &result)) return std::nullopt;
            return result;
        }
    };
    GuardedLookupCaller g_lookupCaller;
#endif

    std::uint64_t Ticks()
    {
        LARGE_INTEGER t{};
        QueryPerformanceCounter(&t);
        return static_cast<std::uint64_t>(t.QuadPart);
    }

    std::string Clock()
    {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        char text[40];
        std::snprintf(text, sizeof text, "%02u/%02u/%04u - %02u:%02u:%02u.%03u", t.wMonth, t.wDay, t.wYear, t.wHour, t.wMinute,
                      t.wSecond, t.wMilliseconds);
        return text;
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
            // The short version for test reports: the same lines, filtered (TESTING.md).
            const auto summary = std::filesystem::path(log).replace_extension(".summary.log");
            std::filesystem::rename(summary, std::filesystem::path(log).replace_extension(".summary.previous.log"), ec);
            sinks.push_back(diagnostics::MakeFilterSink(std::shared_ptr<diagnostics::Sink>(diagnostics::MakeFileSink(summary)),
                                                        diagnostics::SummaryNeedles()));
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
        settings.signatureDirectory = pluginDir / "AtlasDiagnostics" / "signatures";
        settings.hookSiteDirectory = pluginDir / "AtlasDiagnostics" / "hooksites";
        settings.dataDirectory = pluginDir.parent_path().parent_path();   // Data
        settings.creationClubFile = settings.dataDirectory.parent_path() / "Fallout4.ccc";   // game folder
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
        const auto exe = HostExecutable();
        host.executablePath = exe.string();
        host.executableSha256 = Sha256OfFile(exe);   // ~0.2 s for Fallout4.exe; ties this log to the FERS profile
#if defined(_MSC_VER)
        host.lookup = &g_lookupCaller;   // used only if bVerifyLookup=1 and every gate passes
        host.trace = &atlas::f4se::win::LookupTraceHost();   // used only if bTraceLookup=1 and every gate passes
#endif
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        host.ticks = &Ticks;
        host.clock = &Clock;
        host.tickFrequency = static_cast<std::uint64_t>(frequency.QuadPart);
        auto& plugin = Plugin();
        const bool ok = plugin.Load(f4se, std::move(settings), host, &OnF4seMessage);
        for (const auto& w : warnings) plugin.Log().Emit(atlas::diagnostics::Channel::Runtime, "INI warning", { { "Detail", w } });
        return ok;
    }
    catch (...) { return false; }
}
