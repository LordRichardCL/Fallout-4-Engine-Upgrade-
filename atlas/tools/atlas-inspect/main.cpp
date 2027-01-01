// atlas-inspect: offline, read-only research CLI for Project Atlas.
//
//   atlas-inspect formid <hex>                          decode a FormID under the documented model
//   atlas-inspect plugin <file.esp|esm|esl>             header, masters, record/override counts, light-range checks
//   atlas-inspect loadorder <DataDir> <plugins.txt>     project runtime indices; flags capacity and ordering issues
//                [--all-active]                         treat every line as active (loadorder.txt style)
//   atlas-inspect a4plan <DataDir> <plugins.txt>        the A4 dry run offline (any game version; nothing written)
//                [--limit N] [--ccc Fallout4.ccc] [--all-active]
//   atlas-inspect medium <DataDir> <plugins.txt>        which plugins fit the medium format (MediumMasters mod)
//                [--ccc Fallout4.ccc] [--all-active]
//   atlas-inspect addresses <file.tsv> <runtime> <id> [research|probe|read|call|hook]
//                                                       show what the address policy allows
//   atlas-inspect version <Fallout4.exe>                read the runtime version from the executable
//   atlas-inspect savescan <copy of a .fos save>        where plugin names sit in a save (B8; no layout assumed)
//
// Nothing here touches a running game, writes to the Data folder, or modifies any file.

