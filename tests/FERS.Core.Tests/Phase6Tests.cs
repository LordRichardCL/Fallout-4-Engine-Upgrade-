using System.Text.Json;
using FERS.Core.Assembly;
using FERS.Core.Atlas;
using FERS.Core.Data;
using Xunit;

namespace FERS.Core.Tests;

/// <summary>Phase 6: findings export and byte signatures, against a real Ghidra export of tests/TestTarget.</summary>
public class SignatureTests : IDisposable
{
    private readonly TempDir _tmp = new();
    private readonly FersDatabase _db;
    private readonly CodeIndex _index;

    public SignatureTests()
    {
        _db = new FersDatabase(_tmp.Combine("fers.db"));
        ExportImporter.Import(Fixtures.ExportDir, _db);
        _index = CodeIndex.Build(_db);
    }

    public void Dispose() => _tmp.Dispose();

    private long Id(long entry) => _db.FindByEntry(entry)!.Id;

    private IReadOnlyList<Instruction> Instructions(long entry) => AssemblyListing.Parse(_db.GetDetail(Id(entry))!.Assembly);

    [Fact]
    public void Call_displacements_are_wildcarded_exactly()
    {
        var call = Instructions(Fixtures.RegisterArchive).First(i => i.IsCall && i.DirectTarget == Fixtures.ArchiveChecksum);
        var masked = SignatureGenerator.Mask(call, Fixtures.ImageBase, Fixtures.ImageBase + 0x100000);
        Assert.Equal(call.Bytes[0], masked[0]);                 // E8 opcode stays
        Assert.All(masked.Skip(1), b => Assert.Null(b));        // rel32 wildcarded
        Assert.Equal(5, masked.Length);
    }

    [Fact]
    public void Rip_relative_operands_are_wildcarded_and_other_bytes_kept()
    {
        var lea = Instructions(Fixtures.RegisterArchive).First(i => i.Mnemonic == "LEA" && i.Text.Contains("[0x14002a000]", StringComparison.OrdinalIgnoreCase));
        var masked = SignatureGenerator.Mask(lea, Fixtures.ImageBase, Fixtures.ImageBase + 0x100000);
        Assert.Equal(4, masked.Count(b => b is null));
        Assert.Equal(lea.Bytes.Take(3).Select(b => (byte?)b), masked.Take(3));  // REX + opcode + ModRM kept
    }

    [Fact]
    public void Instructions_without_addresses_are_untouched()
    {
        var push = Instructions(Fixtures.RegisterArchive)[0];
        Assert.Equal(push.Bytes.Select(b => (byte?)b), SignatureGenerator.Mask(push, Fixtures.ImageBase, Fixtures.ImageBase + 0x100000));
    }

    [Fact]
    public void Signature_is_unique_and_matches_at_the_entry()
    {
        var sig = SignatureGenerator.ForFunction(_db, _index, Id(Fixtures.RegisterArchive));
        Assert.True(sig.Unique, sig.Problem);
        Assert.Null(sig.Problem);
        Assert.True(sig.Length >= 16);
        Assert.True(sig.Wildcards >= 4);
        Assert.Equal(new[] { Fixtures.RegisterArchive }, _index.FindAll(sig.Bytes, 10));
        Assert.StartsWith("55 ", sig.Pattern);   // PUSH RBP
    }

    [Fact]
    public void Short_unique_function_gets_its_whole_body()
    {
        var sig = SignatureGenerator.ForFunction(_db, _index, Id(0x140001080));   // double_it: 9 bytes
        Assert.True(sig.Unique, sig.Problem);
        Assert.Equal(9, sig.Length);
    }

    [Fact]
    public void Common_prologue_alone_is_reported_as_not_unique()
    {
        // archive_checksum starts with PUSH RBP; MOV RBP,RSP (55 48 89 E5), shared by five other functions.
        var sig = SignatureGenerator.ForFunction(_db, _index, Id(Fixtures.ArchiveChecksum), minLength: 1, maxLength: 4);
        Assert.Equal("55 48 89 E5", sig.Pattern);
        Assert.False(sig.Unique);
        Assert.Contains("not unique within 4 bytes", sig.Problem);
        Assert.True(sig.MatchCount >= 2);
    }
}

public class FindingsExportTests : IDisposable
{
    private const string Runtime = "1.10.163.0";
    private const string Sha = "315748D38D659E5F59664F6CE76E2C4AB3910B2205D168F8327DF7A4794538A5";
    private readonly TempDir _tmp = new();
    private readonly FersDatabase _db;

    public FindingsExportTests()
    {
        _db = new FersDatabase(_tmp.Combine("fers.db"));
        ExportImporter.Import(Fixtures.ExportDir, _db);
        _db.SaveAnnotation(new Annotation
        {
            Entry = Fixtures.RegisterArchive, UserName = "Test::RegisterArchive", Status = ResearchStatuses.Confirmed,
            Tags = "archive", Notes = "Registers an archive by name."
        });
        _db.SaveAnnotation(new Annotation { Entry = 0x140001180, UserName = "Test::MakeFormId", Status = ResearchStatuses.Hypothesis });
        _db.SaveAnnotation(new Annotation { Entry = Fixtures.Main, Comment = "no status: never exported" });
    }

    public void Dispose() => _tmp.Dispose();

