using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;
using FERS.Core.Assembly;
using FERS.Core.Data;

namespace FERS.Core.Atlas;

/// <summary>One search of docs/atlas/RESEARCH_TASKS_W.md.</summary>
/// <param name="Task">W-1 … W-8.</param>
/// <param name="IdHandling">Counts towards "ID handler" candidates (a function that splits or composes form IDs).</param>
public sealed record WPattern(string Id, string Task, string Description, Regex Regex, bool IdHandling);

public sealed record WPatternTotal(WPattern Pattern, int Functions, int Sites)
{
    public string Id => Pattern.Id;
    public string Task => Pattern.Task;
    public string Description => Pattern.Description;
    public string RegexText => Pattern.Regex.ToString();
}

/// <summary>A function with its hits per pattern.</summary>
public sealed record WFunction(long FunctionId, long Entry, string Name, IReadOnlyDictionary<string, int> SitesByPattern)
{
    public string EntryHex => Hex.Va(Entry);
    public int Sites => SitesByPattern.Values.Sum();
    public int IdPatterns { get; init; }
    public string PatternsText => string.Join(", ", SitesByPattern.OrderBy(p => p.Key, StringComparer.Ordinal).Select(p => $"{p.Key} x{p.Value}"));
}

public sealed record WMeasurementResult(IReadOnlyList<WPatternTotal> Totals, IReadOnlyList<WFunction> Functions, int FunctionsScanned)
{
    /// <summary>Functions with at least two distinct ID-handling patterns: the likely real form-ID handlers.</summary>
    public IReadOnlyList<WFunction> IdHandlerCandidates(int minimumPatterns = 2) =>
        Functions.Where(f => f.IdPatterns >= minimumPatterns)
                 .OrderByDescending(f => f.IdPatterns).ThenByDescending(f => f.Sites).ThenBy(f => f.Entry).ToList();
}

/// <summary>
/// Runs every instruction search of the W measurement (RESEARCH_TASKS_W.md W-1, W-2, W-3, W-5, W-6, W-8) in one pass
/// over the profile and counts sites and distinct functions per pattern. Read-only. Matches are leads for sampling, not
/// findings: a shift by 24 also packs colours, and +0x14 is a field of many structures. W-4 and W-7 start from known
/// functions and RTTI, so they stay manual.
/// </summary>
public static class WMeasurement
{
    private const RegexOptions Options = RegexOptions.IgnoreCase | RegexOptions.CultureInvariant | RegexOptions.Compiled;
    private const string Reg32 = @"(E[A-Z]{2}|R[0-9]+D)";
    /// <summary>After "[": excludes stack-frame operands ([RSP + …], [RBP + …]), which are locals, not object fields.</summary>
    private const string NotStack = @"(?!R[SB]P\b)";

    public static readonly IReadOnlyList<WPattern> Patterns = new WPattern[]
    {
        new("shr-24", "W-1", "32-bit SHR by 24: plugin index out of an ID", new Regex($@"^SHR {Reg32},0x18$", Options), true),
        new("sar-24", "W-1", "32-bit SAR by 24 (signed variant)", new Regex($@"^SAR {Reg32},0x18$", Options), true),
        new("top-byte-read", "W-1", "byte read at +0x17 (top byte of the +0x14 form ID)", new Regex($@"^MOVZX [^,]+,byte ptr \[{NotStack}[^\]]*\+ 0x17\]$", Options), true),
        new("local-mask", "W-2", "AND 0xFFFFFF: the 24-bit local ID", new Regex($@"^AND {Reg32},0xffffff$", Options), true),
        new("shl-24", "W-2", "32-bit SHL by 24: composing an index into an ID", new Regex($@"^SHL {Reg32},0x18$", Options), true),
        new("index-mask", "W-2/W-8", "0xFF000000: index mask or runtime prefix", new Regex(@"\b0xff000000\b", Options), true),
        new("light-prefix", "W-2", "0xFE000000: light prefix", new Regex(@"\b0xfe000000\b", Options), true),
        new("tesfile-index", "W-2", "TESFile +0x370 / +0x372 (plugin index fields)", new Regex($@"(byte|word) ptr \[{NotStack}[^\]]*\+ 0x37[02]\]", Options), true),
        new("form-id-field", "W-3", "dword at +0x14 (TESForm's ID; many other structures too)", new Regex($@"dword ptr \[{NotStack}R[A-Z0-9]+ \+ 0x14\]", Options), false),
        new("files-array", "W-5", "TESDataHandler +0xFC0 (full-plugin array)", new Regex($@"\[{NotStack}[^\]]*\+ 0xfc0\]", Options), false),
        new("small-files-array", "W-5", "TESDataHandler +0xFD8 (light-plugin array)", new Regex($@"\[{NotStack}[^\]]*\+ 0xfd8\]", Options), false),
        new("refid-mask", "W-6", "0x3FFFFF: a 22-bit mask (packed save RefID?)", new Regex(@"\b0x3fffff\b", Options), false),
        new("refid-shift", "W-6", "32-bit SHR by 22 (packed save RefID type?)", new Regex($@"^SHR {Reg32},0x16$", Options), false),
        new("refid-type", "W-6", "0xC00000: the top 2 of 24 bits", new Regex(@"\b0xc00000\b", Options), false),
    };

