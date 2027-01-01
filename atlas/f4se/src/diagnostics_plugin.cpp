#include "atlas/f4se/diagnostics_plugin.hpp"

#include "atlas/core/hook_gate.hpp"
#include "atlas/research/a4_plan.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iterator>
#include <sstream>

namespace atlas::f4se
{
    namespace
    {
        std::string FormatMs(double ms)
        {
            char text[32];
            std::snprintf(text, sizeof text, "%.1f", ms);
            return text;
        }
    }

    namespace
    {
        using diagnostics::Channel;

        std::string Lower(std::string s)
        {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }

        std::string Trim(std::string s)
        {
            const auto first = s.find_first_not_of(" \t\r");
            if (first == std::string::npos) return {};
            const auto last = s.find_last_not_of(" \t\r");
            return s.substr(first, last - first + 1);
        }

        std::string HexAddress(std::uint64_t v)
        {
            char buf[32];
            std::snprintf(buf, sizeof buf, "0x%016llX", static_cast<unsigned long long>(v));
            return buf;
        }

        std::string WordBytes(std::uint64_t word)
        {
            std::string out;
            char buf[4];
            for (int i = 0; i < 8; ++i)
            {
                std::snprintf(buf, sizeof buf, i ? " %02X" : "%02X", static_cast<unsigned>((word >> (8 * i)) & 0xFF));
                out += buf;
            }
            return out;
        }

        // Each startup step runs on its own: an exception (an allocation failure, a path the C++ library cannot convert)
        // is logged and skips only that step. The DLL shell's catch-all stays as the last resort, but it is silent.
        template <class F>
        void Guarded(diagnostics::Diagnostics& log, const char* step, F&& f)
        {
            try { f(); }
            catch (const std::exception& e) { log.Emit(Channel::Runtime, "Internal error; step skipped", { { "Step", step }, { "Detail", e.what() } }); }
            catch (...) { log.Emit(Channel::Runtime, "Internal error; step skipped", { { "Step", step }, { "Detail", "unknown exception" } }); }
        }

        const char* RuntimeType(UInt32 packed) noexcept
        {
            switch (packed & 0xF)   // f4se_version.h: RUNTIME_TYPE_* in the low nibble
            {
            case 0: return "Bethesda/Steam";
            case 1: return "GOG";
            case 2: return "Epic";
            case 3: return "MS Store";
            default: return "unknown";
            }
        }
    }

    diagnostics::Config PluginSettings::DefaultDiagnostics()
    {
        diagnostics::Config c;
        c.channels[static_cast<std::size_t>(Channel::Runtime)].enabled = true;
        c.channels[static_cast<std::size_t>(Channel::PluginIndexing)].enabled = true;
        return c;
    }

    void PluginSettings::ApplyIni(const std::string& text, std::vector<std::string>& warnings)
    {
        // Keys this plugin owns are removed before the rest goes to the diagnostics parser.
        std::istringstream in(text);
        std::string line, rest;
        bool anyChannel = false;
        while (std::getline(in, line))
        {
            const auto eq = line.find('=');
            const std::string key = Lower(Trim(eq == std::string::npos ? line : line.substr(0, eq)));
            if (key == "bobserveloadedfiles" && eq != std::string::npos)
            {
                observeLoadedFiles = Trim(line.substr(eq + 1)) != "0";
                continue;
            }
            if (key == "bprobeaddresses" && eq != std::string::npos)
            {
                probeAddresses = Trim(line.substr(eq + 1)) != "0";
                continue;
            }
            if (key == "bverifylookup" && eq != std::string::npos)
            {
                verifyLookup = Trim(line.substr(eq + 1)) == "1";   // opt-in: only an explicit 1 enables it
                continue;
            }
            if (key == "bcomparecode" && eq != std::string::npos)
            {
                compareCode = Trim(line.substr(eq + 1)) == "1";   // opt-in: only an explicit 1 enables it
                continue;
            }
            if (key == "scomparecode" && eq != std::string::npos)
            {
                compareTargets = ParseCodeTargets(line.substr(eq + 1), warnings);
                continue;
            }
            if (key == "ba4dryrun" && eq != std::string::npos)
            {
                a4DryRun = Trim(line.substr(eq + 1)) == "1";   // opt-in: only an explicit 1 enables it
                continue;
            }
            if (key == "ia4dryrunlimit" && eq != std::string::npos)
            {
                const auto value = Trim(line.substr(eq + 1));
                char* end = nullptr;
                const unsigned long n = value.empty() ? 0 : std::strtoul(value.c_str(), &end, 10);
                if (value.empty() || (end && *end == '\0' && (n == 0 || (n >= 2 && n <= research::kA4FullLimit))))
                    a4DryRunLimit = static_cast<std::uint32_t>(n);
                else
                    warnings.push_back("iA4DryRunLimit=" + value + " ignored: use 0 (the real limit) or 2-254");
                continue;
            }
            if (key == "btracelookup" && eq != std::string::npos)
            {
                traceLookup = Trim(line.substr(eq + 1)) == "1";   // opt-in: only an explicit 1 enables it
                continue;
            }
            if (key.size() > 1 && (key[0] == 'b' || key[0] == 'i')) anyChannel = true;
            rest += line + "\n";
        }
        if (anyChannel) diagnostics = diagnostics::Config::FromIni(rest, &warnings);
    }

    core::RuntimeVersion DecodeRuntime(UInt32 packed) noexcept
    {
        // MAKE_EXE_VERSION_EX: major<<24 | minor<<16 | build<<4 | runtimeType. The low nibble is the store type,
        // not the file version's 4th part; the executables Atlas targets carry revision 0.
        return { static_cast<std::uint16_t>((packed >> 24) & 0xFF), static_cast<std::uint16_t>((packed >> 16) & 0xFF),
                 static_cast<std::uint16_t>((packed >> 4) & 0xFFF), 0 };
    }

    const char* MessageName(UInt32 type) noexcept
    {
        constexpr const char* kNames[] = { "PostLoad", "PostPostLoad", "PreLoadGame", "PostLoadGame", "PreSaveGame",
                                           "PostSaveGame", "DeleteGame", "InputLoaded", "NewGame", "GameLoaded", "GameDataReady" };
        return type < std::size(kNames) ? kNames[type] : "Unknown";
    }

    DiagnosticsPlugin::DiagnosticsPlugin(std::vector<std::shared_ptr<diagnostics::Sink>> sinks)
        : m_log(std::make_unique<diagnostics::Diagnostics>(PluginSettings::DefaultDiagnostics())), m_sinks(std::move(sinks))
    {
        for (const auto& s : m_sinks) m_log->AddSink(s);
    }

    bool DiagnosticsPlugin::Query(const F4SEInterface* f4se, PluginInfo* info)
    {
        if (info)
        {
            info->infoVersion = PluginInfo::kInfoVersion;
            info->name = kPluginName;
            info->version = kPluginVersion;
        }
        if (!f4se) return false;
        if (f4se->isEditor)
        {
            m_log->Emit(Channel::Runtime, "Refusing to load in the Creation Kit");
            return false;
        }
        m_runtime = DecodeRuntime(f4se->runtimeVersion);
        m_log->Emit(Channel::Runtime, "Query", { { "Runtime", m_runtime->ToString() },
                                                 { "Store", RuntimeType(f4se->runtimeVersion) },
                                                 { "Generation", core::Classify(*m_runtime) == core::Generation::OldGen ? "Old Gen" : "not Old Gen" },
                                                 { "F4SE", diagnostics::Hex8(f4se->f4seVersion) } });
        return true;
    }