#include "atlas/core/address_db.hpp"
#include "atlas/core/runtime.hpp"
#include "atlas/core/signatures.hpp"
#include "atlas/core/hook_gate.hpp"
#include "atlas/formid/formid.hpp"
#include "atlas/research/a4_plan.hpp"
#include "atlas/research/load_order.hpp"
#include "atlas/research/medium.hpp"
#include "atlas/research/plugin_file.hpp"
#include "atlas/research/save_scan.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    int Usage()
    {
        std::puts("usage:\n"
                  "  atlas-inspect formid <hex>\n"
                  "  atlas-inspect plugin <file>\n"
                  "  atlas-inspect loadorder <DataDir> <plugins.txt> [--all-active]\n"
                  "  atlas-inspect a4plan <DataDir> <plugins.txt> [--limit N] [--ccc Fallout4.ccc] [--all-active]\n"
                  "  atlas-inspect medium <DataDir> <plugins.txt> [--ccc Fallout4.ccc] [--all-active]\n"
                  "  atlas-inspect addresses <file.tsv> <runtime> <id> [research|probe|read|call|hook]\n"
                  "  atlas-inspect version <Fallout4.exe>\n"
                  "  atlas-inspect savescan <copy of a .fos save>\n"
                  "  atlas-inspect signature <Fallout4.exe> <signatures.tsv> <id> [runtime]\n"
                  "  atlas-inspect hookgate <Fallout4.exe> <addresses.tsv> <signatures.tsv> <id> [runtime]");
        return 2;
    }

    int CmdFormId(const char* text)
    {
        const auto value = static_cast<std::uint32_t>(std::strtoul(text, nullptr, 16));
        const auto d = atlas::formid::Decode(value);
        const char* space = d.space == atlas::formid::Space::Light ? "light (FE)"
                          : d.space == atlas::formid::Space::Runtime ? "runtime-created (FF)" : "full plugin";
        std::printf("FormID      0x%08X  (%s)\nspace       %s\npartial idx 0x%X\nlocal ID    0x%X\n",
                    value, atlas::formid::Describe(value).c_str(), space, d.PartialIndex(), d.localId);
        std::puts("model       documented (F4SE 0.6.23 / CommonLibF4); not yet verified in-engine by Atlas");
        return 0;
    }

    int CmdPlugin(const char* path)
    {
        const auto r = atlas::research::ReadPlugin(path);
        for (const auto& p : r.problems) std::printf("PROBLEM: %s\n", p.c_str());
        if (!r.summary) return 1;
        const auto& s = *r.summary;
        std::printf("plugin        %s\nflags         0x%08X  master=%s light=%s localized=%s\nform version  %u\n",
                    s.fileName.c_str(), s.header.flags, s.IsMaster() ? "yes" : "no", s.IsLight() ? "yes" : "no",
                    (s.header.flags & atlas::research::kFlagLocalized) ? "yes" : "no", s.header.formVersion);
        std::printf("HEDR          version %.2f, records+groups %u, next object 0x%X\n", static_cast<double>(s.header.version),
                    s.header.numRecords, s.header.nextObjectId);
        std::printf("masters (%zu):\n", s.header.masters.size());
        for (std::size_t i = 0; i < s.header.masters.size(); ++i) std::printf("  [%02zX] %s\n", i, s.header.masters[i].c_str());
        std::printf("records       %llu in %llu groups (%llu compressed)\n", static_cast<unsigned long long>(s.records),
                    static_cast<unsigned long long>(s.groups), static_cast<unsigned long long>(s.compressedRecords));
        std::printf("new records   %llu (local IDs 0x%06X-0x%06X)\noverrides     %llu\nmalformed IDs %llu\n",
                    static_cast<unsigned long long>(s.newRecords), s.minNewLocalId, s.maxNewLocalId,
                    static_cast<unsigned long long>(s.overrideRecords), static_cast<unsigned long long>(s.malformedFormIds));
        std::printf("world data    %s\n", s.touchesWorldData ? "yes (WRLD/CELL/REFR/...)" : "no");
        if (s.IsLight() && s.newRecordsAboveLightRange > 0)
            std::printf("ERROR: %llu new record(s) have local IDs above 0xFFF and cannot be addressed in a light plugin\n",
                        static_cast<unsigned long long>(s.newRecordsAboveLightRange));
        else if (!s.IsLight() && s.newRecords > 0 && s.newRecordsAboveLightRange == 0)
            std::puts("note          every new record fits the 12-bit light range (candidate for ESL flagging)");
        std::puts("record types:");
        for (const auto& [type, count] : s.recordsByType) std::printf("  %s %llu\n", type.c_str(), static_cast<unsigned long long>(count));
        return 0;
    }

    int CmdLoadOrder(const char* dataDir, const char* listPath, bool allActive)
    {
        std::ifstream list(listPath);
        if (!list) { std::printf("cannot open %s\n", listPath); return 1; }
        const auto order = atlas::research::ParseLoadOrder(list, !allActive);
        const auto p = atlas::research::ProjectLoadOrder(order, dataDir);
        std::puts("slot      type   plugin");
        for (const auto& pl : p.plugins)
        {
            char slot[16] = "  --  ";
            if (pl.slot) std::snprintf(slot, sizeof slot, pl.slot->light ? "FE:%03X" : "%02X", pl.slot->index);
            std::printf("%-8s  %-5s  %s\n", slot, !pl.found ? "?" : pl.medium ? "med" : pl.light ? "light" : pl.master ? "full*" : "full", pl.name.c_str());
            for (const auto& n : pl.notes) std::printf("                  ! %s\n", n.c_str());
        }
        std::printf("\nfull plugins  %u / %u   (over capacity: %u)\nlight plugins %u / %u   (over capacity: %u)\n",
                    p.fullPlugins, atlas::formid::kFullPluginCapacity, p.fullOverCapacity,
                    p.lightPlugins, atlas::formid::kLightPluginCapacity, p.lightOverCapacity);
        for (const auto& w : p.warnings) std::printf("WARNING: %s\n", w.c_str());
        std::puts("\nModel: documented assignment rules (F4SE 0.6.23, CommonLibF4, libloadorder); matched the engine on one 1.10.163 Steam load order (951/951, RL-0015).");
        return 0;
    }

    int CmdPlan(int argc, char** argv, bool medium)
    {
        const std::filesystem::path dataDir = argv[2];
        std::ifstream list(argv[3]);
        if (!list) { std::printf("cannot open %s\n", argv[3]); return 1; }
        atlas::research::A4PlanOptions options;
        std::filesystem::path ccc = dataDir.parent_path() / "Fallout4.ccc";
        bool allActive = false;
        for (int i = 4; i < argc; ++i)
        {
            const std::string a = argv[i];
            if (a == "--limit" && !medium && i + 1 < argc) options.fullLimit = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
            else if (a == "--ccc" && i + 1 < argc) ccc = argv[++i];
            else if (a == "--all-active") allActive = true;
            else { std::printf("unknown option %s\n", a.c_str()); return Usage(); }
        }
        std::error_code ec;
        const auto creationClub = std::filesystem::exists(ccc, ec) ? atlas::research::ReadCreationClubList(ccc) : std::vector<std::string>{};
        const auto order = atlas::research::WithImplicitMasters(atlas::research::ParseLoadOrder(list, !allActive), dataDir, creationClub);
        const auto projection = atlas::research::ProjectLoadOrder(order, dataDir);
        std::printf("Creation Club list: %s (%zu entries)\n", ccc.string().c_str(), creationClub.size());
        if (medium)
        {
            std::fputs(atlas::research::FormatMediumReport(atlas::research::ReportMedium(projection, dataDir)).c_str(), stdout);
            return 0;
        }
        const auto plan = atlas::research::PlanIndexSharing(projection, dataDir, options);
        std::fputs(atlas::research::FormatA4Plan(plan).c_str(), stdout);
        return 0;
    }

    int CmdAddresses(const char* file, const char* runtimeText, const char* id, const char* purposeText)
    {
        atlas::core::AddressDatabase db;
        std::vector<std::string> errors;
        const bool ok = db.LoadFile(file, errors);
        for (const auto& e : errors) std::printf("ERROR: %s\n", e.c_str());
        if (!ok) return 1;
        const auto runtime = atlas::core::RuntimeVersion::Parse(runtimeText);
        if (!runtime) { std::printf("bad runtime version '%s'\n", runtimeText); return 2; }
        const std::string pt = purposeText ? purposeText : "research";
        const auto purpose = pt == "hook" ? atlas::core::Purpose::Hook : pt == "call" ? atlas::core::Purpose::Call
                           : pt == "read" ? atlas::core::Purpose::Read
                           : pt == "probe" ? atlas::core::Purpose::Probe : atlas::core::Purpose::Research;
        if (const auto* e = db.Find(*runtime, id))
            std::printf("entry   %s  %s  rva 0x%08llX  status %s\nsource  %s\nevidence %s\n", e->id.c_str(), e->kind.c_str(),
                        static_cast<unsigned long long>(e->rva), atlas::core::ToString(e->status), e->source.c_str(), e->evidence.c_str());
        const auto r = db.Resolve(*runtime, id, purpose);
        if (r.rva) std::printf("ALLOWED for '%s': rva 0x%08llX\n", atlas::core::ToString(purpose), static_cast<unsigned long long>(*r.rva));
        else std::printf("REFUSED for '%s': %s\n", atlas::core::ToString(purpose), r.refusal.c_str());
        return r.rva ? 0 : 3;
    }

    int CmdSignature(const char* exe, const char* file, const char* id, const char* runtimeText)
    {
        atlas::core::SignatureDatabase db;
        std::vector<std::string> errors;
        const bool ok = db.LoadFile(file, errors);
        for (const auto& e : errors) std::printf("ERROR: %s\n", e.c_str());
        if (!ok) return 1;
        auto runtime = runtimeText ? atlas::core::RuntimeVersion::Parse(runtimeText) : atlas::core::ReadExecutableVersion(exe);
        if (!runtime) { std::puts("no runtime: the executable has no version resource; pass it explicitly"); return 2; }
        const auto* e = db.Find(*runtime, id);
        if (!e) { std::printf("no signature for '%s' on runtime %s\n", id, runtime->ToString().c_str()); return 3; }
        const auto bytes = atlas::core::ReadBytesAtRva(exe, e->rva, e->pattern.Size());
        if (!bytes) { std::printf("RVA 0x%08llX is not backed by file data in %s\n", static_cast<unsigned long long>(e->rva), exe); return 3; }
        const auto result = db.Check(*runtime, id, e->rva, *bytes);
        std::printf("signature %s @ RVA 0x%08llX (%zu bytes, %zu wildcards): %s\n", id, static_cast<unsigned long long>(e->rva),
                    e->pattern.Size(), e->pattern.Wildcards(), atlas::core::ToString(result));
        return result == atlas::core::SignatureCheck::Match ? 0 : 4;
    }

    int CmdHookGate(const char* exe, const char* addressFile, const char* signatureFile, const char* id, const char* runtimeText)
    {
        atlas::core::AddressDatabase addresses;
        atlas::core::SignatureDatabase signatures;
        std::vector<std::string> errors;
        // Load both files even if the first fails, so every error is reported in one run.
        const bool addressesOk = addresses.LoadFile(addressFile, errors);
        const bool signaturesOk = signatures.LoadFile(signatureFile, errors);
        const bool ok = addressesOk && signaturesOk;
        for (const auto& e : errors) std::printf("ERROR: %s\n", e.c_str());
        if (!ok) return 1;
        auto runtime = runtimeText ? atlas::core::RuntimeVersion::Parse(runtimeText) : atlas::core::ReadExecutableVersion(exe);
        if (!runtime) { std::puts("no runtime: the executable has no version resource; pass it explicitly"); return 2; }
        const auto* sig = signatures.Find(*runtime, id);
        const auto* addr = addresses.Find(*runtime, id);
        const std::size_t count = sig ? sig->pattern.Size() : 16;
        std::vector<std::uint8_t> bytes;
        if (addr)
            if (const auto read = atlas::core::ReadBytesAtRva(exe, addr->rva, count)) bytes = *read;
        const auto d = atlas::core::EvaluateHook(addresses, signatures, *runtime, id, bytes);
        std::printf("hook gate for %s on %s: %s (%s)\n", id, runtime->ToString().c_str(), d.allowed ? "ALLOWED" : "REFUSED", d.reason.c_str());
        return d.allowed ? 0 : 5;
    }

    int CmdVersion(const char* exe)
    {
        const auto v = atlas::core::ReadExecutableVersion(exe);
        if (!v) { std::puts("no version resource found (not a PE executable?)"); return 1; }
        const auto g = atlas::core::Classify(*v);
        std::printf("runtime %s  (%s)\n", v->ToString().c_str(),
                    g == atlas::core::Generation::OldGen ? "Old Gen - primary Atlas target"
                    : g == atlas::core::Generation::NextGen ? "Next Gen - secondary target, separate address database" : "unsupported/unknown");
        return 0;
    }
}

