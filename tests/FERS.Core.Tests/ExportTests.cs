using FERS.Core.Data;
using FERS.Core.Export;
using FERS.Core.Systems;
using Xunit;

namespace FERS.Core.Tests;

public class ExportTests
{
    private static readonly string[] Headers = { "Entry", "Detail" };

    private static readonly IReadOnlyList<string>[] Rows =
    {
        new[] { "0x140001000", "a | b" },
        new[] { "0x140002000", "line one\nline two, \"quoted\"\tx" }
    };

    [Fact]
    public void Markdown_escapes_pipes_and_flattens_lines()
    {
        var md = TableExport.Format("Engine · MemberList", Headers, Rows, TableFormat.Markdown);
        Assert.StartsWith("## Engine · MemberList\n\n| Entry | Detail |\n|---|---|\n", md);
        Assert.Contains("| 0x140001000 | a \\| b |\n", md);
        Assert.Contains("| 0x140002000 | line one line two, \"quoted\"\tx |\n", md);
    }

    [Fact]
    public void Tsv_has_one_line_per_row_and_no_inner_tabs()
    {
        var tsv = TableExport.Format(null, Headers, Rows, TableFormat.Tsv);
        var lines = tsv.TrimEnd('\n').Split('\n');
        Assert.Equal(3, lines.Length);
        Assert.Equal("Entry\tDetail", lines[0]);
        Assert.Equal("0x140002000\tline one line two, \"quoted\" x", lines[2]);
    }

    [Fact]
    public void Csv_quotes_fields_that_need_it_and_pads_short_rows()
    {
        var csv = TableExport.Format(null, Headers, new IReadOnlyList<string>[] { new[] { "a" }, Rows[1] }, TableFormat.Csv);
        Assert.Contains("a,\r\n", csv);
        Assert.Contains("0x140002000,\"line one\nline two, \"\"quoted\"\"\tx\"\r\n", csv);
    }

    [Theory]
    [InlineData("x.md", TableFormat.Markdown)]
    [InlineData("x.TSV", TableFormat.Tsv)]
    [InlineData("x.csv", TableFormat.Csv)]
    [InlineData("x", TableFormat.Markdown)]
    public void Format_follows_the_file_extension(string path, TableFormat expected) =>
        Assert.Equal(expected, TableExport.FromExtension(path));

    [Fact]
    public void Engine_systems_report_has_a_summary_and_each_subsystem()
    {
        var function = new FunctionSummary { Id = 1, Entry = 0x140152C90, Rva = 0x152C90, Name = "FUN_140152c90" };
        var member = new SubsystemMember(function, 4.5, "Strong", true,
            new[] { new Evidence("string", "\"GetFormFromFile\"", 2), new Evidence("call", new string('x', 400), 1) });
        var sections = new[]
        {
            new SubsystemSection("forms", "Forms", "Form lookup and IDs", new SubsystemCount("forms", 1, 2, 3, 7), new[] { member }),
            new SubsystemSection("audio", "Audio", "", null, Array.Empty<SubsystemMember>())
        };
        var md = EngineSystemsReport.ToMarkdown("Fallout 4 Old Gen 1.10.163.0", sections, true, false, 200, "2026-12-17T10:00:00Z");

        Assert.StartsWith("# Engine systems: Fallout 4 Old Gen 1.10.163.0\n", md);
        Assert.Contains("- Filters: primary subsystem only, inferred excluded\n", md);
        Assert.Contains("| Forms | 6 | 1 | 2 | 3 | 7 |\n", md);
        Assert.Contains("| Audio | 0 | 0 | 0 | 0 | 0 |\n", md);
        Assert.Contains("## Forms\n\nForm lookup and IDs\n\n| Entry | RVA | Function | Level | Score | Primary | Evidence |\n", md);
        Assert.Contains("| FUN_140152c90 | Strong | 4.5 | yes | string: \"GetFormFromFile\"; call: xxx", md);
        Assert.Contains("## Audio\n\nNo functions under these filters.\n", md);
        Assert.True(EngineSystemsReport.EvidenceText(member.Evidence).Length <= 300);
    }
}