    bool DiagnosticsPlugin::Load(const F4SEInterface* f4se, PluginSettings settings, HostServices host, F4SEMessagingInterface::EventCallback listener)
    {
        if (!f4se || !m_runtime) return false;
        m_settings = std::move(settings);
        m_host = host;
        m_log = std::make_unique<diagnostics::Diagnostics>(m_settings.diagnostics);
        for (const auto& s : m_sinks) m_log->AddSink(s);

        const auto file = m_settings.addressDirectory / (m_runtime->ToString() + ".tsv");
        std::vector<std::string> errors;
        std::error_code ec;
        if (!std::filesystem::exists(file, ec))
            m_log->Emit(Channel::Runtime, "No address database for this runtime; engine reads disabled", { { "Expected", file.string() } });
        else if (!m_addresses.LoadFile(file, errors))
            for (const auto& e : errors) m_log->Emit(Channel::Runtime, "Address database error", { { "Detail", e } });
        else
            m_log->Emit(Channel::Runtime, "Address database loaded", { { "File", file.filename().string() },
                                                                      { "Entries", std::to_string(m_addresses.Entries().size()) } });

        // Executables the address database was located against (one SHA-256 per line, first column).
        if (std::ifstream approved(m_settings.addressDirectory / (m_runtime->ToString() + ".executables.tsv")); approved)
        {
            std::string row;
            while (std::getline(approved, row))
            {
                if (!row.empty() && row.back() == '\r') row.pop_back();
                if (row.empty() || row[0] == '#') continue;
                auto sha = row.substr(0, row.find('\t'));
                std::transform(sha.begin(), sha.end(), sha.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
                if (sha.size() == 64) m_approvedExecutables.push_back(sha);
            }
        }
        if (!m_host.executableSha256.empty())
            m_log->Emit(Channel::Runtime, "Executable", { { "Path", m_host.executablePath }, { "SHA-256", m_host.executableSha256 },
                                                         { "Approved for engine reads", ExecutableApproved() ? "yes" : "no" } });

        if (!m_settings.signatureDirectory.empty())
        {
            const auto sigFile = m_settings.signatureDirectory / (m_runtime->ToString() + ".tsv");
            std::vector<std::string> sigErrors;
            if (std::filesystem::exists(sigFile, ec))
            {
                if (m_signatures.LoadFile(sigFile, sigErrors))
                    m_log->Emit(Channel::Runtime, "Signature database loaded", { { "File", sigFile.filename().string() } });
                else
                    for (const auto& e : sigErrors) m_log->Emit(Channel::Runtime, "Signature database error", { { "Detail", e } });
            }
        }

        if (!m_settings.hookSiteDirectory.empty())
        {
            const auto siteFile = m_settings.hookSiteDirectory / (m_runtime->ToString() + ".tsv");
            std::vector<std::string> siteErrors;
            if (std::filesystem::exists(siteFile, ec))
            {
                if (m_hookSites.LoadFile(siteFile, siteErrors))
                    m_log->Emit(Channel::Runtime, "Hook site database loaded", { { "File", siteFile.filename().string() },
                                                                                { "Entries", std::to_string(m_hookSites.Entries().size()) } });
                else
                    for (const auto& e : siteErrors) m_log->Emit(Channel::Runtime, "Hook site database error", { { "Detail", e } });
            }
        }

        if (m_host.ticks) m_ticksLoad = m_host.ticks();
        m_handle = f4se->GetPluginHandle ? f4se->GetPluginHandle() : kPluginHandle_Invalid;
        auto* messaging = f4se->QueryInterface ? static_cast<F4SEMessagingInterface*>(f4se->QueryInterface(kInterface_Messaging)) : nullptr;
        if (!messaging || !messaging->RegisterListener || !listener)
        {
            m_log->Emit(Channel::Runtime, "Messaging interface unavailable; nothing to observe");
            return true;   // stay loaded: the Query/Load lines are still evidence
        }
        const bool registered = messaging->RegisterListener(m_handle, "F4SE", listener);
        m_log->Emit(Channel::Runtime, registered ? "Listening for F4SE messages" : "RegisterListener failed",
                    { { "Interface version", std::to_string(messaging->interfaceVersion) } });
        return true;
    }

    void DiagnosticsPlugin::OnMessage(const F4SEMessagingInterface::Message* message)
    {
        if (!message) return;
        std::string detail;
        switch (message->type)
        {
        case F4SEMessagingInterface::kMessage_PreLoadGame:
        case F4SEMessagingInterface::kMessage_PreSaveGame:
        case F4SEMessagingInterface::kMessage_PostSaveGame:
        case F4SEMessagingInterface::kMessage_DeleteGame:
            // data: char* save path, dataLen: its length (Hooks_SaveLoad.cpp). Logged only; saves are never touched.
            if (message->data) detail.assign(static_cast<const char*>(message->data), message->dataLen);
            break;
        case F4SEMessagingInterface::kMessage_PostLoadGame:
        case F4SEMessagingInterface::kMessage_GameDataReady:
            // The bool is carried IN the pointer value: Dispatch_Message(..., (void*)isReady, 1, ...).
            detail = message->data ? "true" : "false";
            break;
        default:
            break;
        }
        const std::string text = std::string("F4SE message ") + MessageName(message->type);
        const std::string clock = m_host.clock ? m_host.clock() : std::string();
        if (detail.empty() && clock.empty()) m_log->Emit(Channel::Runtime, text);
        else if (clock.empty()) m_log->Emit(Channel::Runtime, text, { { "Data", detail } });
        else if (detail.empty()) m_log->Emit(Channel::Runtime, text, { { "Clock", clock } });
        else m_log->Emit(Channel::Runtime, text, { { "Data", detail }, { "Clock", clock } });

        if (message->type == F4SEMessagingInterface::kMessage_PostPostLoad && !m_probedStartup)
            Guarded(*m_log, "address probe", [&] { ProbeAddresses("PostPostLoad", false); });
        if (message->type == F4SEMessagingInterface::kMessage_PostPostLoad && !m_traceAttempted)
            Guarded(*m_log, "lookup trace install", [&] { InstallLookupTrace(); });
        if (message->type == F4SEMessagingInterface::kMessage_PostPostLoad && !m_codeCompared)
            Guarded(*m_log, "code comparison", [&] { CompareCode(); });
        if (message->type == F4SEMessagingInterface::kMessage_PostPostLoad && !m_a4DryRunDone)
            Guarded(*m_log, "A4 dry run", [&] { RunA4DryRun(); });

        // Startup timing: the data load does the same work every start (RL-0017: 23.8 M lookups, within 0.01 %), so
        // comparing it with the trace on and off measures the hook's overhead without depending on a save.
        if (m_host.ticks && !m_startupTimed)
        {
            if (message->type == F4SEMessagingInterface::kMessage_PostPostLoad && !m_ticksPostPostLoad) m_ticksPostPostLoad = m_host.ticks();
            if (message->type == F4SEMessagingInterface::kMessage_GameDataReady && message->data && !m_ticksDataReady) m_ticksDataReady = m_host.ticks();
            if (message->type == F4SEMessagingInterface::kMessage_GameLoaded && m_ticksPostPostLoad && m_ticksDataReady)
            {
                m_startupTimed = true;
                const auto now = m_host.ticks();
                m_log->Emit(Channel::Runtime, "Startup timing", { { "Plugin load to PostPostLoad ms", std::to_string(Milliseconds(m_ticksLoad, m_ticksPostPostLoad)) },
                                                                 { "PostPostLoad to GameDataReady ms", std::to_string(Milliseconds(m_ticksPostPostLoad, m_ticksDataReady)) },
                                                                 { "GameDataReady to GameLoaded ms", std::to_string(Milliseconds(m_ticksDataReady, now)) },
                                                                 { "Lookup trace", m_traceInstalled ? "on" : "off" } });
            }
        }

        // Save-load timing (logged with the trace on or off, for the overhead comparison).
        if (message->type == F4SEMessagingInterface::kMessage_PreLoadGame && m_host.ticks)
        {
            m_loadStart = m_host.ticks();
            if (m_traceInstalled && m_host.trace) m_loadTotals = m_host.trace->Recorder().Totals();
        }
        if (message->type == F4SEMessagingInterface::kMessage_PostLoadGame && m_loadStart && m_host.ticks && m_host.tickFrequency)
        {
            const auto ms = Milliseconds(m_loadStart, m_host.ticks());
            m_log->Emit(Channel::Runtime, "Save load time", { { "Milliseconds", std::to_string(ms) },
                                                             { "Lookup trace", m_traceInstalled ? "on" : "off" } });
            // RL-0018: how much of the save load the lookup and the trace's recording account for, measured.
            if (m_traceInstalled && m_host.trace && m_loadTotals)
            {
                const auto now = m_host.trace->Recorder().Totals();
                const auto lookupMs = CyclesToMs(now.lookupTicks - m_loadTotals->lookupTicks);
                const auto recordMs = CyclesToMs(now.recordTicks - m_loadTotals->recordTicks);
                const auto calls = now.calls - m_loadTotals->calls;
                char share[32] = "-";
                if (recordMs && ms) std::snprintf(share, sizeof share, "%.2f", *recordMs * 100.0 / static_cast<double>(ms));
                m_log->Emit(Channel::Runtime, "Lookup trace save-load cost",
                            { { "Lookups", std::to_string(calls) },
                              { "In the lookup ms (summed over threads)", lookupMs ? FormatMs(*lookupMs) : "uncalibrated" },
                              { "Recording ms (summed over threads)", recordMs ? FormatMs(*recordMs) : "uncalibrated" },
                              { "Recording as % of save load", share },
                              { "Save load ms", std::to_string(ms) } });
            }
            m_loadTotals.reset();
            m_loadStart = 0;
        }
        if (message->type == F4SEMessagingInterface::kMessage_GameLoaded) ReportLookupTrace("GameLoaded");
        if (message->type == F4SEMessagingInterface::kMessage_PostLoadGame) ReportLookupTrace("PostLoadGame");
        if (message->type == F4SEMessagingInterface::kMessage_PreSaveGame) ReportLookupTrace("PreSaveGame");

        if (message->type == F4SEMessagingInterface::kMessage_GameDataReady)
        {
            if (message->data && !m_probedGameData)
            {
                Guarded(*m_log, "address probe", [&] {
                    if (!m_probedStartup) ProbeAddresses("GameDataReady (startup checks)", false);
                    ProbeAddresses("GameDataReady", true);
                });
            }
            if (message->data) Guarded(*m_log, "loaded-file observation", [&] { ObserveLoadedFiles("GameDataReady"); });
            if (message->data && !m_lookupTested) Guarded(*m_log, "lookup test", [&] { VerifyLookup(); });
            else m_observedThisSession = false;   // data is being (re)loaded
        }
        else if (message->type == F4SEMessagingInterface::kMessage_GameLoaded && !m_observedThisSession)
            Guarded(*m_log, "loaded-file observation", [&] { ObserveLoadedFiles("GameLoaded"); });
    }

    void DiagnosticsPlugin::ProbeAddresses(const char* stage, bool gameDataReady)
    {
        (gameDataReady ? m_probedGameData : m_probedStartup) = true;
        if (!m_settings.probeAddresses || !m_runtime) return;
        if (!m_host.memory || m_host.imageBase == 0)
        {
            m_log->Emit(Channel::Runtime, "Address probe skipped: no memory reader");
            return;
        }

        const auto image = ReadImage(*m_host.memory, m_host.imageBase);
        if (!gameDataReady)
        {
            if (image.valid)
                m_log->Emit(Channel::Runtime, "Address probe image", { { "Base", HexAddress(m_host.imageBase) },
                                                                      { "TimeDateStamp", diagnostics::Hex8(image.timeDateStamp) },
                                                                      { "SizeOfImage", diagnostics::Hex8(image.sizeOfImage) },
                                                                      { "Sections", std::to_string(image.sections.size()) },
                                                                      { "Exception entries", std::to_string(image.RuntimeFunctionCount()) },
                                                                      { "SteamStub .bind", image.HasSection(".bind") ? "present" : "absent" } });
            else
                m_log->Emit(Channel::Runtime, "Address probe image unusable", { { "Detail", image.problem } });
        }

        int counts[3] = {};
        for (const auto& entry : m_addresses.Entries())
        {
            if (entry.runtime != *m_runtime || entry.status == core::AddressStatus::Rejected) continue;
            // The gate is still the only way to an address, even for evidence collection.
            const auto resolved = m_addresses.Resolve(*m_runtime, entry.id, core::Purpose::Probe);
            if (!resolved.rva) continue;
            ProbeResult r;
            if (entry.kind == "function")
            {
                if (gameDataReady) continue;   // code does not change; probed once at startup
                r = ProbeFunction(*m_host.memory, m_host.imageBase, image, entry);
                // A recorded signature must still match: a mismatch means a different build or code already patched.
                if (const auto* sig = m_signatures.Find(*m_runtime, entry.id))
                {
                    std::vector<std::uint8_t> bytes(sig->pattern.Size());
                    const bool readable = m_host.memory->Read(m_host.imageBase + entry.rva, bytes.data(), bytes.size());
                    const auto check = readable ? m_signatures.Check(*m_runtime, entry.id, entry.rva, bytes) : core::SignatureCheck::TooFewBytes;
                    r.facts.emplace_back("Signature", core::ToString(check));
                    if (check != core::SignatureCheck::Match && r.verdict == ProbeVerdict::Consistent)
                    {
                        r.verdict = ProbeVerdict::Inconsistent;
                        r.reason = std::string("the recorded signature does not match (") + core::ToString(check) +
                                   "): a different build, or code already patched by another mod";
                    }
                }
            }
            else if (entry.kind == "global")
                r = ProbeGlobal(*m_host.memory, m_host.imageBase, image, entry, gameDataReady, entry.id == kDataHandlerId);
            else
                continue;   // no probe defined for this kind

            ++counts[static_cast<int>(r.verdict)];
            m_log->Emit(Channel::Runtime, "Address probe", { { "Stage", stage }, { "Id", r.id }, { "Kind", r.kind },
                                                            { "RVA", diagnostics::Hex8(static_cast<std::uint32_t>(r.rva)) },
                                                            { "Status", core::ToString(entry.status) },
                                                            { "Verdict", ToString(r.verdict) }, { "Reason", r.reason } });
            for (const auto& [name, value] : r.facts)
                m_log->Emit(Channel::Runtime, "Address probe detail", { { "Id", r.id }, { name, value } });
            m_probeResults.push_back(std::move(r));
        }
        // Controls: rejected function addresses, probed the same way. A probe that can say INCONSISTENT for addresses
        // already shown to be wrong is more convincing when it says consistent. Logged only; rejected entries stay
        // unresolvable through the database for every purpose.
        if (!gameDataReady)
            for (const auto& entry : m_addresses.Entries())
            {
                if (entry.runtime != *m_runtime || entry.status != core::AddressStatus::Rejected || entry.kind != "function") continue;
                const auto c = ProbeFunction(*m_host.memory, m_host.imageBase, image, entry, 16);
                m_log->Emit(Channel::Runtime, "Address probe control (rejected address)",
                            { { "Id", c.id }, { "RVA", diagnostics::Hex8(static_cast<std::uint32_t>(c.rva)) },
                              { "Verdict", ToString(c.verdict) }, { "Reason", c.reason } });
            }

        m_log->Emit(Channel::Runtime, "Address probe summary", { { "Stage", stage },
                                                                { "Consistent", std::to_string(counts[0]) },
                                                                { "Inconsistent", std::to_string(counts[1]) },
                                                                { "Inconclusive", std::to_string(counts[2]) },
                                                                { "Note", "evidence for review only; nothing was promoted, called, hooked or written" } });
    }

    void DiagnosticsPlugin::VerifyLookup()
    {
        m_lookupTested = true;
        if (!m_settings.verifyLookup || !m_runtime) return;
        auto refuse = [&](const std::string& why) { m_log->Emit(Channel::Runtime, "Lookup test refused", { { "Reason", why } }); };

        // Gates (PROPOSAL_LOOKUP_VERIFICATION.md section 2): every one must pass before any engine code runs.
        if (!m_host.lookup) return refuse("this build has no guarded caller");
        if (m_traceInstalled) return refuse("the lookup trace hook is installed (bTraceLookup=1); run the test with bTraceLookup=0");
        if (!m_host.memory || m_host.imageBase == 0) return refuse("no memory reader");
        const auto resolved = m_addresses.Resolve(*m_runtime, kLookupId, core::Purpose::Call);
        if (!resolved.rva) return refuse(resolved.refusal);
        if (!ExecutableApproved()) return refuse("the running executable is not one the address database was located against");
        const auto* sig = m_signatures.Find(*m_runtime, kLookupId);
        if (!sig) return refuse("no signature recorded for " + std::string(kLookupId));
        std::vector<std::uint8_t> bytes(sig->pattern.Size());
        if (!m_host.memory->Read(m_host.imageBase + *resolved.rva, bytes.data(), bytes.size()))
            return refuse("bytes at the address are unreadable");
        if (const auto check = m_signatures.Check(*m_runtime, kLookupId, *resolved.rva, bytes); check != core::SignatureCheck::Match)
            return refuse(std::string("signature check: ") + core::ToString(check) + " (another build, or code patched by another mod)");

        // Arguments: two forms expected to exist, and one expected to be absent (a full index past the last loaded one).
        std::vector<std::pair<std::uint32_t, bool>> calls{ { 0x00000007u, true }, { 0x00000014u, true } };
        if (m_observedFullCount && *m_observedFullCount < 0xFE)
            calls.emplace_back((*m_observedFullCount << 24) | 0x000001u, false);
        else
            m_log->Emit(Channel::Runtime, "Lookup test: absent-form call skipped", { { "Reason", "no complete loaded-file observation, or no unused full index" } });

        const std::uint64_t address = m_host.imageBase + *resolved.rva;
        int passed = 0;
        for (const auto& [formId, expectPresent] : calls)
        {
            m_log->Emit(Channel::Runtime, "Lookup test: about to call", { { "Function", kLookupId }, { "FormID", diagnostics::Hex8(formId) } });
            LookupCallResult r;
            r.formId = formId;
            r.expectPresent = expectPresent;
            const auto result = m_host.lookup->Call(address, formId);
            if (!result)
            {
                r.faulted = true;
                r.detail = "the call faulted (contained); the test stops";
            }
            else
            {
                r.pointer = *result;
                if (r.pointer == 0)
                {
                    r.pass = !expectPresent;
                    r.detail = expectPresent ? "returned null for a form expected to exist" : "returned null, as expected for an absent form";
                }
                else
                {
                    std::uint32_t id = 0;
                    std::uint8_t type = 0;
                    if (m_host.memory->Read(r.pointer + kFormIdOffset, &id, sizeof id)) r.formIdReadBack = id;
                    if (m_host.memory->Read(r.pointer + kFormTypeOffset, &type, sizeof type)) r.formType = type;
                    if (!expectPresent) r.detail = "returned an object for a form expected to be absent";
                    else if (!r.formIdReadBack) r.detail = "returned pointer is unreadable";
                    else if (*r.formIdReadBack != formId) r.detail = "formID read back at +0x14 differs from the argument";
                    else { r.pass = true; r.detail = "returned an object whose formID at +0x14 equals the argument"; }
                }
            }
            if (r.pass) ++passed;
            m_log->Emit(Channel::Runtime, "Lookup test: result", { { "FormID", diagnostics::Hex8(formId) },
                                                                  { "Expected", expectPresent ? "present" : "absent" },
                                                                  { "Pointer", HexAddress(r.pointer) },
                                                                  { "formID read back", r.formIdReadBack ? diagnostics::Hex8(*r.formIdReadBack) : "-" },
                                                                  { "formType", r.formType ? diagnostics::Hex2(*r.formType) : "-" },
                                                                  { "Result", r.pass ? "pass" : "FAIL" }, { "Detail", r.detail } });
            const bool faulted = r.faulted;
            m_lookupResults.push_back(std::move(r));
            if (faulted) break;
        }
        m_log->Emit(Channel::Runtime, "Lookup test summary", { { "Calls", std::to_string(m_lookupResults.size()) },
                                                              { "Passed", std::to_string(passed) },
                                                              { "Note", "evidence for review; nothing was promoted, hooked or written" } });
    }

    bool DiagnosticsPlugin::ExecutableApproved() const
    {
        std::string sha = m_host.executableSha256;
        std::transform(sha.begin(), sha.end(), sha.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        return !sha.empty() && std::find(m_approvedExecutables.begin(), m_approvedExecutables.end(), sha) != m_approvedExecutables.end();
    }

    void DiagnosticsPlugin::ObserveLoadedFiles(const char* trigger)
    {
        m_observedThisSession = true;
        if (!m_settings.observeLoadedFiles || !m_log->IsEnabled(Channel::PluginIndexing)) return;
        if (!m_host.memory || m_host.imageBase == 0)
        {
            m_log->Emit(Channel::PluginIndexing, "No memory reader; loaded files not observed");
            return;
        }
        if (!ExecutableApproved())
        {
            m_log->Emit(Channel::PluginIndexing, "Engine read refused by the address database",
                        { { "Address", kDataHandlerId },
                          { "Reason", "the running executable (SHA-256 " + (m_host.executableSha256.empty() ? std::string("unknown") : m_host.executableSha256) +
                                      ") is not one the address database was located against (" + m_runtime->ToString() + ".executables.tsv)" } });
            return;
        }
        const auto resolved = m_addresses.Resolve(*m_runtime, kDataHandlerId, core::Purpose::Read);
        if (!resolved.rva)
        {
            m_log->Emit(Channel::PluginIndexing, "Engine read refused by the address database",
                        { { "Address", kDataHandlerId }, { "Reason", resolved.refusal } });
            return;
        }

        std::uint64_t dataHandler = 0;
        if (!m_host.memory->Read(m_host.imageBase + *resolved.rva, &dataHandler, sizeof dataHandler))
        {
            m_log->Emit(Channel::PluginIndexing, "Singleton pointer unreadable", { { "Address", kDataHandlerId } });
            return;
        }
        ++m_observations;
        const auto observed = pluginmanager::ReadLoadedFiles(*m_host.memory, dataHandler);
        if (observed.Complete())
        {
            m_observedFullCount = static_cast<std::uint32_t>(observed.full.size());
            m_observedLightCount = static_cast<std::uint32_t>(observed.light.size());
            m_fullNames.assign(observed.full.size(), std::string());
            for (const auto& f : observed.full)
                if (f.compileIndex < m_fullNames.size()) m_fullNames[f.compileIndex] = f.name;
        }
        m_log->Emit(Channel::PluginIndexing, "Observed loaded files", { { "Trigger", trigger },
                                                                       { "Full", std::to_string(observed.full.size()) },
                                                                       { "Light", std::to_string(observed.light.size()) },
                                                                       { "Problems", std::to_string(observed.problems.size()) } });
        for (const auto& f : observed.full)
            m_log->Emit(Channel::PluginIndexing, "Plugin: " + f.name, { { "Assigned index", diagnostics::Hex2(f.compileIndex) },
                                                                       { "Flags", diagnostics::Hex8(f.recordFlags) } });
        for (const auto& f : observed.light)
            m_log->Emit(Channel::PluginIndexing, "Plugin: " + f.name, { { "Assigned index", pluginmanager::SlotText(true, f.smallFileCompileIndex) },
                                                                       { "Flags", diagnostics::Hex8(f.recordFlags) } });
        for (const auto& p : observed.problems)
            m_log->Emit(Channel::PluginIndexing, "Observation problem", { { "Detail", p } });

        // RL-0027: the engine hands out slots without a count check, so files past the limit silently share form IDs.
        const auto limits = pluginmanager::CheckLimits(observed);
        m_log->Emit(Channel::PluginIndexing, "Plugin limits", {
            { "Full", std::to_string(limits.fullCount) + " of " + std::to_string(pluginmanager::kMaxFullPlugins) },
            { "Light", std::to_string(limits.lightCount) + " of " + std::to_string(pluginmanager::kMaxLightPlugins) } });
        if (limits.fullOver)
            m_log->Emit(Channel::PluginIndexing, "WARNING: over the full-plugin limit", {
                { "Loaded", std::to_string(limits.fullCount) }, { "Limit", std::to_string(pluginmanager::kMaxFullPlugins) },
                { "Effect", "the game does not stop this; the plugins below share form IDs with others, so their records "
                            "and saves are corrupted. Disable or merge plugins, or convert some to light (ESL)" } });
        if (limits.lightOver)
            m_log->Emit(Channel::PluginIndexing, "WARNING: over the light-plugin limit", {
                { "Loaded", std::to_string(limits.lightCount) }, { "Limit", std::to_string(pluginmanager::kMaxLightPlugins) },
                { "Effect", "the game does not stop this; the plugins below share form IDs with others" } });
        for (const auto& f : limits.overLimit)
            m_log->Emit(Channel::PluginIndexing, "Over limit: " + f.name, {
                { "Position", std::to_string(f.position) }, { "Form ID slot", f.slot }, { "Collides with", f.collidesWith } });
        for (const auto& f : limits.previsIndex)
            m_log->Emit(Channel::PluginIndexing, "WARNING: full plugin at index FD: " + f.name, {
                { "Position", std::to_string(f.position) }, { "Form ID slot", f.slot }, { "Effect", pluginmanager::kPrevisIndexEffect } });

        // Gate G1 evidence (RL-0043): F4SE writes its co-save plugin list in the order of TESDataHandler's file list,
        // and under A4 the last entry with the slot's index wins. Read the list (read-only, bounded) and compare.
        const auto listed = pluginmanager::ReadFileList(*m_host.memory, dataHandler);
        for (const auto& p : listed.problems) m_log->Emit(Channel::PluginIndexing, "File list problem", { { "Detail", p } });
        if (!observed.Complete())
            m_log->Emit(Channel::PluginIndexing, "File list (G1) not compared", { { "Reason", "the plugin arrays were not read completely" } });
        else if (listed.problems.empty())
        {
            const auto report = pluginmanager::CompareFileList(listed, observed);
            std::string values;
            for (const auto& [value, count] : report.fullSmallIndexValues)
            {
                if (!values.empty()) values += ", ";
                char b[16];
                std::snprintf(b, sizeof b, "0x%03X", value);
                values += std::string(b) + " x" + std::to_string(count);
            }
            m_log->Emit(Channel::PluginIndexing, "File list (G1)", {
                { "Listed", std::to_string(report.listed) }, { "Active", std::to_string(report.active) },
                { "Active full", std::to_string(report.activeFull) }, { "Active light", std::to_string(report.activeLight) },
                { "Active medium", std::to_string(report.activeMedium) },
                { "Full order = files array", report.fullOrderMatches ? "yes" : "NO" },
                { "Light order = smallFiles array", report.lightOrderMatches ? "yes" : "NO" },
                { "All full before light", report.fullBeforeLight ? "yes" : "no" },
                { "+0x372 on full files", values.empty() ? "-" : values },
                { "Note", "the order F4SE 0.6.23 saves its co-save plugin list in; read-only" } });
            for (const auto& d : report.differences) m_log->Emit(Channel::PluginIndexing, "File list order difference", { { "Detail", d } });
        }

        if (m_settings.loadOrderFile.empty()) return;
        std::ifstream in(m_settings.loadOrderFile);
        if (!in)
        {
            m_log->Emit(Channel::PluginIndexing, "Load order file unreadable; comparison skipped", { { "File", m_settings.loadOrderFile.string() } });
            return;
        }
        std::vector<std::string> creationClub;
        if (!m_settings.creationClubFile.empty())
        {
            std::error_code ec;
            if (std::filesystem::exists(m_settings.creationClubFile, ec)) creationClub = research::ReadCreationClubList(m_settings.creationClubFile);
            m_log->Emit(Channel::PluginIndexing, "Creation Club list", { { "File", m_settings.creationClubFile.string() },
                                                                       { "Entries", std::to_string(creationClub.size()) } });
        }
        const auto order = research::WithImplicitMasters(research::ParseLoadOrder(in, true), m_settings.dataDirectory, creationClub);
        const auto projection = research::ProjectLoadOrder(order, m_settings.dataDirectory);
        if (projection.mediumModInstalled)
        {
            // The mod keeps medium plugins out of the engine's own lists, so they show as "only predicted" below.
            m_log->Emit(Channel::PluginIndexing, "Medium plugins (MediumMasters.dll installed, RL-0050)", {
                { "Medium", std::to_string(projection.mediumPlugins) }, { "Full", std::to_string(projection.fullPlugins) },
                { "Full limit", projection.mediumPlugins ? "253 (the medium plugins use index FD)" : "254" } });
            for (const auto& p : projection.plugins)
                if (p.medium) m_log->Emit(Channel::PluginIndexing, "Medium plugin: " + p.name, { { "Form IDs", p.notes.back() } });
        }
        const auto comparison = pluginmanager::Compare(projection, observed);
        for (const auto& line : comparison.lines)
            if (!line.match)
                m_log->Emit(Channel::PluginIndexing, "Prediction mismatch: " + line.name, { { "Predicted", line.predicted }, { "Observed", line.observed } });
        m_log->Emit(Channel::PluginIndexing, "Prediction vs engine", { { "Matches", std::to_string(comparison.matches) },
                                                                      { "Mismatches", std::to_string(comparison.mismatches) },
                                                                      { "Only predicted", std::to_string(comparison.onlyPredicted) },
                                                                      { "Only observed", std::to_string(comparison.onlyObserved) } });
    }

    void DiagnosticsPlugin::InstallLookupTrace()
    {
        m_traceAttempted = true;
        if (!m_settings.traceLookup || !m_runtime) return;
        auto refuse = [&](const std::string& why) { m_log->Emit(Channel::Runtime, "Lookup trace refused", { { "Reason", why } }); };

        // Gates (PROPOSAL_A3_LOOKUP_TRACING.md section 3.1), in order. Nothing is written until every one has passed.
        if (!m_host.trace) return refuse("this build has no hook installer");
        if (!m_host.memory || m_host.imageBase == 0) return refuse("no memory reader");
        if (!ExecutableApproved()) return refuse("the running executable is not one the address database was located against");
        const auto resolved = m_addresses.Resolve(*m_runtime, kLookupId, core::Purpose::Hook);
        if (!resolved.rva) return refuse(resolved.refusal);
        const auto* sig = m_signatures.Find(*m_runtime, kLookupId);
        if (!sig) return refuse("no signature recorded for " + std::string(kLookupId));
        const std::uint64_t entry = m_host.imageBase + *resolved.rva;
        std::vector<std::uint8_t> bytes(std::max<std::size_t>(sig->pattern.Size(), 8));
        if (!m_host.memory->Read(entry, bytes.data(), bytes.size())) return refuse("bytes at the entry are unreadable");
        const auto gate = core::EvaluateHook(m_addresses, m_signatures, *m_runtime, kLookupId, bytes);
        if (!gate.allowed) return refuse("hook gate: " + gate.reason + " (another build, still-encrypted code, or another mod's hook)");
        const auto* site = m_hookSites.Find(*m_runtime, kLookupId);
        if (!site) return refuse("no reviewed hook site for " + std::string(kLookupId) + " on this runtime");
        if (site->rva != *resolved.rva) return refuse("the hook site RVA differs from the address database");

        auto& host = *m_host.trace;
        const auto stub = host.AllocateNear(entry, core::kStubSize);
        if (!stub) return refuse("no memory for the trampoline within rel32 range of the entry");
        const auto plan = core::PlanEntryHook(*site, sig->pattern, entry, bytes, stub, host.DetourAddress());
        if (!plan.ok) return refuse("patch plan: " + plan.refusal);
        if (!host.WriteStub(stub, plan.stubBytes)) return refuse("the trampoline could not be written");

        const auto image = ReadImage(*m_host.memory, m_host.imageBase);
        if (image.valid) m_imageSize = image.sizeOfImage;
        host.Recorder().SetMainThread(host.CurrentThreadId());
        host.SetTrampoline(plan.trampoline);   // before the entry jump exists, so the detour can always reach the original
        if (!host.PatchWord(entry, plan.originalWord, plan.patchedWord))
            return refuse("the entry changed or could not be made writable; nothing was written");

        m_traceInstalled = true;
        if (m_host.ticks) m_ticksAtInstall = m_host.ticks();
        m_cyclesAtInstall = host.Cycles();   // after the tick reading, as CyclesToMs reads them
        m_traceEntry = entry;
        m_traceRva = *resolved.rva;
        m_tracePatchedWord = plan.patchedWord;
        std::uint64_t readBack = 0;
        const bool readOk = m_host.memory->Read(entry, &readBack, sizeof readBack);
        m_log->Emit(Channel::Runtime, "Lookup trace installed", { { "Function", kLookupId },
                                                                 { "RVA", diagnostics::Hex8(static_cast<std::uint32_t>(*resolved.rva)) },
                                                                 { "Trampoline", HexAddress(plan.trampoline) },
                                                                 { "Original bytes", WordBytes(plan.originalWord) },
                                                                 { "Patched bytes", readOk ? WordBytes(readBack) : "unreadable" },
                                                                 { "Read-back", readOk && readBack == plan.patchedWord ? "match" : "MISMATCH" },
                                                                 { "Install thread", std::to_string(host.Recorder().MainThread()) },
                                                                 { "Note", "arguments and results pass through unchanged; set bTraceLookup=0 and restart to remove" } });
    }

    void DiagnosticsPlugin::ReportLookupTrace(const char* trigger)
    {
        if (!m_traceInstalled || !m_host.trace) return;
        auto& host = *m_host.trace;
        const auto snap = host.Recorder().Take();
        std::uint64_t word = 0;
        const bool intact = m_host.memory && m_host.memory->Read(m_traceEntry, &word, sizeof word) && word == m_tracePatchedWord;
        const auto n = [](std::uint64_t v) { return std::to_string(v); };

        // "Install thread" = the thread that ran PostPostLoad. RL-0017: it is NOT the thread that loads game data, so the
        // name "main thread" is not used; the reporting thread's ID is logged so the two can be told apart.
        m_log->Emit(Channel::Runtime, "Lookup trace summary", { { "Trigger", trigger }, { "Calls", n(snap.Calls()) },
                                                               { "Install thread", n(snap.mainThread) }, { "Other threads", n(snap.otherThreads) },
                                                               { "Distinct callers", n(snap.callers.size()) },
                                                               { "Caller overflow", n(snap.callerOverflow) },
                                                               { "Entry intact", intact ? "yes" : "NO: overwritten since install; later counts are incomplete" },
                                                               { "Reporting thread", std::to_string(host.CurrentThreadId()) +
                                                                                         (host.CurrentThreadId() == host.Recorder().MainThread() ? " (install thread)" : " (another thread)") } });
        {
            // RL-0018: the measured time inside the original lookup and inside the recording, from the detour's own
            // time stamps. Summed over threads, so it can exceed wall-clock time when threads overlap.
            const auto lookupMs = CyclesToMs(snap.LookupTicks());
            const auto recordMs = CyclesToMs(snap.RecordTicks());
            const auto timed = snap.TimedCalls();
            std::string perCall = "-";
            if (recordMs && timed) perCall = n(static_cast<std::uint64_t>(*recordMs * 1e6 / static_cast<double>(timed) + 0.5));
            std::string clock = "uncalibrated";
            if (const auto oneSecond = CyclesToMs(1'000'000'000))
                if (*oneSecond > 0) clock = n(static_cast<std::uint64_t>(1e9 / *oneSecond / 1000.0 + 0.5));   // cycles per ms / 1000 = MHz
            m_log->Emit(Channel::Runtime, "Lookup trace cost", { { "In the lookup ms (summed over threads)", lookupMs ? FormatMs(*lookupMs) : n(snap.LookupTicks()) + " cycles" },
                                                                { "Recording ms (summed over threads)", recordMs ? FormatMs(*recordMs) : n(snap.RecordTicks()) + " cycles" },
                                                                { "Recording per lookup ns", perCall },
                                                                { "Timed calls", n(timed) }, { "Clock MHz", clock } });
        }
        m_log->Emit(Channel::Runtime, "Lookup trace space", { { "Space", "full (00-FD)" }, { "Calls", n(snap.FullCalls()) }, { "Null", n(snap.FullNull()) } });
        if (m_observedFullCount)
            m_log->Emit(Channel::Runtime, "Lookup trace space", { { "Space", "full, index >= loaded count " + diagnostics::Hex2(*m_observedFullCount) },
                                                                 { "Calls", n(snap.AboveLoaded(*m_observedFullCount, false)) },
                                                                 { "Null", n(snap.AboveLoaded(*m_observedFullCount, true)) } });
        if (m_observedFullCount)
            // Which form IDs above the loaded count are looked up, and from where (RL-0017: 1,005 such lookups, all null).
            for (std::size_t i = *m_observedFullCount; i < kTraceFullIndices; ++i)
            {
                if (snap.full[i] == 0) continue;
                const auto& sample = snap.nullSamples[i];
                std::string callers;
                for (const auto& c : sample.callers)
                    if (c.returnAddress) callers += (callers.empty() ? "" : ", ") + CallerText(c.returnAddress) + " (" + n(c.calls) + ")";
                if (sample.otherCallers) callers += (callers.empty() ? "" : ", ") + std::string("others (") + n(sample.otherCallers) + ")";
                m_log->Emit(Channel::Runtime, "Lookup trace out-of-range index", { { "Index", diagnostics::Hex2(static_cast<std::uint32_t>(i)) },
                                                                                  { "Calls", n(snap.full[i]) }, { "Null", n(snap.fullNull[i]) },
                                                                                  { "First", sample.firstId ? diagnostics::Hex8(sample.firstId) + " from " + CallerText(sample.firstCaller) : "-" },
                                                                                  { "Latest", sample.lastId ? diagnostics::Hex8(sample.lastId) + " from " + CallerText(sample.lastCaller) : "-" },
                                                                                  { "Null callers", callers.empty() ? "-" : callers } });
                if (!sample.ids.empty())
                {
                    std::string ids;
                    for (const auto id : sample.ids) ids += (ids.empty() ? "" : " ") + diagnostics::Hex8(id);
                    m_log->Emit(Channel::Runtime, "Lookup trace out-of-range IDs", { { "Index", diagnostics::Hex2(static_cast<std::uint32_t>(i)) },
                                                                                    { "First null IDs", ids } });
                }
            }
        if (m_observedFullCount)
        {
            // RL-0019 next step: the code of each caller that looks up IDs above the loaded count, logged once, so it
            // can be disassembled offline (the exe is encrypted on disk, RL-0011; this is the decrypted in-memory code).
            std::vector<std::pair<std::uint64_t, std::uint64_t>> outOfRange;   // return address, null calls
            for (std::size_t i = *m_observedFullCount; i < kTraceFullIndices; ++i)
                for (const auto& c : snap.nullSamples[i].callers)
                {
                    if (!c.returnAddress) continue;
                    auto it = std::find_if(outOfRange.begin(), outOfRange.end(), [&](const auto& p) { return p.first == c.returnAddress; });
                    if (it == outOfRange.end()) outOfRange.emplace_back(c.returnAddress, c.calls);
                    else it->second += c.calls;
                }
            for (const auto& [ra, calls] : outOfRange) DumpOutOfRangeCaller(ra, calls);
        }
        m_log->Emit(Channel::Runtime, "Lookup trace space", { { "Space", "light (FE)" }, { "Calls", n(snap.LightCalls()) }, { "Null", n(snap.LightNull()) } });
        if (m_observedLightCount && *m_observedLightCount <= kTraceLightIndices)
        {
            // Light IDs whose 12-bit light index no loaded light plugin has (bottleneck B7), from the existing counters.
            std::uint64_t calls = 0, nulls = 0, indices = 0;
            for (std::size_t i = *m_observedLightCount; i < kTraceLightIndices; ++i)
                if (snap.light[i]) { calls += snap.light[i]; nulls += snap.lightNull[i]; ++indices; }
            char count[16];
            std::snprintf(count, sizeof count, "FE:%03X", *m_observedLightCount);
            m_log->Emit(Channel::Runtime, "Lookup trace space", { { "Space", std::string("light, index >= loaded count ") + count },
                                                                 { "Calls", n(calls) }, { "Null", n(nulls) }, { "Indices", n(indices) } });
            std::vector<std::size_t> busiest;
            for (std::size_t i = *m_observedLightCount; i < kTraceLightIndices; ++i)
                if (snap.light[i]) busiest.push_back(i);
            std::stable_sort(busiest.begin(), busiest.end(), [&](std::size_t a, std::size_t b) { return snap.light[a] > snap.light[b]; });
            for (std::size_t k = 0; k < 10 && k < busiest.size(); ++k)
            {
                char slot[16];
                std::snprintf(slot, sizeof slot, "FE:%03X", static_cast<unsigned>(busiest[k]));
                m_log->Emit(Channel::Runtime, "Lookup trace out-of-range light index", { { "Index", slot }, { "Calls", n(snap.light[busiest[k]]) },
                                                                                        { "Null", n(snap.lightNull[busiest[k]]) } });
            }
        }
        m_log->Emit(Channel::Runtime, "Lookup trace space", { { "Space", "runtime-created (FF)" }, { "Calls", n(snap.runtime) }, { "Null", n(snap.runtimeNull) } });

        m_log->Emit(Channel::Runtime, "Lookup trace threads", { { "Distinct", n(snap.threads.size()) }, { "Overflow", n(snap.threadOverflow) } });
        for (std::size_t k = 0; k < 16 && k < snap.threads.size(); ++k)
        {
            const auto& t = snap.threads[k];
            const char* role = t.id == host.Recorder().MainThread() ? "install thread"
                             : t.id == host.CurrentThreadId()     ? "reporting thread" : "-";
            const auto lookupMs = CyclesToMs(t.lookupTicks);
            const auto recordMs = CyclesToMs(t.recordTicks);
            m_log->Emit(Channel::Runtime, "Lookup trace thread", { { "Thread", std::to_string(t.id) }, { "Calls", n(t.calls) }, { "Role", role },
                                                                  { "Lookup ms", lookupMs ? FormatMs(*lookupMs) : "-" },
                                                                  { "Recording ms", recordMs ? FormatMs(*recordMs) : "-" } });
        }

        std::vector<std::size_t> order(kTraceFullIndices);
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return snap.full[a] > snap.full[b]; });
        for (std::size_t k = 0; k < 10 && snap.full[order[k]] > 0; ++k)
        {
            const auto i = order[k];
            m_log->Emit(Channel::Runtime, "Lookup trace index", { { "Index", diagnostics::Hex2(static_cast<std::uint32_t>(i)) },
                                                                 { "Plugin", i < m_fullNames.size() && !m_fullNames[i].empty() ? m_fullNames[i] : "-" },
                                                                 { "Calls", n(snap.full[i]) }, { "Null", n(snap.fullNull[i]) } });
        }

        const auto slash = m_host.executablePath.find_last_of("\\/");   // either separator, on any build OS
        const std::string exeName = slash == std::string::npos ? m_host.executablePath : m_host.executablePath.substr(slash + 1);
        const auto inImage = [&](std::uint64_t a) { return m_imageSize && a >= m_host.imageBase && a < m_host.imageBase + m_imageSize; };
        const auto image = m_host.memory ? ReadImage(*m_host.memory, m_host.imageBase) : ImageInfo{};
        for (std::size_t k = 0; k < 25 && k < snap.callers.size(); ++k)
        {
            const auto& c = snap.callers[k];
            if (inImage(c.returnAddress))
            {
                const auto rva = c.returnAddress - m_host.imageBase;
                std::string function = "no exception-directory entry";
                if (image.valid)
                    if (const auto f = FindFunction(*m_host.memory, m_host.imageBase, image, rva))
                        function = diagnostics::Hex8(f->primary) + (f->chained ? " (via chained fragment " + diagnostics::Hex8(f->begin) + ")" : std::string()) +
                                   " +" + std::to_string(rva - f->primary);
                m_log->Emit(Channel::Runtime, "Lookup trace caller", { { "Rank", n(k + 1) }, { "Module", exeName.empty() ? "game exe" : exeName },
                                                                      { "Return RVA", diagnostics::Hex8(static_cast<std::uint32_t>(rva)) },
                                                                      { "Calls", n(c.calls) }, { "Function", function },
                                                                      { "Call", DescribeCallSite(*m_host.memory, m_host.imageBase, rva, m_traceRva) } });
            }
            else
            {
                const auto module = host.ModuleOf(c.returnAddress);
                m_log->Emit(Channel::Runtime, "Lookup trace caller", { { "Rank", n(k + 1) }, { "Module", module.empty() ? "unknown" : module },
                                                                      { "Return address", HexAddress(c.returnAddress) }, { "Calls", n(c.calls) } });
            }
        }

        // Every caller outside the game's exe, however rarely it calls (bottleneck E5: other DLLs looking up forms).
        // The top-25 list above hides them when the engine's own callers dominate (RL-0017).
        std::size_t outside = 0;
        for (const auto& c : snap.callers)
            if (!inImage(c.returnAddress)) ++outside;
        m_log->Emit(Channel::Runtime, "Lookup trace callers outside the exe", { { "Count", n(outside) } });
        std::size_t listed = 0;
        for (const auto& c : snap.callers)
        {
            if (inImage(c.returnAddress)) continue;
            if (++listed > 200) break;
            const auto module = host.ModuleOf(c.returnAddress);
            m_log->Emit(Channel::Runtime, "Lookup trace outside caller", { { "Module", module.empty() ? "unknown" : module },
                                                                          { "Return address", HexAddress(c.returnAddress) }, { "Calls", n(c.calls) } });
        }
    }

    void DiagnosticsPlugin::CompareCode()
    {
        m_codeCompared = true;
        if (!m_settings.compareCode) return;
        // The default targets are GOG 1.10.163.0 RVAs; on another version they name nothing in particular.
        if (!m_runtime || *m_runtime != core::kOldGen)
        {
            m_log->Emit(Channel::Runtime, "Code comparison refused", { { "Reason", "the research addresses are for 1.10.163.0 only" } });
            return;
        }
        if (!m_host.memory)
        {
            m_log->Emit(Channel::Runtime, "Code comparison skipped: no memory reader");
            return;
        }
        const auto image = ReadImage(*m_host.memory, m_host.imageBase);
        const auto& targets = m_settings.compareTargets.empty() ? DefaultCodeTargets() : m_settings.compareTargets;
        m_log->Emit(Channel::Runtime, "Code comparison", { { "Targets", std::to_string(targets.size()) },
                                                          { "Image", image.valid ? "valid" : image.problem },
                                                          { "Note", "read-only; compare with atlas/tools/code-compare/Compare-AtlasCode.ps1 and the GOG Fallout4.exe" } });
        if (!image.valid) return;
        const bool mediumMod = research::MediumModInstalled(m_settings.dataDirectory);
        if (mediumMod)
            m_log->Emit(Channel::Runtime, "Code comparison: MediumMasters.dll is installed (RL-0051)", {
                { "Note", "it patches some of these functions; their lines say so, and a difference there is expected" } });
        int ok = 0;
        for (const auto& target : targets)
        {
            const auto fp = FingerprintCode(*m_host.memory, m_host.imageBase, image, target);
            const auto name = target.name + (mediumMod && PatchedByMediumMod(target.rva) ? " (patched by MediumMasters)" : "");
            if (!fp.ok)
            {
                m_log->Emit(Channel::Runtime, "Code fingerprint", { { "RVA", diagnostics::Hex8(target.rva) }, { "Problem", fp.problem }, { "Name", name } });
                continue;
            }
            ++ok;
            m_log->Emit(Channel::Runtime, "Code fingerprint", { { "RVA", diagnostics::Hex8(target.rva) },
                                                               { "Range", diagnostics::Hex8(fp.begin) + "-" + diagnostics::Hex8(fp.end) },
                                                               { "Bytes", std::to_string(fp.bytes.size()) }, { "Source", fp.source },
                                                               { "SHA-256", fp.sha256 },
                                                               { "Name", name } });
            // Every raw byte (at most kMaxCompareBytes), so the code can be checked without another run.
            const std::size_t shown = fp.bytes.size();
            for (std::size_t at = 0; at < shown; at += 32)
            {
                std::string text;
                char hex[4];
                for (std::size_t k = at; k < std::min(shown, at + 32); ++k)
                {
                    std::snprintf(hex, sizeof hex, k == at ? "%02X" : " %02X", fp.bytes[k]);
                    text += hex;
                }
                m_log->Emit(Channel::Runtime, "Code fingerprint bytes", { { "RVA", diagnostics::Hex8(target.rva) },
                                                                         { "At", diagnostics::Hex8(fp.begin + static_cast<std::uint32_t>(at)) }, { "Bytes", text } });
            }
        }
        m_log->Emit(Channel::Runtime, "Code comparison done", { { "Fingerprinted", std::to_string(ok) + " of " + std::to_string(targets.size()) } });

        // Identity: the decomp's own fingerprints of the plain 1.10.163 code, checked in this game (no GOG file needed).
        const auto identity = CheckCodeIdentity(*m_host.memory, m_host.imageBase, image, DecompImageProbes());
        const bool plain = identity.matched >= kDecompImageProbesNeeded;
        m_log->Emit(Channel::Runtime, "Code identity check (f4_decomp image_check)", {
            { "Matched", std::to_string(identity.matched) + " of " + std::to_string(identity.total) },
            { "Needed", std::to_string(kDecompImageProbesNeeded) },
            { "Result", plain ? "the running code is the plain 1.10.163 code the decomp describes"
                              : "NOT the code the decomp describes (another build, or patched by other mods)" } });
        for (const auto& m : identity.mismatches)
            m_log->Emit(Channel::Runtime, "Code identity mismatch", { { "Detail", m } });
    }

    void DiagnosticsPlugin::RunA4DryRun()
    {
        m_a4DryRunDone = true;
        if (!m_settings.a4DryRun) return;
        const std::uint64_t started = m_host.ticks ? m_host.ticks() : 0;
        const auto elapsed = [&]() -> std::string {
            if (!m_host.ticks || !m_host.tickFrequency) return "unavailable";
            return std::to_string(Milliseconds(started, m_host.ticks()));
        };
        const char* kNote = "read-only dry run (A4 stage 0): nothing is hooked, changed or written";
        if (m_settings.loadOrderFile.empty() || m_settings.dataDirectory.empty())
        {
            m_log->Emit(Channel::PluginIndexing, "A4 dry run skipped: no plugins.txt or Data folder");
            return;
        }
        std::ifstream in(m_settings.loadOrderFile);
        if (!in)
        {
            m_log->Emit(Channel::PluginIndexing, "A4 dry run skipped: load order file unreadable", { { "File", m_settings.loadOrderFile.string() } });
            return;
        }
        std::vector<std::string> creationClub;
        std::error_code ec;
        if (!m_settings.creationClubFile.empty() && std::filesystem::exists(m_settings.creationClubFile, ec))
            creationClub = research::ReadCreationClubList(m_settings.creationClubFile);
        const auto order = research::WithImplicitMasters(research::ParseLoadOrder(in, true), m_settings.dataDirectory, creationClub);
        const auto projection = research::ProjectLoadOrder(order, m_settings.dataDirectory);

        research::A4PlanOptions options;
        if (m_settings.a4DryRunLimit != 0) options.fullLimit = m_settings.a4DryRunLimit;
        const auto plan = research::PlanIndexSharing(projection, m_settings.dataDirectory, options);
        const auto n = [](std::uint64_t v) { return std::to_string(v); };
        const auto hex6 = [](std::uint32_t v) {
            char b[16];
            std::snprintf(b, sizeof b, "%06X", v);
            return std::string(b);
        };

        m_log->Emit(Channel::PluginIndexing, "A4 dry run", { { "Full plugins", n(plan.fullPlugins) }, { "Limit", n(plan.limit) },
                                                            { "Usable", n(plan.usable) + (plan.usable < plan.limit ? " (FD kept free, RL-0045)" : "") },
                                                            { "Mode", plan.simulated ? "SIMULATED limit (iA4DryRunLimit); the real limit is 254" : "real limit" },
                                                            { "Sharing", plan.needed ? "would be needed" : "not needed" }, { "Note", kNote } });
        for (const auto& w : plan.warnings) m_log->Emit(Channel::PluginIndexing, "A4 dry run warning", { { "Detail", w } });
        if (!plan.needed)
        {
            m_log->Emit(Channel::PluginIndexing, "A4 dry run done", { { "Free full indices", n(plan.usable - plan.fullPlugins) }, { "Took ms", elapsed() } });
            return;
        }

        m_log->Emit(Channel::PluginIndexing, "A4 slot", { { "Plugin", plan.slotPlugin },
                                                         { "Installed", plan.slotInstalled ? "yes" : "no (it would be added here)" },
                                                         { "Index", diagnostics::Hex2(*plan.slotIndex) },
                                                         { "Keep own index", n(plan.keep) + " full plugins" } });
        m_log->Emit(Channel::PluginIndexing, "A4 save plugin list (C3, RL-0047)", {
            { "Today", "the save stores " + n(plan.savedFullCountToday) + " of " + n(plan.fullPlugins) + " full plugin names (8-bit count)" },
            { "With C3", n(plan.savedFullCountWithC3) + " (the kept plugins and the slot; sharing plugins are saved under the slot)" } });
        std::uint64_t excluded = 0, byNewCells = 0, byOverridesOnly = 0, unchecked = 0, byClash = 0, byVoice = 0, byRefs = 0;
        for (const auto& s : plan.sharing)
        {
            if (s.excluded) ++excluded;
            switch (s.exclusion)
            {
            case research::A4Exclusion::NewCellPrecombines: ++byNewCells; break;
            case research::A4Exclusion::OverrideCellPrecombines: ++byOverridesOnly; break;
            case research::A4Exclusion::UnreadableCells: ++unchecked; break;
            case research::A4Exclusion::LocalIdClash: ++byClash; break;
            case research::A4Exclusion::NeedsVoiceHook: ++byVoice; break;
            case research::A4Exclusion::NeedsReferenceHook: ++byRefs; break;
            default: break;
            }
            const auto& l = s.localIdNamed;
            m_log->Emit(Channel::PluginIndexing, "A4 would share: " + s.name, {
                { "Position", n(s.position) }, { "Index today", diagnostics::Hex2(s.indexToday) },
                { "New records", n(s.newRecords) }, { "Overrides", n(s.overrideRecords) },
                { "IDs", s.idsFit ? n(s.idsKept) + " kept, " + n(s.idsMoved) + " moved" : s.idClash.empty() ? "-" : "CLASH: " + s.idClash },
                { "New cells", n(s.newCells.checked) + " (precombine " + n(s.newCells.precombine) + ", previs " + n(s.newCells.previs) + ")" },
                { "Override cells", n(s.overrideCells.checked) + " (precombine " + n(s.overrideCells.precombine) + ", previs " + n(s.overrideCells.previs) + ")" },
                { "Of them Fallout4.esm cells", n(s.overrideCellsOfBaseGame.checked) + " (precombine " + n(s.overrideCellsOfBaseGame.precombine) +
                                                    ", previs " + n(s.overrideCellsOfBaseGame.previs) + ")" },
                { "Compressed cells checked", n(s.compressedCells) }, { "Cells not readable", n(s.uncheckedCells) },
                { "Named by local ID", "NPC_ " + n(l.npcs) + ", INFO " + n(l.dialogue) + ", SCOL " + n(l.staticCollections) +
                                           ", interior CELL " + n(l.interiorCells) },
                { "Read again by local ID", "WRLD " + n(l.worldspaces) + ", CELL " + n(l.cells) + ", QUST " + n(l.quests) + ", DIAL " + n(l.topics) +
                                                ", references " + n(l.references) },
                { "Medium format", s.read ? research::Describe(s.medium) : "-" },
                { "Status", s.excluded ? "EXCLUDED: " + s.exclusionReason : "would share" } });
            if (!s.sharedReferenceOverrides.empty())
            {
                std::string masters;
                for (const auto& m : s.sharedReferenceOverrides) masters += (masters.empty() ? "" : ", ") + m;
                m_log->Emit(Channel::PluginIndexing, "A4 edits references of sharing plugins: " + s.name, { { "Masters", masters } });
            }
            if (!s.sharingMasters.empty())
            {
                std::string masters;
                for (const auto& m : s.sharingMasters) masters += (masters.empty() ? "" : ", ") + m;
                m_log->Emit(Channel::PluginIndexing, "A4 sharing masters: " + s.name, { { "Masters", masters } });
            }
            for (const auto& a : s.sample)
                m_log->Emit(Channel::PluginIndexing, "A4 registry sample: " + s.name, { { "File-local", hex6(a.fileLocal) },
                                                                                    { "Packed", diagnostics::Hex2(*plan.slotIndex) + hex6(a.packed) } });
            constexpr std::size_t kMaxProblems = 10;   // a badly damaged plugin must not flood the log
            for (std::size_t i = 0; i < std::min(s.problems.size(), kMaxProblems); ++i)
                m_log->Emit(Channel::PluginIndexing, "A4 read problem: " + s.name, { { "Detail", s.problems[i] } });
            if (s.problems.size() > kMaxProblems)
                m_log->Emit(Channel::PluginIndexing, "A4 read problem: " + s.name, { { "Detail", std::to_string(s.problems.size() - kMaxProblems) + " more not shown" } });
        }
        m_log->Emit(Channel::PluginIndexing, "A4 registry", { { "Records", n(plan.registryRecords) }, { "Moved", n(plan.registryMoved) }, { "Capacity", n(plan.registryCapacity) },
                                                             { "Fits", plan.registryFits ? "yes" : "NO" }, { "Stored", "nowhere (dry run)" } });
        m_log->Emit(Channel::PluginIndexing, "A4 gate G1 (source reviewed, RL-0043)", {
            { "Finding", "F4SE 0.6.23 saves its plugin list with a 16-bit count, keyed by each plugin's index byte; with C1 every "
                         "sharing plugin is saved as the slot and resolves back to it" },
            { "Risk", "if the last-saved sharing plugin is missing at load, F4SE drops its co-save data for every packed form "
                      "(dropped, never misread)" } });
        m_log->Emit(Channel::PluginIndexing, "A4 sharing totals (decision 5, RL-0049)", {
            { "Would share now", n(plan.totals.withC1toC3) }, { "With the voice hook (L5)", n(plan.totals.withVoiceHook) },
            { "With the reference hook (L10) too", n(plan.totals.withReferenceHook) },
            { "If the previs test passes", n(plan.totals.withPrevisTest) + " (" + n(plan.baseGameCellCandidates) + " Fallout4.esm-cell candidates, RL-0047 E)" },
            { "ID clashes", n(plan.totals.clashes) + " (" + n(plan.totals.clashesOnlyFind) + " would go with the hooks L11 and L12, RL-0050)" } });
        m_log->Emit(Channel::PluginIndexing, "Medium format instead of sharing (RL-0050)", {
            { "Plugins past the limit", n(plan.sharing.size()) }, { "Fit as they are", n(plan.totals.mediumAsIs) },
            { "Fit after new IDs", n(plan.totals.mediumRenumber) }, { "MediumMasters.dll", projection.mediumModInstalled ? "installed" : "not installed" } });
        m_log->Emit(Channel::PluginIndexing, "A4 dry run done", { { "Would share", n(plan.sharing.size() - excluded) }, { "Excluded", n(excluded) },
                                                                 { "By new cells", n(byNewCells) }, { "By override cells only", n(byOverridesOnly) },
                                                                 { "By unreadable cells", n(unchecked) },
                                                                 { "By ID clash", n(byClash) }, { "By dialogue (needs L5)", n(byVoice) },
                                                                 { "By edits of shared references (needs L10)", n(byRefs) },
                                                                 { "Took ms", elapsed() } });
    }

    void DiagnosticsPlugin::DumpOutOfRangeCaller(std::uint64_t returnAddress, std::uint64_t outOfRangeCalls)
    {
        if (!m_host.memory || std::find(m_dumpedCallers.begin(), m_dumpedCallers.end(), returnAddress) != m_dumpedCallers.end()) return;
        if (m_dumpedCallers.size() >= 8) return;   // bound the log: at most 8 callers per session
        m_dumpedCallers.push_back(returnAddress);
        const auto image = ReadImage(*m_host.memory, m_host.imageBase);
        if (!image.valid || returnAddress < m_host.imageBase || returnAddress >= m_host.imageBase + image.sizeOfImage)
        {
            m_log->Emit(Channel::Runtime, "Lookup caller", { { "Caller", CallerText(returnAddress) }, { "Code", "not in the game's exe; not dumped" } });
            return;
        }
        const std::uint64_t rva = returnAddress - m_host.imageBase;
        const auto f = FindFunction(*m_host.memory, m_host.imageBase, image, rva);
        m_log->Emit(Channel::Runtime, "Lookup caller", { { "Caller", CallerText(returnAddress) }, { "Out-of-range null lookups", std::to_string(outOfRangeCalls) },
                                                        { "Function", f ? diagnostics::Hex8(f->primary) : "no exception-directory entry" },
                                                        { "Fragment", f ? diagnostics::Hex8(f->begin) + "-" + diagnostics::Hex8(f->end) : "-" },
                                                        { "Call", DescribeCallSite(*m_host.memory, m_host.imageBase, rva, m_traceRva) } });

        // Raw bytes, 32 per line, for offline disassembly. A range is capped at 4 KB (centred on the call if larger).
        auto dump = [&](const char* part, std::uint64_t begin, std::uint64_t end) {
            constexpr std::uint64_t kMax = 0x1000;
            if (end <= begin) return;
            if (end - begin > kMax)
            {
                const std::uint64_t centre = std::clamp<std::uint64_t>(rva, begin, end);
                begin = std::max<std::uint64_t>(begin, (centre > kMax / 2 ? centre - kMax / 2 : 0) & ~0xFull);
                end = std::min(end, begin + kMax);
            }
            for (std::uint64_t at = begin; at < end; at += 32)
            {
                std::uint8_t bytes[32];
                const std::size_t size = static_cast<std::size_t>(std::min<std::uint64_t>(32, end - at));
                std::string text;
                if (m_host.memory->Read(m_host.imageBase + at, bytes, size))
                    for (std::size_t k = 0; k < size; ++k)
                    {
                        char hex[4];
                        std::snprintf(hex, sizeof hex, k ? " %02X" : "%02X", bytes[k]);
                        text += hex;
                    }
                else
                    text = "unreadable";
                m_log->Emit(Channel::Runtime, "Lookup caller code", { { "Caller", diagnostics::Hex8(static_cast<std::uint32_t>(rva)) }, { "Part", part },
                                                                     { "RVA", diagnostics::Hex8(static_cast<std::uint32_t>(at)) }, { "Bytes", text } });
            }
        };
        if (!f)
        {
            dump("around the call", rva >= 0x100 ? rva - 0x100 : 0, rva + 0x100);
            return;
        }
        dump("fragment with the call", f->begin, f->end);
        if (f->chained)
            if (const auto primary = FindFunction(*m_host.memory, m_host.imageBase, image, f->primary); primary && primary->begin != f->begin)
                dump("function entry", primary->begin, primary->end);

        // Who calls this function directly (call or jump to its entry), with each site's own function.
        const auto refs = FindDirectReferences(*m_host.memory, m_host.imageBase, image, f->primary, 32);
        m_log->Emit(Channel::Runtime, "Lookup caller references", { { "Function", diagnostics::Hex8(f->primary) }, { "Direct references", std::to_string(refs.size()) },
                                                                   { "Note", "E8/E9 byte-pattern scan of executable sections; capped at 32" } });
        for (const auto& r : refs)
        {
            const auto rf = FindFunction(*m_host.memory, m_host.imageBase, image, r.rva);
            m_log->Emit(Channel::Runtime, "Lookup caller reference", { { "Function", diagnostics::Hex8(f->primary) },
                                                                      { "Site", diagnostics::Hex8(r.rva) }, { "Kind", r.jump ? "jmp" : "call" },
                                                                      { "In function", rf ? diagnostics::Hex8(rf->primary) : "-" } });
        }
    }

    std::optional<double> DiagnosticsPlugin::CyclesToMs(std::uint64_t cycles) const
    {
        // Calibration: cycles and host ticks that elapsed between install and now give cycles per second. Assumes an
        // invariant time-stamp counter (constant rate on all cores), which every x64 CPU that runs this game has.
        if (!m_host.trace || !m_host.ticks || !m_host.tickFrequency || !m_ticksAtInstall) return std::nullopt;
        const auto ticksNow = m_host.ticks();
        const auto cyclesNow = m_host.trace->Cycles();
        if (ticksNow <= m_ticksAtInstall || cyclesNow <= m_cyclesAtInstall) return std::nullopt;
        const double cyclesPerSecond = static_cast<double>(cyclesNow - m_cyclesAtInstall) * static_cast<double>(m_host.tickFrequency) /
                                       static_cast<double>(ticksNow - m_ticksAtInstall);
        if (cyclesPerSecond <= 0) return std::nullopt;
        return static_cast<double>(cycles) * 1000.0 / cyclesPerSecond;
    }

    std::uint64_t DiagnosticsPlugin::Milliseconds(std::uint64_t from, std::uint64_t to) const
    {
        if (!m_host.tickFrequency || to < from) return 0;
        return (to - from) * 1000 / m_host.tickFrequency;
    }

    std::string DiagnosticsPlugin::CallerText(std::uint64_t address) const
    {
        if (address == 0) return "unknown";
        if (m_imageSize && address >= m_host.imageBase && address < m_host.imageBase + m_imageSize)
        {
            const auto slash = m_host.executablePath.find_last_of("\\/");
            const auto exe = slash == std::string::npos ? m_host.executablePath : m_host.executablePath.substr(slash + 1);
            return (exe.empty() ? std::string("exe") : exe) + "+" + diagnostics::Hex8(static_cast<std::uint32_t>(address - m_host.imageBase));
        }
        const auto module = m_host.trace ? m_host.trace->ModuleOf(address) : std::string();
        return (module.empty() ? std::string("unknown module") : module) + " at " + HexAddress(address);
    }
}
