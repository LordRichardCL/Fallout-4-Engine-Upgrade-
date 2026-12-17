using System.Globalization;
using System.Text;
using FERS.Core.Data;
using FERS.Core.Systems;

namespace FERS.Core.Export;

public enum TableFormat
{
    Markdown,
    Tsv,
    Csv
}

/// <summary>Turns a table shown in FERS (headers plus rows of text) into Markdown, TSV or CSV for sharing.</summary>
public static class TableExport
{
    public static TableFormat FromExtension(string path) => Path.GetExtension(path).ToLowerInvariant() switch
    {
        ".tsv" or ".txt" => TableFormat.Tsv,
        ".csv" => TableFormat.Csv,
        _ => TableFormat.Markdown
    };

    public static string Format(string? title, IReadOnlyList<string> headers, IEnumerable<IReadOnlyList<string>> rows, TableFormat format)
    {
        var sb = new StringBuilder();
        switch (format)
        {
            case TableFormat.Markdown:
                if (!string.IsNullOrWhiteSpace(title)) sb.Append("## ").Append(OneLine(title)).Append("\n\n");
                AppendMarkdownTable(sb, headers, rows);
                break;
            case TableFormat.Tsv:
                sb.Append(string.Join('\t', headers.Select(Tsv))).Append('\n');
                foreach (var row in rows) sb.Append(string.Join('\t', Pad(row, headers.Count).Select(Tsv))).Append('\n');
                break;
            case TableFormat.Csv:
                sb.Append(string.Join(',', headers.Select(Csv))).Append("\r\n");
                foreach (var row in rows) sb.Append(string.Join(',', Pad(row, headers.Count).Select(Csv))).Append("\r\n");
                break;
        }
        return sb.ToString();
    }

    public static void AppendMarkdownTable(StringBuilder sb, IReadOnlyList<string> headers, IEnumerable<IReadOnlyList<string>> rows)
    {
        sb.Append("| ").Append(string.Join(" | ", headers.Select(Md))).Append(" |\n");
        sb.Append('|').Append(string.Concat(headers.Select(_ => "---|"))).Append('\n');
        foreach (var row in rows) sb.Append("| ").Append(string.Join(" | ", Pad(row, headers.Count).Select(Md))).Append(" |\n");
    }

    private static IEnumerable<string> Pad(IReadOnlyList<string> row, int count) =>
        Enumerable.Range(0, count).Select(i => i < row.Count ? row[i] ?? "" : "");

    private static string OneLine(string s) => s.Replace("\r\n", " ").Replace('\n', ' ').Replace('\r', ' ');

    private static string Md(string s)
    {
        var text = OneLine(s).Replace("|", "\\|");
        return text.Length == 0 ? " " : text;
    }

    private static string Tsv(string s) => OneLine(s).Replace('\t', ' ');

    private static string Csv(string s) =>
        s.IndexOfAny(new[] { ',', '"', '\n', '\r' }) >= 0 ? "\"" + s.Replace("\"", "\"\"") + "\"" : s;
}

/// <summary>One subsystem of the Engine Systems view, with the members listed under the current filters.</summary>
public sealed record SubsystemSection(string Id, string Name, string Description, SubsystemCount? Count, IReadOnlyList<SubsystemMember> Members);

/// <summary>The whole Engine Systems view as one Markdown document.</summary>
public static class EngineSystemsReport
{
    public const int DefaultMembersPerSubsystem = 200;
    private const int MaxEvidenceText = 300;

    public static string ToMarkdown(string profile, IReadOnlyList<SubsystemSection> sections, bool primaryOnly, bool includeInferred,
                                    int membersPerSubsystem, string? classifiedUtc)
    {
        var sb = new StringBuilder();
        sb.Append("# Engine systems: ").Append(profile).Append("\n\n");
        sb.Append("- Classified: ").Append(classifiedUtc ?? "not yet").Append('\n');
        sb.Append("- Filters: ").Append(primaryOnly ? "primary subsystem only" : "primary and secondary")
          .Append(", ").Append(includeInferred ? "inferred included" : "inferred excluded").Append('\n');
        sb.Append("- Up to ").Append(membersPerSubsystem.ToString("N0", CultureInfo.InvariantCulture))
          .Append(" functions per subsystem, highest score first.\n");
        sb.Append("- Classification points at code to read; it is not proof of behaviour.\n\n");

        sb.Append("## Summary\n\n");
        TableExport.AppendMarkdownTable(sb, new[] { "Subsystem", "Total", "Strong", "Moderate", "Inferred", "Any membership" },
            sections.Select(s => (IReadOnlyList<string>)new[]
            {
                s.Name,
                (s.Count?.PrimaryTotal ?? 0).ToString(CultureInfo.InvariantCulture),
                (s.Count?.Strong ?? 0).ToString(CultureInfo.InvariantCulture),
                (s.Count?.Moderate ?? 0).ToString(CultureInfo.InvariantCulture),
                (s.Count?.Inferred ?? 0).ToString(CultureInfo.InvariantCulture),
                (s.Count?.AnyMembership ?? 0).ToString(CultureInfo.InvariantCulture)
            }));

        foreach (var s in sections)
        {
            sb.Append("\n## ").Append(s.Name).Append("\n\n");
            if (!string.IsNullOrWhiteSpace(s.Description)) sb.Append(s.Description).Append("\n\n");
            if (s.Members.Count == 0)
            {
                sb.Append("No functions under these filters.\n");
                continue;
            }
            var shown = s.Members.Take(membersPerSubsystem).ToList();
            if (shown.Count < s.Members.Count)
                sb.Append("Showing ").Append(shown.Count).Append(" of ").Append(s.Members.Count).Append(".\n\n");
            TableExport.AppendMarkdownTable(sb, new[] { "Entry", "RVA", "Function", "Level", "Score", "Primary", "Evidence" },
                shown.Select(m => (IReadOnlyList<string>)new[]
                {
                    m.Function.EntryHex,
                    m.Function.RvaHex,
                    m.Function.DisplayName,
                    m.Level,
                    m.Score.ToString("0.##", CultureInfo.InvariantCulture),
                    m.IsPrimary ? "yes" : "no",
                    EvidenceText(m.Evidence)
                }));
        }
        return sb.ToString();
    }

    public static string EvidenceText(IReadOnlyList<Evidence> evidence)
    {
        var text = string.Join("; ", evidence.Select(e => e.Type + ": " + e.Detail));
        return text.Length <= MaxEvidenceText ? text : text[..(MaxEvidenceText - 1)] + "…";
    }
}