    private FindingsResult Collect(bool hypotheses = false, string? runtime = Runtime) =>
        FindingsExporter.Collect(_db, runtime, Sha, "fers_test_target", new FindingsOptions { IncludeHypotheses = hypotheses });

    [Fact]
    public void Confirmed_records_carry_every_rule_10_field()
    {
        var r = Assert.Single(Collect().Records);
        Assert.Equal("Test::RegisterArchive", r.Identifier);
        Assert.Equal("register_archive", r.GhidraName);
        Assert.Equal(Runtime, r.Runtime);
        Assert.Equal("0x140001050", r.Va);
        Assert.Equal("0x00001050", r.Rva);
        Assert.Contains("register_archive", r.Signature);
        Assert.NotNull(r.CallingConvention);
        Assert.Single(r.Parameters);
        Assert.NotNull(r.ReturnType);
        Assert.Contains(r.ReferencedStructures, s => s.StartsWith("string \"FERS_TEST: registering archive"));
        Assert.Equal(1, r.CallerCount);
        Assert.Equal("main", Assert.Single(r.Callers).Name);
        Assert.Contains(r.Callees, c => c.Name == "archive_checksum");
        Assert.Contains("FERS static analysis (Ghidra 11.4.2)", r.VerificationMethod);
        Assert.Contains("not runtime-verified", r.VerificationMethod);
        Assert.Equal("located", r.AddressStatus);
        Assert.StartsWith("medium", r.Confidence);
        Assert.NotNull(r.BytePattern);
        Assert.Equal("archive", r.Tags);
    }

    [Fact]
    public void Hypotheses_are_records_only_never_address_rows()
    {
        var result = Collect(hypotheses: true);
        Assert.Equal(2, result.Records.Count);
        var h = result.Records.Single(r => r.Identifier == "Test::MakeFormId");
        Assert.Equal("not exported (hypothesis)", h.AddressStatus);
        Assert.StartsWith("low", h.Confidence);
        var rows = AtlasAddressFile.Parse(FindingsExporter.ToAddressRows(result), "rows").Entries;
        Assert.Equal("Test::RegisterArchive", Assert.Single(rows).Id);
    }

    [Fact]
    public void Address_rows_are_located_and_parse_as_atlas_rows()
    {
        var (entries, errors) = AtlasAddressFile.Parse(FindingsExporter.ToAddressRows(Collect()), "rows");
        Assert.Empty(errors);
        var e = Assert.Single(entries);
        Assert.Equal(AtlasStatus.Located, e.Status);
        Assert.Equal(0x1050, e.Rva);
        Assert.Contains("SHA-256 315748D38D65", e.Source);
        Assert.DoesNotContain("verified", FindingsExporter.ToAddressRows(Collect()).Split('\n').Where(l => !l.StartsWith('#')).Aggregate("", (a, b) => a + b));
    }

    [Fact]
    public void Signature_rows_match_the_function_bytes()
    {
        var result = Collect();
        var line = FindingsExporter.ToSignatureRows(result).Split('\n').Single(l => l.StartsWith(Runtime));
        var cols = line.Split('\t');
        Assert.Equal("Test::RegisterArchive", cols[1]);
        Assert.Equal("0x00001050", cols[2]);
        var pattern = InstructionSearch.ParseBytePattern(cols[3]);
        var instructions = AssemblyListing.Parse(_db.GetDetail(_db.FindByEntry(Fixtures.RegisterArchive)!.Id)!.Assembly);
        Assert.Contains(InstructionSearch.MatchBytes(instructions, pattern), m => m.Address == Fixtures.RegisterArchive);
    }

    [Fact]
    public void Markdown_and_json_outputs()
    {
        var result = Collect(hypotheses: true);
        var md = FindingsExporter.ToMarkdown(result);
        Assert.Contains("## Test::RegisterArchive (RVA 0x00001050)", md);
        Assert.Contains("| Known callers | 1 function(s): `main` 0x1400010B0 |", md);
        Assert.Contains("| Verification method |", md);
        Assert.Contains("| Research status / address status | Hypothesis / not exported (hypothesis) |", md);

        using var doc = JsonDocument.Parse(FindingsExporter.ToJson(result));
        Assert.Equal("fers-atlas-findings", doc.RootElement.GetProperty("format").GetString());
        Assert.Equal(2, doc.RootElement.GetProperty("records").GetArrayLength());
        Assert.Equal("0x00001050", doc.RootElement.GetProperty("records")[0].GetProperty("rva").GetString());
    }

    [Fact]
    public void Missing_runtime_exports_records_but_no_address_rows()
    {
        var result = Collect(runtime: null);
        Assert.Single(result.Records);
        Assert.Contains(result.Warnings, w => w.Contains("no runtime version"));
        Assert.Empty(AtlasAddressFile.Parse(FindingsExporter.ToAddressRows(result), "rows").Entries);
    }

    [Fact]
    public void Nothing_annotated_gives_a_clear_warning()
    {
        using var tmp = new TempDir();
        var db = new FersDatabase(tmp.Combine("x.db"));
        ExportImporter.Import(Fixtures.ExportDir, db);
        var result = FindingsExporter.Collect(db, Runtime, Sha, "p", new FindingsOptions());
        Assert.Empty(result.Records);
        Assert.Contains(result.Warnings, w => w.Contains("Mark functions in the Function Explorer"));
    }
}
