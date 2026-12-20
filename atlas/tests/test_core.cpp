#include "atlas/core/address_db.hpp"
#include "atlas/core/hook_gate.hpp"
#include "atlas/core/hook_site.hpp"
#include "atlas/core/runtime.hpp"
#include "atlas/core/signatures.hpp"
#include "atlas_test.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>

using namespace atlas::core;

namespace
{
    const RuntimeVersion kOG{ 1, 10, 163, 0 };
    const RuntimeVersion kNG{ 1, 10, 984, 0 };

    AddressDatabase LoadSeed()
    {
        AddressDatabase db;
        std::vector<std::string> errors;
        const bool ok = db.LoadFile(std::filesystem::path(ATLAS_DATA_DIR) / "addresses" / "1.10.163.0.tsv", errors);
        CHECK(ok);
        CHECK(errors.empty());
        return db;
    }

    /// Minimal PE32+ with a version resource, written to a temp file.
    std::filesystem::path WritePe(std::uint16_t a, std::uint16_t b, std::uint16_t c, std::uint16_t d)
    {
        std::vector<unsigned char> f(0x400, 0);
        auto put16 = [&](std::size_t o, std::uint32_t v) { f[o] = static_cast<unsigned char>(v); f[o + 1] = static_cast<unsigned char>(v >> 8); };
        auto put32 = [&](std::size_t o, std::uint32_t v) { for (int i = 0; i < 4; ++i) f[o + static_cast<std::size_t>(i)] = static_cast<unsigned char>(v >> (8 * i)); };
        put16(0, 0x5A4D);
        put32(0x3C, 0x80);
        put32(0x80, 0x00004550);
        put16(0x84, 0x8664);
        put16(0x86, 1);          // one section
        put16(0x94, 240);        // optional header size
        put16(0x98, 0x20B);
        const std::size_t sec = 0x98 + 240;
        std::memcpy(&f[sec], ".rsrc", 5);
        put32(sec + 12, 0x1000); // virtual address
        put32(sec + 16, 0x200);  // raw size
        put32(sec + 20, 0x200);  // raw pointer
        put32(0x208, 0xFEEF04BD);
        put32(0x210, static_cast<std::uint32_t>(a) << 16 | b);
        put32(0x214, static_cast<std::uint32_t>(c) << 16 | d);
        const auto path = std::filesystem::temp_directory_path() / "atlas_test_pe.exe";
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(f.data()), static_cast<std::streamsize>(f.size()));
        return path;
    }
}

TEST_CASE("runtime versions parse and classify")
{
    CHECK(RuntimeVersion::Parse("1.10.163") == kOG);
    CHECK(RuntimeVersion::Parse("1.10.163.0") == kOG);
    CHECK(!RuntimeVersion::Parse("1.10").has_value());
    CHECK(!RuntimeVersion::Parse("1.x.163").has_value());
    CHECK(Classify(kOG) == Generation::OldGen);
    CHECK(Classify(kNG) == Generation::NextGen);
    CHECK(Classify(RuntimeVersion{ 1, 10, 138, 0 }) == Generation::Unknown);
    CHECK_EQ(kOG.ToString(), std::string("1.10.163.0"));
}

TEST_CASE("executable version is read from the PE version resource")
{
    const auto v = ReadExecutableVersion(WritePe(1, 10, 163, 0));
    CHECK(v.has_value() && *v == kOG);
    CHECK(!ReadExecutableVersion(std::filesystem::path(ATLAS_DATA_DIR) / "addresses" / "1.10.163.0.tsv").has_value());
}