    public static WMeasurementResult Run(FersDatabase db, IProgress<int>? progress = null, CancellationToken cancellationToken = default) =>
        Run(db.EnumerateAssembly().Select(r => (r.FunctionId, r.Entry, r.Name, (IReadOnlyList<Instruction>)AssemblyListing.Parse(r.Text))),
            progress, cancellationToken);

    /// <summary>The measurement over any instruction source (one entry per function).</summary>
    public static WMeasurementResult Run(IEnumerable<(long FunctionId, long Entry, string Name, IReadOnlyList<Instruction> Instructions)> functions,
        IProgress<int>? progress = null, CancellationToken cancellationToken = default)
    {
        var sites = Patterns.ToDictionary(p => p.Id, _ => 0);
        var functionCounts = Patterns.ToDictionary(p => p.Id, _ => 0);
        var found = new List<WFunction>();
        var idPatterns = Patterns.Where(p => p.IdHandling).Select(p => p.Id).ToHashSet();
        var scanned = 0;
        foreach (var (id, entry, name, instructions) in functions)
        {
            cancellationToken.ThrowIfCancellationRequested();
            if (++scanned % 5000 == 0) progress?.Report(scanned);
            Dictionary<string, int>? hits = null;
            foreach (var ins in instructions)
            {
                // Every pattern contains a hex immediate or displacement: most instructions are skipped without a regex.
                if (ins.Text.IndexOf("0x", StringComparison.OrdinalIgnoreCase) < 0) continue;
                foreach (var p in Patterns)
                    if (p.Regex.IsMatch(ins.Text))
                    {
                        hits ??= new Dictionary<string, int>();
                        hits[p.Id] = hits.GetValueOrDefault(p.Id) + 1;
                    }
            }
            if (hits is null) continue;
            foreach (var (pattern, n) in hits)
            {
                sites[pattern] += n;
                functionCounts[pattern]++;
            }
            found.Add(new WFunction(id, entry, name, hits) { IdPatterns = hits.Keys.Count(idPatterns.Contains) });
        }
        progress?.Report(scanned);
        var totals = Patterns.Select(p => new WPatternTotal(p, functionCounts[p.Id], sites[p.Id])).ToList();
        return new WMeasurementResult(totals, found.OrderBy(f => f.Entry).ToList(), scanned);
    }

    /// <summary>A plain-text report: totals per pattern, then the ID-handler candidates, then every function with hits.</summary>
    public static string Report(WMeasurementResult result, string profileName, int maxFunctions = 5000)
    {
        var inv = CultureInfo.InvariantCulture;
        var sb = new StringBuilder();
        sb.AppendLine($"# W measurement (docs/atlas/RESEARCH_TASKS_W.md): {profileName}");
        sb.AppendLine($"# Functions scanned: {result.FunctionsScanned}. Matches are leads to sample, not findings.");
        sb.AppendLine();
        sb.AppendLine("Task\tPattern\tFunctions\tSites\tDescription\tRegex");
        foreach (var t in result.Totals)
            sb.AppendLine(string.Join('\t', t.Task, t.Id, t.Functions.ToString(inv), t.Sites.ToString(inv), t.Description, t.RegexText));

        var candidates = result.IdHandlerCandidates();
        sb.AppendLine();
        sb.AppendLine($"# ID-handler candidates (2 or more distinct ID patterns): {candidates.Count}");
        sb.AppendLine("Entry\tFunction\tID patterns\tSites\tPatterns");
        foreach (var f in candidates)
            sb.AppendLine(string.Join('\t', f.EntryHex, f.Name, f.IdPatterns.ToString(inv), f.Sites.ToString(inv), f.PatternsText));

        sb.AppendLine();
        var shown = result.Functions.OrderByDescending(f => f.Sites).ThenBy(f => f.Entry).Take(maxFunctions).ToList();
        sb.AppendLine($"# Every function with a hit ({result.Functions.Count}; the first {shown.Count} by sites)");
        sb.AppendLine("Entry\tFunction\tID patterns\tSites\tPatterns");
        foreach (var f in shown)
            sb.AppendLine(string.Join('\t', f.EntryHex, f.Name, f.IdPatterns.ToString(inv), f.Sites.ToString(inv), f.PatternsText));
        return sb.ToString();
    }
}
