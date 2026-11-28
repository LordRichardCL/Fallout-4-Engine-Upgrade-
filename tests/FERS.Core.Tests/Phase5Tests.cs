using FERS.Core.Atlas;
using FERS.Core.Data;
using Xunit;

namespace FERS.Core.Tests;

/// <summary>Phase 5: Atlas research support, against a real Ghidra export of tests/TestTarget.</summary>
public class AtlasAddressTests : IDisposable
{
    private const string Runtime = "1.10.163.0";
    private readonly TempDir _tmp = new();
    private readonly FersDatabase _db;

    public AtlasAddressTests()
    {
        _db = new FersDatabase(_tmp.Combine("fers.db"));
        ExportImporter.Import(Fixtures.ExportDir, _db);
    }

    public void Dispose() => _tmp.Dispose();

    private static IReadOnlyList<AtlasAddressEntry> Parse(params string[] rows)
    {
        var (entries, errors) = AtlasAddressFile.Parse(AtlasAddressFile.Header + "\n" + string.Join("\n", rows), "test.tsv");
        Assert.Empty(errors);
        return entries;
    }

    private static string Row(string id, string kind, long rva, string status = "documented", string runtime = Runtime) =>
        $"{runtime}\t{id}\t{kind}\t0x{rva:X8}\t{status}\tmedium\ttest source\ttest evidence";

    private AddressCheck Check(string row) =>
        Assert.Single(AddressVerifier.Verify(_db, Parse(row), Runtime, "315748D38D659E5F", "fers_test_target"));

    [Fact]
    public void Repository_seed_file_parses()
    {
        var dir = AtlasAddressFile.FindAddressDirectory(AppContext.BaseDirectory);
        Assert.NotNull(dir);
        var (entries, errors) = AtlasAddressFile.Parse(File.ReadAllText(Path.Combine(dir!, "1.10.163.0.tsv")), "1.10.163.0.tsv");
        Assert.Empty(errors);
        Assert.Contains(entries, e => e.Id == "TESForm::LookupByID" && e.Rva == 0x00152C90 && e.Status == AtlasStatus.Documented);
        Assert.Equal(3, entries.Count(e => e.Status == AtlasStatus.Rejected));
    }

    [Fact]
    public void Function_entry_with_callers_is_located_and_a_row_is_suggested()
    {
        var c = Check(Row("Test::RegisterArchive", "function", 0x1050));
        Assert.Equal(VerificationOutcome.Located, c.Outcome);
        Assert.Contains(c.Cues, x => x.Contains("1 distinct caller"));
        Assert.Contains(c.Cues, x => x.StartsWith("Ghidra signature:"));
        Assert.NotNull(c.SuggestedRow);
        var suggested = Assert.Single(AtlasAddressFile.Parse(c.SuggestedRow!, "s").Entries);
        Assert.Equal(AtlasStatus.Located, suggested.Status);
        Assert.Equal(0x1050, suggested.Rva);
        Assert.Contains("FERS profile fers_test_target", suggested.Source);
        Assert.Contains("Previously documented by: test source", suggested.Evidence);
    }

    [Fact]
    public void Method_reached_only_through_a_vtable_is_located_by_its_data_pointer()
    {
        var c = Check(Row("Test::DoubleIt", "function", 0x1080));
        Assert.Equal(VerificationOutcome.Located, c.Outcome);
        Assert.Contains(c.Cues, x => x.Contains("pointer(s) to it"));
    }

    [Fact]
    public void Address_in_the_middle_of_a_function_is_a_mismatch()
    {
        var c = Check(Row("Test::Mid", "function", 0x1054));
        Assert.Equal(VerificationOutcome.Mismatch, c.Outcome);
        Assert.Contains("inside register_archive (+0x4)", c.Summary);
        Assert.Null(c.SuggestedRow);
    }

    [Fact]
    public void Missing_function_is_not_found()
    {
        Assert.Equal(VerificationOutcome.NotFound, Check(Row("Test::Nothing", "function", 0x0F0000)).Outcome);
    }

    [Fact]
    public void Global_with_reads_and_writes_is_located()
    {
        var c = Check(Row("Test::LastResult", "global", 0x37058));
        Assert.Equal(VerificationOutcome.Located, c.Outcome);
        Assert.Contains(c.Cues, x => x.StartsWith("in block .bss") || x.StartsWith("in block .data"));
        Assert.Contains(c.Cues, x => x.Contains("read/write") && x.Contains("from 1 function"));
    }

    [Fact]
    public void Global_pointing_into_code_is_a_mismatch()
    {
        Assert.Equal(VerificationOutcome.Mismatch, Check(Row("Test::NotData", "global", 0x1050)).Outcome);
    }

    [Fact]
    public void Global_outside_every_block_is_not_found()
    {
        Assert.Equal(VerificationOutcome.NotFound, Check(Row("Test::Far", "global", 0x7000000)).Outcome);
    }

    [Fact]
    public void Other_runtimes_and_rejected_entries_are_never_checked()
    {
        Assert.Equal(VerificationOutcome.Skipped, Check(Row("Test::NG", "function", 0x1050, runtime: "1.10.984.0")).Outcome);
        Assert.Equal(VerificationOutcome.Skipped, Check(Row("Test::Bad", "function", 0x1050, status: "rejected")).Outcome);
        var noVersion = Assert.Single(AddressVerifier.Verify(_db, Parse(Row("X", "function", 0x1050)), null, "AB", "p"));
        Assert.Equal(VerificationOutcome.Skipped, noVersion.Outcome);
        Assert.Contains("no runtime version", noVersion.Summary);
    }