TEST_CASE("seed database: LookupByID verified (RL-0016) resolves for every purpose; located Singleton never hookable")
{
    const auto db = LoadSeed();
    const auto research = db.Resolve(kOG, "TESForm::LookupByID", Purpose::Research);
    CHECK(research.rva == 0x00152C90u);
    CHECK(db.Resolve(kOG, "TESForm::LookupByID", Purpose::Probe).rva == 0x00152C90u);   // in-game evidence only
    CHECK(!db.Resolve(kOG, "DataHandler::LookupModByName", Purpose::Probe).rva.has_value());   // rejected: never

    CHECK(db.Resolve(kOG, "TESForm::LookupByID", Purpose::Call).rva == 0x00152C90u);   // verified in-game (RL-0016)

    CHECK(db.Resolve(kOG, "TESDataHandler::Singleton", Purpose::Read).rva == 0x058CF080u);   // located (RL-0013)

    // Verified is necessary for a hook but not sufficient: EvaluateHook also needs matching bytes (see the hook-gate tests).
    CHECK(db.Resolve(kOG, "TESForm::LookupByID", Purpose::Hook).rva == 0x00152C90u);
    CHECK_EQ(db.Find(kOG, "TESForm::LookupByID")->status, AddressStatus::Verified);

    const auto hook = db.Resolve(kOG, "TESDataHandler::Singleton", Purpose::Hook);
    CHECK(!hook.rva.has_value());
    CHECK(hook.refusal.find("requires verified") != std::string::npos);
}

TEST_CASE("seed database: the RL-0042 research functions are located, never hookable")
{
    const auto db = LoadSeed();
    int research = 0;
    for (const auto& e : db.Entries())
    {
        if (e.id.rfind("Research.", 0) != 0 && e.id != "BGSSaveLoadGame::SaveGame") continue;
        ++research;
        CHECK(e.runtime == kOG);
        CHECK(e.kind == std::string("function"));
        CHECK_EQ(e.status, AddressStatus::Located);
        CHECK(e.evidence.find("RL-0042") != std::string::npos);
        CHECK(!db.Resolve(kOG, e.id, Purpose::Hook).rva.has_value());
        // 'located' allows Read/Call by policy; no Atlas code resolves these ids (they are research records).
        CHECK(!db.Resolve(kNG, e.id, Purpose::Research).rva.has_value());   // never shared across runtimes
    }
    CHECK_EQ(research, 28);
    CHECK(db.Resolve(kOG, "Research.FormID.LocalToRuntime", Purpose::Research).rva == 0x00131FA0u);
}

TEST_CASE("rejected addresses from the original plugin can never be resolved")
{
    const auto db = LoadSeed();
    const auto r = db.Resolve(kOG, "DataHandler::LookupModByName", Purpose::Research);
    CHECK(!r.rva.has_value());
    CHECK(r.refusal.find("rejected") != std::string::npos);
    // The rejected 0x3C2F90 entry shares an id with the documented one; the documented one wins.
    CHECK_EQ(db.Find(kOG, "TESForm::LookupByID")->rva, 0x00152C90u);
}

TEST_CASE("addresses are never shared between runtime versions")
{
    const auto db = LoadSeed();
    const auto r = db.Resolve(kNG, "TESForm::LookupByID", Purpose::Research);
    CHECK(!r.rva.has_value());
    CHECK(r.refusal.find("another runtime") != std::string::npos);
}

TEST_CASE("only verified entries with evidence can be hooked")
{
    AddressDatabase db;
    std::vector<std::string> errors;
    const std::string text =
        "1.10.163.0\tTest::Hookable\tfunction\t0x1000\tverified\thigh\tFERS profile X\tcallers + runtime trace\n"
        "1.10.163.0\tTest::Located\tfunction\t0x2000\tlocated\tmedium\tFERS profile X\t\n";
    CHECK(db.LoadText(text, "inline", errors));
    CHECK(db.Resolve(kOG, "Test::Hookable", Purpose::Hook).rva == 0x1000u);
    CHECK(!db.Resolve(kOG, "Test::Located", Purpose::Hook).rva.has_value());
    CHECK(db.Resolve(kOG, "Test::Located", Purpose::Call).rva == 0x2000u);
}

TEST_CASE("malformed address files are rejected with precise errors")
{
    AddressDatabase db;
    std::vector<std::string> errors;
    const std::string text =
        "1.10.163.0\tA\tfunction\t0x1000\tverified\thigh\tsrc\t\n"        // verified without evidence
        "1.10.163.0\tB\tfunction\t0x0\tdocumented\tlow\tsrc\tx\n"           // zero address
        "1.10.163.0\tC\tfunction\t0x3000\tguessed\tlow\tsrc\tx\n"           // unknown status
        "1.10.163.0\tD\tfunction\t0x4000\tdocumented\tlow\t\tx\n"           // no source
        "1.10.163.0\tE\tfunction\t0x5000\tdocumented\tlow\tsrc\tx\n"
        "1.10.163.0\tE\tfunction\t0x5004\tdocumented\tlow\tsrc\tx\n"        // duplicate id
        "1.10.163.0\tF\tfunction\n";                                       // too few columns
    CHECK(!db.LoadText(text, "bad.tsv", errors));
    CHECK_EQ(errors.size(), static_cast<std::size_t>(6));
    CHECK(errors[0].find("bad.tsv:1: verified entries need evidence") == 0);
}

