#include "atlas/f4se/diagnostics_plugin.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>

namespace atlas::f4se
{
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

    const std::vector<std::string>& ImplicitMasters()
    {
        static const std::vector<std::string> kList{ "Fallout4.esm", "DLCRobot.esm", "DLCworkshop01.esm", "DLCCoast.esm",
                                                     "DLCworkshop02.esm", "DLCworkshop03.esm", "DLCNukaWorld.esm",
                                                     "DLCUltraHighResolution.esm" };
        return kList;
    }

    std::vector<std::string> ReadCreationClubList(const std::filesystem::path& cccFile)
    {
        std::vector<std::string> names;
        std::ifstream in(cccFile);
        std::string line;
        while (std::getline(in, line))
        {
            line = Trim(line);
            if (!line.empty() && line[0] != '#') names.push_back(line);
        }
        return names;
    }

    std::vector<research::LoadOrderEntry> WithImplicitMasters(std::vector<research::LoadOrderEntry> order, const std::filesystem::path& dataDir,
                                                              const std::vector<std::string>& creationClub)
    {
        std::vector<research::LoadOrderEntry> result;
        auto already = [&](const std::string& name) {
            return std::any_of(result.begin(), result.end(), [&](const auto& e) { return Lower(e.name) == Lower(name); });
        };
        auto addEarly = [&](const std::string& name) {
            std::error_code ec;
            if (already(name) || !std::filesystem::exists(dataDir / name, ec)) return;
            // Keep the spelling plugins.txt uses, if it lists the plugin.
            const auto listed = std::find_if(order.begin(), order.end(), [&](const auto& e) { return Lower(e.name) == Lower(name); });
            result.push_back({ listed != order.end() ? listed->name : name, true });
        };
        for (const auto& name : ImplicitMasters()) addEarly(name);
        for (const auto& name : creationClub) addEarly(name);
        for (const auto& e : order)
            if (!already(e.name)) result.push_back(e);
        return result;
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
        if (detail.empty()) m_log->Emit(Channel::Runtime, text);
        else m_log->Emit(Channel::Runtime, text, { { "Data", detail } });

        if (message->type == F4SEMessagingInterface::kMessage_PostPostLoad && !m_probedStartup)
            ProbeAddresses("PostPostLoad", false);

        if (message->type == F4SEMessagingInterface::kMessage_GameDataReady)
        {
            if (message->data && !m_probedGameData)
            {
                if (!m_probedStartup) ProbeAddresses("GameDataReady (startup checks)", false);
                ProbeAddresses("GameDataReady", true);
            }
            if (message->data) ObserveLoadedFiles("GameDataReady");
            if (message->data && !m_lookupTested) VerifyLookup();
            else m_observedThisSession = false;   // data is being (re)loaded
        }
        else if (message->type == F4SEMessagingInterface::kMessage_GameLoaded && !m_observedThisSession)
            ObserveLoadedFiles("GameLoaded");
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
        if (observed.Complete()) m_observedFullCount = static_cast<std::uint32_t>(observed.full.size());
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
            if (std::filesystem::exists(m_settings.creationClubFile, ec)) creationClub = ReadCreationClubList(m_settings.creationClubFile);
            m_log->Emit(Channel::PluginIndexing, "Creation Club list", { { "File", m_settings.creationClubFile.string() },
                                                                       { "Entries", std::to_string(creationClub.size()) } });
        }
        const auto order = WithImplicitMasters(research::ParseLoadOrder(in, true), m_settings.dataDirectory, creationClub);
        const auto comparison = pluginmanager::Compare(research::ProjectLoadOrder(order, m_settings.dataDirectory), observed);
        for (const auto& line : comparison.lines)
            if (!line.match)
                m_log->Emit(Channel::PluginIndexing, "Prediction mismatch: " + line.name, { { "Predicted", line.predicted }, { "Observed", line.observed } });
        m_log->Emit(Channel::PluginIndexing, "Prediction vs engine", { { "Matches", std::to_string(comparison.matches) },
                                                                      { "Mismatches", std::to_string(comparison.mismatches) },
                                                                      { "Only predicted", std::to_string(comparison.onlyPredicted) },
                                                                      { "Only observed", std::to_string(comparison.onlyObserved) } });
    }
}