namespace
{
    std::string Hex(const std::vector<std::uint8_t>& b)
    {
        std::string s;
        char h[4];
        for (std::size_t i = 0; i < b.size(); ++i) { std::snprintf(h, sizeof h, i ? " %02X" : "%02X", b[i]); s += h; }
        return s;
    }

    std::string Ascii(const std::vector<std::uint8_t>& b)
    {
        std::string s;
        for (const auto c : b) s += (c >= 0x20 && c <= 0x7E) ? static_cast<char>(c) : '.';
        return s;
    }

    int CmdSaveScan(const char* path)
    {
        std::string problem;
        const auto scan = atlas::research::ScanSaveFile(path, &problem);
        if (!scan) { std::printf("PROBLEM: %s\n", problem.c_str()); return 1; }
        std::printf("file        %s\nsize        %llu bytes\nhead hex    %s\nhead ascii  %s\n", path,
                    static_cast<unsigned long long>(scan->size), Hex(scan->head).c_str(), Ascii(scan->head).c_str());
        std::printf("names       %zu plugin names in %zu runs (uint16 length + ASCII ending .esm/.esp/.esl)\n", scan->names, scan->runs.size());
        if (scan->runs.empty())
            std::puts("note        no plugin names found: the list may be compressed or stored another way");
        for (std::size_t i = 0; i < scan->runs.size() && i < 40; ++i)
        {
            const auto& r = scan->runs[i];
            std::printf("run %-3zu     offset 0x%llX..0x%llX  names %zu  first %s  last %s\n", i + 1,
                        static_cast<unsigned long long>(r.offset), static_cast<unsigned long long>(r.end), r.names.size(),
                        r.names.front().c_str(), r.names.back().c_str());
            std::printf("            8 bytes before: %s  byte before = count: %s  uint16 before = count: %s\n", Hex(r.before).c_str(),
                        r.byteBeforeIsCount ? "yes" : "no", r.u16BeforeIsCount ? "yes" : "no");
        }
        if (scan->runs.size() > 40) std::printf("...         %zu more runs not shown\n", scan->runs.size() - 40);
        if (!scan->afterLastRun.empty()) std::printf("after last  %s\n", Hex(scan->afterLastRun).c_str());
        std::puts("model       layout-free scan; candidates only (B8 is UNKNOWN until reviewed)");
        return 0;
    }
}

int main(int argc, char** argv)
{
    if (argc < 3) return Usage();
    const std::string cmd = argv[1];
    if (cmd == "formid") return CmdFormId(argv[2]);
    if (cmd == "plugin") return CmdPlugin(argv[2]);
    if (cmd == "version") return CmdVersion(argv[2]);
    if (cmd == "savescan") return CmdSaveScan(argv[2]);
    if (cmd == "a4plan" && argc >= 4) return CmdPlan(argc, argv, false);
    if (cmd == "medium" && argc >= 4) return CmdPlan(argc, argv, true);
    if (cmd == "loadorder" && argc >= 4) return CmdLoadOrder(argv[2], argv[3], argc >= 5 && std::string(argv[4]) == "--all-active");
    if (cmd == "hookgate" && argc >= 6) return CmdHookGate(argv[2], argv[3], argv[4], argv[5], argc >= 7 ? argv[6] : nullptr);
    if (cmd == "signature" && argc >= 5) return CmdSignature(argv[2], argv[3], argv[4], argc >= 6 ? argv[5] : nullptr);
    if (cmd == "addresses" && argc >= 5) return CmdAddresses(argv[2], argv[3], argv[4], argc >= 6 ? argv[5] : nullptr);
    return Usage();
}