TEST_CASE("byte patterns parse, print and match with wildcards")
{
    const auto p = BytePattern::Parse("55 48 89 e5 E8 ?? ?? ?? ?? c3");
    CHECK(p.has_value());
    CHECK_EQ(p->Size(), static_cast<std::size_t>(10));
    CHECK_EQ(p->Wildcards(), static_cast<std::size_t>(4));
    CHECK_EQ(p->ToString(), std::string("55 48 89 E5 E8 ?? ?? ?? ?? C3"));
    const std::uint8_t code[] = { 0x55, 0x48, 0x89, 0xE5, 0xE8, 0x12, 0x34, 0x56, 0x78, 0xC3, 0x90 };
    CHECK(p->MatchesPrefix(code));
    std::uint8_t patched[sizeof code];
    std::copy(std::begin(code), std::end(code), patched);
    patched[0] = 0xE9;   // e.g. someone else's detour already installed
    CHECK(!p->MatchesPrefix(patched));
    CHECK(!p->MatchesPrefix(std::span<const std::uint8_t>(code, 5)));
    CHECK(BytePattern::Parse("488B??05").has_value());
    CHECK(!BytePattern::Parse("?? ??").has_value());
    CHECK(!BytePattern::Parse("4").has_value());
    CHECK(!BytePattern::Parse("ZZ").has_value());
}

TEST_CASE("signature database checks the exact runtime, id and RVA before saying match")
{
    SignatureDatabase db;
    std::vector<std::string> errors;
    CHECK(db.LoadText("runtime\tid\trva\tpattern\tsource\n"
                      "1.10.163.0\tTest::Fn\t0x00001050\t55 48 89 E5 E8 ?? ?? ?? ??\tFERS profile X\n", "sig.tsv", errors));
    const std::uint8_t code[] = { 0x55, 0x48, 0x89, 0xE5, 0xE8, 1, 2, 3, 4 };
    CHECK(db.Check(kOG, "Test::Fn", 0x1050, code) == SignatureCheck::Match);
    CHECK(db.Check(kOG, "Test::Fn", 0x1054, code) == SignatureCheck::RvaMismatch);
    CHECK(db.Check(kNG, "Test::Fn", 0x1050, code) == SignatureCheck::NoSignature);
    CHECK(db.Check(kOG, "Other", 0x1050, code) == SignatureCheck::NoSignature);
    CHECK(db.Check(kOG, "Test::Fn", 0x1050, std::span<const std::uint8_t>(code, 3)) == SignatureCheck::TooFewBytes);
    const std::uint8_t other[] = { 0x48, 0x83, 0xEC, 0x28, 0xE8, 1, 2, 3, 4 };
    CHECK(db.Check(kOG, "Test::Fn", 0x1050, other) == SignatureCheck::Mismatch);
}

TEST_CASE("bytes are read at an RVA through the section table")
{
    // Synthetic PE: one .rsrc section at RVA 0x1000 backed by file offset 0x200 (see WritePe).
    const auto exe = WritePe(1, 10, 163, 0);
    const auto bytes = ReadBytesAtRva(exe, 0x1008, 4);
    CHECK(bytes.has_value());
    CHECK((*bytes)[0] == 0xBD && (*bytes)[1] == 0x04 && (*bytes)[2] == 0xEF && (*bytes)[3] == 0xFE);   // VS_FIXEDFILEINFO signature
    CHECK(!ReadBytesAtRva(exe, 0x0800, 4).has_value());    // not inside any section
    CHECK(!ReadBytesAtRva(exe, 0x11FE, 4).has_value());    // runs past the raw data
}

