using FERS.Core.Assembly;
using FERS.Core.Atlas;
using FERS.Core.Data;
using Xunit;

namespace FERS.Core.Tests;

public class WMeasurementTests : IDisposable
{
    private readonly TempDir _tmp = new();

    public void Dispose() => _tmp.Dispose();

    private static (long, long, string, IReadOnlyList<Instruction>) Fn(long id, long entry, string name, params string[] texts) =>
        (id, entry, name, texts.Select((t, i) => new Instruction(entry + i * 4, new byte[] { 0x90 }, t)).ToList());

    [Fact]
    public void Counts_sites_and_distinct_functions_per_pattern_and_ranks_id_handlers()
    {
        var result = WMeasurement.Run(new[]
        {
            Fn(1, 0x140001000, "split_id", "SHR EAX,0x18", "AND ECX,0xffffff", "SHR R8D,0x18"),
            Fn(2, 0x140002000, "colour", "SHR EAX,0x18"),                        // one ID pattern: a lead, not a candidate
            Fn(3, 0x140003000, "form_field", "MOV EAX,dword ptr [RCX + 0x14]"),
            Fn(4, 0x140004000, "nothing", "MOV EAX,ECX", "RET"),
            Fn(5, 0x140005000, "refid", "AND EAX,0x3fffff", "SHR EDX,0x16"),
        });

        Assert.Equal(5, result.FunctionsScanned);
        Assert.Equal(4, result.Functions.Count);   // "nothing" has no hit
        var shr = result.Totals.Single(t => t.Id == "shr-24");
        Assert.Equal(2, shr.Functions);
        Assert.Equal(3, shr.Sites);
        Assert.Equal(1, result.Totals.Single(t => t.Id == "local-mask").Functions);
        Assert.Equal(1, result.Totals.Single(t => t.Id == "form-id-field").Sites);
        Assert.Equal(1, result.Totals.Single(t => t.Id == "refid-mask").Functions);
        Assert.Equal(1, result.Totals.Single(t => t.Id == "refid-shift").Functions);

        var candidate = Assert.Single(result.IdHandlerCandidates());
        Assert.Equal("split_id", candidate.Name);
        Assert.Equal(2, candidate.IdPatterns);
        Assert.Equal("local-mask x1, shr-24 x2", candidate.PatternsText);
    }

    [Theory]
    [InlineData("SHR EAX,0x18", "shr-24")]
    [InlineData("SHR R11D,0x18", "shr-24")]
    [InlineData("SAR EDX,0x18", "sar-24")]
    [InlineData("MOVZX EAX,byte ptr [RBX + 0x17]", "top-byte-read")]
    [InlineData("AND EAX,0xffffff", "local-mask")]
    [InlineData("SHL ECX,0x18", "shl-24")]
    [InlineData("OR EAX,0xff000000", "index-mask")]
    [InlineData("ADD EAX,0xfe000000", "light-prefix")]
    [InlineData("MOVZX EAX,byte ptr [RCX + 0x370]", "tesfile-index")]
    [InlineData("MOV EDX,dword ptr [RSI + 0x14]", "form-id-field")]
    [InlineData("MOV dword ptr [R12 + 0x14],EAX", "form-id-field")]
    [InlineData("MOV RAX,qword ptr [RAX + RCX*0x8 + 0xfc0]", "files-array")]
    [InlineData("MOV RAX,qword ptr [RDI + 0xfc0]", "files-array")]
    [InlineData("MOV RAX,qword ptr [RDI + 0xfd8]", "small-files-array")]
    [InlineData("AND EAX,0x3fffff", "refid-mask")]
    [InlineData("SHR EAX,0x16", "refid-shift")]
    [InlineData("TEST EAX,0xc00000", "refid-type")]
    public void Patterns_match_engine_style_instructions(string instruction, string expected)
    {
        Assert.Contains(WMeasurement.Patterns, p => p.Id == expected && p.Regex.IsMatch(instruction));
    }

    [Theory]
    [InlineData("SHR RAX,0x18")]                          // 64-bit shift: not a 32-bit form ID
    [InlineData("SHR EAX,0x8")]
    [InlineData("AND EAX,0xfffffff")]
    [InlineData("MOV EAX,dword ptr [RCX + 0x140]")]
    [InlineData("MOV RAX,qword ptr [RDI + 0xfc08]")]
    [InlineData("MOV EAX,dword ptr [RSP + 0x14]")]          // stack locals, not object fields
    [InlineData("MOV dword ptr [RBP + 0x14],ECX")]
    [InlineData("MOVZX EAX,byte ptr [RSP + 0x17]")]
    [InlineData("MOV RAX,qword ptr [RSP + 0xfc0]")]
    [InlineData("MOVZX EAX,byte ptr [RBP + 0x370]")]
    public void Near_misses_do_not_match(string instruction)
    {
        Assert.DoesNotContain(WMeasurement.Patterns, p => p.Regex.IsMatch(instruction));
    }

    [Fact]
    public void Report_lists_totals_candidates_and_functions()
    {
        var result = WMeasurement.Run(new[] { Fn(1, 0x140001000, "split_id", "SHR EAX,0x18", "AND ECX,0xffffff") });
        var text = WMeasurement.Report(result, "Test profile");
        Assert.Contains("# W measurement (docs/atlas/RESEARCH_TASKS_W.md): Test profile", text);
        Assert.Contains("W-1\tshr-24\t1\t1\t", text);
        Assert.Contains("# ID-handler candidates (2 or more distinct ID patterns): 1", text);
        Assert.Contains("\tsplit_id\t2\t2\tlocal-mask x1, shr-24 x1", text);
    }

    [Fact]
    public void Runs_on_a_real_profile()
    {
        var db = new FersDatabase(_tmp.Combine("fers.db"));
        ExportImporter.Import(Fixtures.ExportDir, db);
        var result = WMeasurement.Run(db);
        Assert.Equal(11, result.FunctionsScanned);
        Assert.Contains(result.Functions, f => f.Name == "plugin_index_of" && f.SitesByPattern.ContainsKey("shr-24"));
        Assert.Contains(result.IdHandlerCandidates(), f => f.Name == "make_form_id");
    }
}
