using System.Text.RegularExpressions;
using FERS.Core.Assembly;
using FERS.Core.Data;

namespace FERS.Core.Atlas;

/// <summary>A category of instruction that is characteristic of FormID / plugin-index handling.</summary>
public sealed record FormIdPattern(string Id, string Description, int Weight, Regex Regex, string Basis);

public sealed record PatternHit(string PatternId, long Address, string Instruction)
{
    public string AddressHex => Hex.Va(Address);
}

/// <summary>A function ranked by how many distinct FormID-handling patterns it contains.</summary>
public sealed record FormIdCandidate(long FunctionId, long Entry, string Name, int Score, IReadOnlyList<string> Patterns, IReadOnlyList<PatternHit> Hits)
{
    public string EntryHex => Hex.Va(Entry);
    public string PatternsText => string.Join(", ", Patterns);
}

public sealed record FormIdScanResult(IReadOnlyList<FormIdCandidate> Candidates, int FunctionsScanned);

/// <summary>
/// Finds code that manipulates plugin-index bits of FormIDs (Atlas research questions R1–R5).
///
/// The patterns encode the DOCUMENTED FormID model (docs/atlas/STRUCTURE_DATABASE.md FID-001..003) and the documented
/// TESFile / TESDataHandler offsets. Each match is a lead for a human to read, not proof: shifts by 24 also pack
/// colours, and 0xFF comparisons are everywhere. A function scores once per pattern category, so long functions full
/// of shifts do not outrank small, specific ones.
/// </summary>
public static class FormIdPatternFinder
{
    private const RegexOptions Options = RegexOptions.IgnoreCase | RegexOptions.CultureInvariant | RegexOptions.Compiled;

    public static readonly IReadOnlyList<FormIdPattern> Patterns = new FormIdPattern[]
    {
        new("light-prefix", "uses the light-plugin prefix 0xFE000000", 3,
            new Regex(@"\b0xfe000000\b", Options), "FID-002"),
        new("runtime-prefix", "uses the runtime-form prefix 0xFF000000", 2,
            new Regex(@"\b0xff000000\b", Options), "FID-003"),
        new("light-compare", "compares with 0xFE (light-plugin marker; also the compiled form of '> 0xFD')", 2,
            new Regex(@"^CMP [^,]+,0xfe$", Options), "FID-002"),
        new("full-limit", "compares with 0xFD (last full-plugin index)", 2,
            new Regex(@"^CMP [^,]+,0xfd$", Options), "FID-001"),
        new("tesfile-index", "accesses TESFile +0x370 (compileIndex, 8-bit) or +0x372 (light index)", 3,
            new Regex(@"(byte|word) ptr \[[^\]]*\+ 0x37[02]\]", Options), "STRUCTURE_DATABASE TESFile"),
        new("datahandler-files", "accesses TESDataHandler file collections (+0xFB0..+0xFF0)", 2,
            new Regex(@"\+ 0xf(b0|c0|c8|d0|d8|e0|e8|f0)\]", Options), "STRUCTURE_DATABASE TESDataHandler"),
        new("index-extract", "extracts the high byte (SHR …,0x18)", 1,
            new Regex(@"^SHR [^,]+,0x18$", Options), "FID-001"),
        new("index-compose", "places a value in the high byte (SHL …,0x18)", 1,
            new Regex(@"^SHL [^,]+,0x18$", Options), "FID-001"),
        new("local-mask", "masks a 24-bit local ID (AND …,0xFFFFFF)", 1,
            new Regex(@"^AND [^,]+,0xffffff$", Options), "FID-001"),
        new("light-index", "light-index shift (SHR/SHL …,0xC)", 1,
            new Regex(@"^SH[RL] [^,]+,0xc$", Options), "FID-002"),
        new("light-local", "12-bit masks (AND …,0xFFF or 0xFFF000)", 1,
            new Regex(@"^AND [^,]+,0xfff(000)?$", Options), "FID-002"),
    };

    public static FormIdScanResult Scan(FersDatabase db, int minimumScore = 3, int limit = 500,
        IProgress<int>? progress = null, CancellationToken cancellationToken = default)
    {
        var candidates = new List<FormIdCandidate>();
        var scanned = 0;
        foreach (var row in db.EnumerateAssembly())
        {
            cancellationToken.ThrowIfCancellationRequested();
            if (++scanned % 5000 == 0) progress?.Report(scanned);

            var hits = new List<PatternHit>();
            foreach (var ins in AssemblyListing.Parse(row.Text))
                foreach (var p in Patterns)
                    if (p.Regex.IsMatch(ins.Text))
                        hits.Add(new PatternHit(p.Id, ins.Address, ins.Text));
            if (hits.Count == 0) continue;

            var categories = hits.Select(h => h.PatternId).Distinct().ToList();
            var score = categories.Sum(id => Patterns.First(p => p.Id == id).Weight);
            if (score < minimumScore) continue;
            candidates.Add(new FormIdCandidate(row.FunctionId, row.Entry, row.Name, score,
                categories.OrderByDescending(id => Patterns.First(p => p.Id == id).Weight).ThenBy(id => id).ToList(), hits));
        }
        progress?.Report(scanned);
        var ranked = candidates.OrderByDescending(c => c.Score).ThenByDescending(c => c.Patterns.Count).ThenBy(c => c.Entry).Take(limit).ToList();
        return new FormIdScanResult(ranked, scanned);
    }
}