TEST_CASE("repository signature file loads; LookupByID has the in-game signature (RL-0012)")
{
    SignatureDatabase db;
    std::vector<std::string> errors;
    CHECK(db.LoadFile(std::filesystem::path(ATLAS_DATA_DIR) / "signatures" / "1.10.163.0.tsv", errors));
    CHECK(errors.empty());
    const std::uint8_t observed[] = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x8B,
                                      0xF9, 0x48, 0x8D, 0x0D, 0x88, 0x14, 0x78, 0x05, 0xE8, 0x83, 0xDC, 0x9B, 0x01, 0x48, 0x8B, 0x1D };
    CHECK(db.Check(kOG, "TESForm::LookupByID", 0x00152C90, observed) == SignatureCheck::Match);
}

TEST_CASE("hook gate needs a verified address AND a matching signature")
{
    AddressDatabase addresses;
    SignatureDatabase signatures;
    std::vector<std::string> errors;
    CHECK(addresses.LoadText(
        "1.10.163.0\tTest::Verified\tfunction\t0x1050\tverified\thigh\tFERS + x64dbg\ttrace RL-9999\n"
        "1.10.163.0\tTest::Documented\tfunction\t0x2000\tdocumented\tmedium\tF4SE\t-\n"
        "1.10.163.0\tTest::NoSignature\tfunction\t0x3000\tverified\thigh\tFERS\ttrace\n", "a", errors));
    CHECK(signatures.LoadText(
        "1.10.163.0\tTest::Verified\t0x1050\t55 56 48 83 EC 28\tFERS\n"
        "1.10.163.0\tTest::Documented\t0x2000\t55 48 89 E5\tFERS\n", "s", errors));
    const std::uint8_t good[] = { 0x55, 0x56, 0x48, 0x83, 0xEC, 0x28, 0x90 };
    const std::uint8_t patched[] = { 0xE9, 0x00, 0x00, 0x00, 0x00, 0x28, 0x90 };

    auto d = EvaluateHook(addresses, signatures, kOG, "Test::Verified", good);
    CHECK(d.allowed && d.rva == 0x1050u);

    d = EvaluateHook(addresses, signatures, kOG, "Test::Verified", patched);
    CHECK(!d.allowed && d.reason == "signature: mismatch");

    d = EvaluateHook(addresses, signatures, kOG, "Test::Documented", good);
    CHECK(!d.allowed && d.reason.find("address policy") == 0 && d.reason.find("requires verified") != std::string::npos);

    d = EvaluateHook(addresses, signatures, kOG, "Test::NoSignature", good);
    CHECK(!d.allowed && d.reason == "signature: no signature recorded");

    d = EvaluateHook(addresses, signatures, kNG, "Test::Verified", good);
    CHECK(!d.allowed && d.reason.find("another runtime") != std::string::npos);
}

TEST_CASE("hook gate on the repository seed data: only LookupByID, only on the bytes observed in-game (RL-0016)")
{
    AddressDatabase addresses;
    SignatureDatabase signatures;
    std::vector<std::string> errors;
    CHECK(addresses.LoadFile(std::filesystem::path(ATLAS_DATA_DIR) / "addresses" / "1.10.163.0.tsv", errors));
    CHECK(signatures.LoadFile(std::filesystem::path(ATLAS_DATA_DIR) / "signatures" / "1.10.163.0.tsv", errors));
    const std::uint8_t any[64] = {};
    for (const auto& e : addresses.Entries())
        CHECK(!EvaluateHook(addresses, signatures, e.runtime, e.id, any).allowed);   // no signature matches zero bytes

    // The 32 bytes the in-game probe read at 0x00152C90 (RL-0015/RL-0016 logs).
    std::uint8_t observed[] = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x8B,
                                0xF9, 0x48, 0x8D, 0x0D, 0x88, 0x14, 0x78, 0x05, 0xE8, 0x83, 0xDC, 0x9B, 0x01, 0x48, 0x8B, 0x1D };
    CHECK(EvaluateHook(addresses, signatures, kOG, "TESForm::LookupByID", observed).allowed);
    CHECK(!EvaluateHook(addresses, signatures, kNG, "TESForm::LookupByID", observed).allowed);   // never shared across runtimes
    CHECK(!EvaluateHook(addresses, signatures, kOG, "TESDataHandler::Singleton", observed).allowed);   // located only

    observed[0] = 0xE9;   // another mod's detour at the entry
    const auto patched = EvaluateHook(addresses, signatures, kOG, "TESForm::LookupByID", observed);
    CHECK(!patched.allowed);
    CHECK(patched.reason.find("signature") != std::string::npos);
}