    [Fact]
    public void Verified_entries_are_checked_but_never_get_a_suggestion()
    {
        var c = Check(Row("Test::Verified", "function", 0x1050, status: "verified"));
        Assert.Equal(VerificationOutcome.Located, c.Outcome);
        Assert.Null(c.SuggestedRow);
    }

    [Fact]
    public void Runtime_versions_normalize()
    {
        Assert.Equal("1.10.163.0", AtlasAddressFile.NormalizeRuntime("1.10.163"));
        Assert.Equal("1.10.163.0", AtlasAddressFile.NormalizeRuntime("1.10.163.0"));
        Assert.Null(AtlasAddressFile.NormalizeRuntime("1.10"));
        Assert.Null(AtlasAddressFile.NormalizeRuntime("1.x.163"));
    }

    [Fact]
    public void Malformed_rows_are_reported()
    {
        var (entries, errors) = AtlasAddressFile.Parse(
            "1.10.163.0\tA\tfunction\t0x0\tdocumented\tlow\ts\te\n1.10.163.0\tB\tfunction\t0x10\tguessed\tlow\ts\te\nshort\trow\n", "bad.tsv");
        Assert.Empty(entries);
        Assert.Equal(3, errors.Count);
        Assert.StartsWith("bad.tsv:1: bad or zero rva", errors[0]);
    }

    [Fact]
    public void Suggestion_file_contains_only_located_documented_rows()
    {
        var checks = AddressVerifier.Verify(_db, Parse(
            Row("A", "function", 0x1050), Row("B", "function", 0x1054), Row("C", "global", 0x37058)), Runtime, "AB", "p");
        var file = AddressVerifier.ToSuggestionFile(checks, "p");
        var (entries, errors) = AtlasAddressFile.Parse(file, "suggested.tsv");
        Assert.Empty(errors);
        Assert.Equal(new[] { "A", "C" }, entries.Select(e => e.Id));
        Assert.All(entries, e => Assert.Equal(AtlasStatus.Located, e.Status));
        Assert.Contains("never suggests 'verified'", file);
    }
}

public class FormIdPatternTests : IDisposable
{
    private readonly TempDir _tmp = new();
    private readonly FersDatabase _db;

    public FormIdPatternTests()
    {
        _db = new FersDatabase(_tmp.Combine("fers.db"));
        ExportImporter.Import(Fixtures.ExportDir, _db);
    }

    public void Dispose() => _tmp.Dispose();

    [Fact]
    public void FormId_functions_rank_first_with_their_evidence()
    {
        var result = FormIdPatternFinder.Scan(_db);
        Assert.Equal(10, result.FunctionsScanned);
        Assert.Equal(new[] { "make_form_id", "plugin_index_of" }, result.Candidates.Take(2).Select(c => c.Name));

        var make = result.Candidates[0];
        Assert.Equal(9, make.Score);
        Assert.Equal("light-prefix", make.Patterns[0]);   // highest weight first
        Assert.Contains("light-compare", make.Patterns);
        Assert.Contains("local-mask", make.Patterns);
        Assert.Contains(make.Hits, h => h.Instruction == "ADD EAX,0xfe000000");

        var index = result.Candidates[1];
        Assert.Equal(4, index.Score);
        Assert.Equal(new[] { "light-compare", "index-extract", "light-index" }, index.Patterns);
        Assert.Contains(index.Hits, h => h.Instruction == "SHR EAX,0x18" && h.Address == 0x140001166);
    }

    [Fact]
    public void Unrelated_functions_are_not_reported()
    {
        var names = FormIdPatternFinder.Scan(_db).Candidates.Select(c => c.Name).ToList();
        Assert.DoesNotContain("archive_checksum", names);
        Assert.DoesNotContain("double_it", names);
        Assert.DoesNotContain("register_archive", names);
    }

    [Fact]
    public void Minimum_score_filters()
    {
        Assert.Single(FormIdPatternFinder.Scan(_db, minimumScore: 5).Candidates);
    }

    [Theory]
    [InlineData("MOV AL,byte ptr [RCX + 0x370]", "tesfile-index")]
    [InlineData("MOVZX EAX,word ptr [RBX + 0x372]", "tesfile-index")]
    [InlineData("MOV RAX,qword ptr [RDI + 0xfc0]", "datahandler-files")]
    [InlineData("CMP R8D,0xfd", "full-limit")]
    [InlineData("AND EAX,0xff000000", "runtime-prefix")]
    [InlineData("SHR R9D,0x18", "index-extract")]
    public void Patterns_match_engine_style_instructions(string instruction, string expected)
    {
        Assert.Contains(FormIdPatternFinder.Patterns, p => p.Id == expected && p.Regex.IsMatch(instruction));
    }

    [Theory]
    [InlineData("SHR EAX,0x8")]
    [InlineData("CMP EAX,0xfe00")]
    [InlineData("MOV AL,byte ptr [RCX + 0x3700]")]
    [InlineData("AND EAX,0xfffff")]
    public void Near_misses_do_not_match(string instruction)
    {
        Assert.DoesNotContain(FormIdPatternFinder.Patterns, p => p.Regex.IsMatch(instruction));
    }
}
