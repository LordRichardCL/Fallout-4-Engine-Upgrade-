#pragma once
// Atlas Diagnostics plugin core (milestone A2): PASSIVE. It installs no hooks, writes no game memory and never
// touches save files. It logs F4SE lifecycle messages and, once game data is ready, reads the engine's loaded-file
// lists and compares them with the offline load-order projection.
//
// Every engine read goes through atlas::core::AddressDatabase::Resolve(Purpose::Read), which refuses unless the
// address entry for the EXACT running version is at least 'located', AND the running executable's SHA-256 must be
// listed in <runtime>.executables.tsv: the version number alone does not identify a build. With the shipped database (everything
// 'documented') the plugin therefore logs the refusal and reads nothing; that is intended.
//
// This file is portable so the logic is unit-tested on any OS; the Windows DLL (dll_main.cpp) is a thin shell.

#include "atlas/core/address_db.hpp"
#include "atlas/core/signatures.hpp"
#include "atlas/f4se/address_probe.hpp"
#include "atlas/diagnostics/diagnostics.hpp"
#include "atlas/f4se/f4se_abi.hpp"
#include "atlas/pluginmanager/observer.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace atlas::f4se
{
    inline constexpr const char* kPluginName = "AtlasDiagnostics";
    inline constexpr UInt32 kPluginVersion = 1;
    inline constexpr const char* kDataHandlerId = "TESDataHandler::Singleton";

    struct PluginSettings
    {
        diagnostics::Config diagnostics = DefaultDiagnostics();
        std::filesystem::path addressDirectory;   ///< holds <runtime>.tsv files
        std::filesystem::path signatureDirectory; ///< holds <runtime>.tsv signature files; optional
        std::filesystem::path loadOrderFile;      ///< plugins.txt; empty = skip the comparison
        std::filesystem::path creationClubFile;   ///< Fallout4.ccc in the game folder; empty or missing = none
        std::filesystem::path dataDirectory;      ///< game Data folder, for plugin headers
        bool observeLoadedFiles = true;
        bool probeAddresses = true;               ///< collect in-game evidence for documented addresses (read-only)

        /// Runtime and PluginIndexing on; everything else off.
        [[nodiscard]] static diagnostics::Config DefaultDiagnostics();
        /// Applies an AtlasDiagnostics.ini ("[Diagnostics]" keys plus bObserveLoadedFiles=0/1, bProbeAddresses=0/1).
        void ApplyIni(const std::string& text, std::vector<std::string>& warnings);
    };

    /// What the DLL shell provides about the host process.
    struct HostServices
    {
        const pluginmanager::MemoryReader* memory = nullptr;   ///< nullptr = no engine reads at all
        std::uint64_t imageBase = 0;                            ///< base of Fallout4.exe in memory
        std::string executablePath;                             ///< logged with its hash so the run is tied to a FERS profile
        std::string executableSha256;                           ///< uppercase hex of the file on disk; empty = unavailable
    };

    [[nodiscard]] core::RuntimeVersion DecodeRuntime(UInt32 packed) noexcept;
    [[nodiscard]] const char* MessageName(UInt32 type) noexcept;

    /// Plugins Fallout 4 loads without listing them in plugins.txt, in load order. DOCUMENTED model
    /// (libloadorder / LOOT); the in-engine observation is what decides.
    [[nodiscard]] const std::vector<std::string>& ImplicitMasters();

    /// Creation Club plugins listed in Fallout4.ccc (game root), in file order. Blank lines and '#' comments are ignored.
    [[nodiscard]] std::vector<std::string> ReadCreationClubList(const std::filesystem::path& cccFile);

    /// Early loaders first, then the rest of `order`. DOCUMENTED model (libloadorder): the implicit masters and the
    /// Creation Club plugins listed in Fallout4.ccc are always active and load first, in that order, if their file
    /// exists in `dataDir`; a plugins.txt line naming one of them does not move it. The engine observation decides.
    [[nodiscard]] std::vector<research::LoadOrderEntry> WithImplicitMasters(std::vector<research::LoadOrderEntry> order,
                                                                            const std::filesystem::path& dataDir,
                                                                            const std::vector<std::string>& creationClub = {});

    class DiagnosticsPlugin
    {
    public:
        explicit DiagnosticsPlugin(std::vector<std::shared_ptr<diagnostics::Sink>> sinks);

        /// F4SEPlugin_Query: fills `info`; refuses the editor. Runtime is logged, not enforced: addresses are
        /// keyed by exact version, so an unknown runtime simply gets no engine reads.
        bool Query(const F4SEInterface* f4se, PluginInfo* info);

        /// F4SEPlugin_Load: loads the address database and registers `listener` for F4SE messages.
        bool Load(const F4SEInterface* f4se, PluginSettings settings, HostServices host, F4SEMessagingInterface::EventCallback listener);

        void OnMessage(const F4SEMessagingInterface::Message* message);

        /// Number of times the loaded-file observation actually read engine memory.
        [[nodiscard]] int Observations() const noexcept { return m_observations; }
        [[nodiscard]] diagnostics::Diagnostics& Log() noexcept { return *m_log; }

        /// Every probe result of this session, in order (tests and the summary).
        [[nodiscard]] const std::vector<ProbeResult>& ProbeResults() const noexcept { return m_probeResults; }

    private:
        void ObserveLoadedFiles(const char* trigger);
        [[nodiscard]] bool ExecutableApproved() const;
        void ProbeAddresses(const char* stage, bool gameDataReady);

        std::unique_ptr<diagnostics::Diagnostics> m_log;
        std::vector<std::shared_ptr<diagnostics::Sink>> m_sinks;
        PluginSettings m_settings;
        HostServices m_host;
        core::AddressDatabase m_addresses;
        core::SignatureDatabase m_signatures;
        std::vector<std::string> m_approvedExecutables;   ///< uppercase SHA-256s from <runtime>.executables.tsv
        std::optional<core::RuntimeVersion> m_runtime;
        PluginHandle m_handle = kPluginHandle_Invalid;
        int m_observations = 0;
        bool m_observedThisSession = false;
        bool m_probedStartup = false;
        bool m_probedGameData = false;
        std::vector<ProbeResult> m_probeResults;
    };
}