TEST_CASE("repository hook sites: LookupByID steals exactly the reviewed instruction, consistent with address and signature")
{
    HookSiteDatabase sites;
    AddressDatabase addresses;
    SignatureDatabase signatures;
    std::vector<std::string> errors;
    CHECK(sites.LoadFile(std::filesystem::path(ATLAS_DATA_DIR) / "hooksites" / "1.10.163.0.tsv", errors));
    CHECK(addresses.LoadFile(std::filesystem::path(ATLAS_DATA_DIR) / "addresses" / "1.10.163.0.tsv", errors));
    CHECK(signatures.LoadFile(std::filesystem::path(ATLAS_DATA_DIR) / "signatures" / "1.10.163.0.tsv", errors));
    CHECK(errors.empty());
    const auto* site = sites.Find(kOG, "TESForm::LookupByID");
    CHECK(site != nullptr);
    if (!site) return;
    CHECK_EQ(site->rva, 0x00152C90u);
    CHECK_EQ(site->stolen, (std::vector<std::uint8_t>{ 0x48, 0x89, 0x5C, 0x24, 0x08 }));
    CHECK_EQ(addresses.Find(kOG, site->id)->rva, site->rva);
    CHECK_EQ(signatures.Find(kOG, site->id)->rva, site->rva);
    for (std::size_t i = 0; i < site->stolen.size(); ++i) CHECK(!signatures.Find(kOG, site->id)->pattern.IsWildcard(i));
    CHECK(sites.Find(kNG, "TESForm::LookupByID") == nullptr);   // never shared between runtimes
    // Every hook site must name a verified address (a site is not a licence to hook).
    for (const auto& s : sites.Entries()) CHECK(addresses.Resolve(s.runtime, s.id, Purpose::Hook).rva == s.rva);
}

TEST_CASE("hook site files: malformed rows are rejected")
{
    const char* bad[] = {
        "1.10.163.0\tX\t0x1000\t48 89 5C 24 08\n",                 // 4 columns
        "1.10.163.0\tX\t0x1000\t48 89 ?? 24 08\tn\n",              // wildcard
        "1.10.163.0\tX\t0x1000\t48 89 5C 24\tn\n",                 // 4 bytes
        "1.10.163.0\tX\t0x1000\t48 89 5C 24 08 01 02 03 04\tn\n",  // 9 bytes
        "1.10.163.0\tX\t0\t48 89 5C 24 08\tn\n",                   // no rva
        "x\tX\t0x1000\t48 89 5C 24 08\tn\n",                       // bad runtime
    };
    for (const char* row : bad)
    {
        HookSiteDatabase db;
        std::vector<std::string> errors;
        CHECK(!db.LoadText(row, "t", errors));
        CHECK(!errors.empty());
        CHECK(db.Entries().empty());
    }
    HookSiteDatabase db;
    std::vector<std::string> errors;
    CHECK(!db.LoadText("1.10.163.0\tX\t0x1000\t4889 5C2408\tn\n1.10.163.0\tX\t0x1000\t48 89 5C 24 08\tn\n", "t", errors));
    CHECK(errors.size() == 1 && errors[0].find("duplicate") != std::string::npos);
    CHECK_EQ(db.Find(kOG, "X")->stolen.size(), 5u);   // packed hex accepted
}

TEST_CASE("hook planner: exact entry word and stub layout")
{
    const HookSite site{ kOG, "F", 0x152C90, { 0x48, 0x89, 0x5C, 0x24, 0x08 }, "" };
    const auto pattern = *BytePattern::Parse("48 89 5C 24 08 48 89 74 24 18");
    const std::uint8_t bytes[] = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x18 };
    const std::uint64_t entry = 0x140152C90, stub = 0x13FFF0000, detour = 0x7FF812345678;
    const auto plan = PlanEntryHook(site, pattern, entry, bytes, stub, detour);
    CHECK(plan.ok);
    CHECK_EQ(plan.originalWord, 0x74894808245C8948ull);   // 48 89 5C 24 08 48 89 74, little-endian
    const auto rel = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int64_t>(stub) - static_cast<std::int64_t>(entry + 5)));
    const auto word = StoreWord(plan.patchedWord);
    CHECK_EQ(word[0], 0xE9);
    CHECK_EQ(static_cast<std::uint32_t>(plan.patchedWord >> 8), rel);
    CHECK(word[5] == 0x48 && word[6] == 0x89 && word[7] == 0x74);   // untouched: the next instruction
    CHECK_EQ(plan.trampoline, stub + 0x10);
    CHECK_EQ(plan.stubBytes.size(), kStubSize);
    const std::uint8_t jmp[] = { 0xFF, 0x25, 0, 0, 0, 0 };
    CHECK(std::equal(jmp, jmp + 6, plan.stubBytes.begin()));
    CHECK_EQ(LoadWord(std::span<const std::uint8_t>(plan.stubBytes).subspan(6, 8)), detour);
    CHECK(std::equal(bytes, bytes + 5, plan.stubBytes.begin() + 0x10));
    CHECK(std::equal(jmp, jmp + 6, plan.stubBytes.begin() + 0x15));
    CHECK_EQ(LoadWord(std::span<const std::uint8_t>(plan.stubBytes).subspan(0x1B, 8)), entry + 5);

    // A 6-byte steal: the leftover byte becomes int3, the trampoline returns to entry+6.
    const HookSite six{ kOG, "F", 0x152C90, { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48 }, "" };
    const auto plan6 = PlanEntryHook(six, pattern, entry, bytes, stub, detour);
    CHECK(plan6.ok);
    CHECK_EQ(StoreWord(plan6.patchedWord)[5], 0xCC);
    CHECK_EQ(LoadWord(std::span<const std::uint8_t>(plan6.stubBytes).subspan(0x10 + 6 + 6, 8)), entry + 6);
}

TEST_CASE("hook planner: refuses unsafe geometry")
{
    const HookSite site{ kOG, "F", 0x152C90, { 0x48, 0x89, 0x5C, 0x24, 0x08 }, "" };
    const auto pattern = *BytePattern::Parse("48 89 5C 24 08 48 89 74");
    const std::uint8_t good[] = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74 };
    const std::uint8_t patched[] = { 0xE9, 0x11, 0x22, 0x33, 0x44, 0x48, 0x89, 0x74 };
    const std::uint64_t entry = 0x140152C90, stub = 0x13FFF0000, detour = 0x7FF812345678;
    auto refusal = [&](const HookSite& s, const BytePattern& p, std::uint64_t e, std::span<const std::uint8_t> b, std::uint64_t st, std::uint64_t d) {
        const auto plan = PlanEntryHook(s, p, e, b, st, d);
        CHECK(!plan.ok);
        CHECK(plan.patchedWord == 0 && plan.stubBytes.empty());
        return plan.refusal;
    };
    CHECK(refusal(site, pattern, entry + 4, good, stub, detour).find("aligned") != std::string::npos);
    CHECK(refusal(site, pattern, entry, patched, stub, detour).find("stolen bytes") != std::string::npos);
    CHECK(refusal(site, pattern, entry, std::span<const std::uint8_t>(good, 6), stub, detour).find("fewer than 8") != std::string::npos);
    CHECK(refusal(site, *BytePattern::Parse("48 89 ?? 24 08"), entry, good, stub, detour).find("does not pin stolen byte +2") != std::string::npos);
    CHECK(refusal(site, *BytePattern::Parse("48 89 5C"), entry, good, stub, detour).find("does not pin stolen byte +3") != std::string::npos);
    CHECK(PlanEntryHook(site, pattern, entry, good, entry + 0x7FFFFFF0ull, detour).ok);   // rel32 = 0x7FFFFFEB: still in range
    CHECK(refusal(site, pattern, entry, good, entry + 0x80000010ull, detour).find("rel32") != std::string::npos);
    CHECK(refusal(site, pattern, entry, good, entry - 0x80000010ull, detour).find("rel32") != std::string::npos);
    CHECK(refusal(site, pattern, entry, good, stub + 8, detour).find("16-byte") != std::string::npos);
    CHECK(refusal(site, pattern, entry, good, stub, 0).find("detour") != std::string::npos);
    const HookSite four{ kOG, "F", 0x152C90, { 0x48, 0x89, 0x5C, 0x24 }, "" };
    CHECK(refusal(four, pattern, entry, good, stub, detour).find("5 to 8") != std::string::npos);
}

TEST_MAIN("Atlas.Core")
