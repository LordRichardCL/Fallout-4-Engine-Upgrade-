using System.Globalization;
using System.Text;
using FERS.Core.Data;

namespace FERS.Core.Atlas;

/// <summary>Status ladder shared with atlas/core/address_db.hpp: rejected &lt; documented &lt; located &lt; verified.</summary>
public enum AtlasStatus
{
    Rejected,
    Documented,
    Located,
    Verified
}

/// <summary>One row of an Atlas address database (atlas/data/addresses/&lt;runtime&gt;.tsv).</summary>
public sealed record AtlasAddressEntry(
    string Runtime, string Id, string Kind, long Rva, AtlasStatus Status, string Confidence,
    string Source, string Evidence, int Line)
{
    public string RvaHex => "0x" + Rva.ToString("X8");
}

/// <summary>
/// Reader for the Atlas address TSV format. The C++ loader (atlas::core::AddressDatabase) is authoritative for
/// policy; this reader accepts the same columns so FERS can check entries against an analysed executable.
/// </summary>
public static class AtlasAddressFile
{
    public const string Header = "runtime\tid\tkind\trva\tstatus\tconfidence\tsource\tevidence";

    public static (IReadOnlyList<AtlasAddressEntry> Entries, IReadOnlyList<string> Errors) Parse(string text, string origin)
    {
        var entries = new List<AtlasAddressEntry>();
        var errors = new List<string>();
        var lineNumber = 0;
        foreach (var rawLine in text.Split('\n'))
        {
            lineNumber++;
            var line = rawLine.TrimEnd('\r');
            if (line.Length == 0 || line[0] == '#') continue;
            var f = line.Split('\t');
            if (f[0] == "runtime") continue;   // header
            var where = $"{origin}:{lineNumber}: ";
            if (f.Length != 8) { errors.Add(where + $"expected 8 tab-separated columns, found {f.Length}"); continue; }
            if (NormalizeRuntime(f[0]) is null) { errors.Add(where + $"bad runtime '{f[0]}'"); continue; }
            if (!Hex.TryParse(f[3], out var rva) || rva == 0) { errors.Add(where + $"bad or zero rva '{f[3]}'"); continue; }
            if (!Enum.TryParse<AtlasStatus>(f[4], ignoreCase: true, out var status) || f[4].Any(char.IsUpper))
            {
                errors.Add(where + $"bad status '{f[4]}'");
                continue;
            }
            entries.Add(new AtlasAddressEntry(NormalizeRuntime(f[0])!, f[1], f[2], rva, status, f[5], f[6], f[7], lineNumber));
        }
        return (entries, errors);
    }

    /// <summary>"1.10.163" and "1.10.163.0" are the same runtime; anything else must match exactly.</summary>
    public static string? NormalizeRuntime(string? text)
    {
        if (string.IsNullOrWhiteSpace(text)) return null;
        var parts = text.Trim().Split('.');
        if (parts.Length is < 3 or > 4) return null;
        var numbers = new List<int>();
        foreach (var p in parts)
        {
            if (!int.TryParse(p, NumberStyles.None, CultureInfo.InvariantCulture, out var n)) return null;
            numbers.Add(n);
        }
        while (numbers.Count < 4) numbers.Add(0);
        return string.Join(".", numbers);
    }

    /// <summary>Finds the repository's atlas/data/addresses folder by walking up from <paramref name="start"/>.</summary>
    public static string? FindAddressDirectory(string start)
    {
        var dir = new DirectoryInfo(start);
        while (dir is not null)
        {
            var candidate = Path.Combine(dir.FullName, "atlas", "data", "addresses");
            if (Directory.Exists(candidate)) return candidate;
            dir = dir.Parent;
        }
        return null;
    }

    public static string FormatRow(string runtime, string id, string kind, long rva, AtlasStatus status, string confidence,
        string source, string evidence)
    {
        static string Clean(string s) => s.Replace('\t', ' ').Replace('\r', ' ').Replace('\n', ' ');
        return string.Join('\t', runtime, Clean(id), Clean(kind), "0x" + rva.ToString("X8"),
            status.ToString().ToLowerInvariant(), Clean(confidence), Clean(source), Clean(evidence));
    }
}

public enum VerificationOutcome
{
    /// <summary>Exists in this executable with at least one independent cue: eligible for status 'located'.</summary>
    Located,
    /// <summary>Exists, but nothing references it. Needs a human look before it can be called located.</summary>
    Weak,
    /// <summary>Something is there, but not what the entry claims (e.g. the middle of a function, or code instead of data).</summary>
    Mismatch,
    /// <summary>No function or data at that address.</summary>
    NotFound,
    /// <summary>Not checked: rejected entry, or recorded for a different runtime.</summary>
    Skipped
}

public sealed record AddressCheck(
    AtlasAddressEntry Entry, VerificationOutcome Outcome, string Summary, IReadOnlyList<string> Cues,
    long? FunctionId, string? SuggestedRow)
{
    public string Id => Entry.Id;
    public string RvaHex => Entry.RvaHex;
    public string Kind => Entry.Kind;
    public string DocumentedStatus => Entry.Status.ToString().ToLowerInvariant();
    public string CuesText => string.Join("; ", Cues);
}

/// <summary>
/// Checks Atlas address entries against a FERS profile. FERS can raise a 'documented' entry to 'located' (it exists
/// in this exact executable, with an independent cue) but never to 'verified': that needs runtime observation
/// (docs/atlas/TESTING.md §3). Nothing is written to the Atlas database; FERS produces suggested rows for review.
/// </summary>
public static class AddressVerifier
{
    private static readonly string[] DataKinds = { "global", "data", "vtable" };

    public static IReadOnlyList<AddressCheck> Verify(FersDatabase db, IEnumerable<AtlasAddressEntry> entries,
        string? profileRuntime, string profileSha256, string profileName)
    {
        var runtime = AtlasAddressFile.NormalizeRuntime(profileRuntime);
        var imageBase = FunctionResolver.ImageBase(db);
        var blocks = db.GetMemoryBlocks();
        var shortSha = profileSha256.Length >= 12 ? profileSha256[..12] : profileSha256;
        var source = $"FERS profile {profileName} (SHA-256 {shortSha}…)";
        var results = new List<AddressCheck>();

        foreach (var e in entries)
        {
            if (e.Status == AtlasStatus.Rejected)
            {
                results.Add(new AddressCheck(e, VerificationOutcome.Skipped, "rejected entry: never checked or used", Array.Empty<string>(), null, null));
                continue;
            }
            if (runtime is null || e.Runtime != runtime)
            {
                var why = runtime is null
                    ? "this profile has no runtime version (the executable has no version resource)"
                    : $"entry is for {e.Runtime}, profile is {runtime}; addresses are never shared between runtimes";
                results.Add(new AddressCheck(e, VerificationOutcome.Skipped, why, Array.Empty<string>(), null, null));
                continue;
            }

            var va = imageBase + e.Rva;
            var check = DataKinds.Contains(e.Kind, StringComparer.OrdinalIgnoreCase)
                ? CheckData(db, e, va, blocks)
                : CheckFunction(db, e, va);

            string? suggestion = null;
            if (check.Outcome == VerificationOutcome.Located && e.Status == AtlasStatus.Documented)
                suggestion = AtlasAddressFile.FormatRow(e.Runtime, e.Id, e.Kind, e.Rva, AtlasStatus.Located, e.Confidence,
                    source, $"{check.Summary}; {string.Join("; ", check.Cues)}. Previously documented by: {e.Source}");
            results.Add(check with { SuggestedRow = suggestion });
        }
        return results;
    }

    private static AddressCheck CheckFunction(FersDatabase db, AtlasAddressEntry e, long va)
    {
        var f = db.FindByEntry(va);
        if (f is null)
        {
            var containing = db.FindContaining(va);
            return containing is null
                ? new AddressCheck(e, VerificationOutcome.NotFound, $"no function at {Hex.Va(va)}", Array.Empty<string>(), null, null)
                : new AddressCheck(e, VerificationOutcome.Mismatch,
                    $"{Hex.Va(va)} is inside {containing.DisplayName} (+0x{va - containing.Entry:X}), not a function entry",
                    Array.Empty<string>(), containing.Id, null);
        }

        var detail = db.GetDetail(f.Id);
        var cues = new List<string>();
        if (f.CallerCount > 0) cues.Add($"{f.CallerCount} distinct caller(s)");
        if (f.RefsTo > 0) cues.Add($"{f.RefsTo} reference(s) to the entry");
        var pointers = db.ReferencesTo(va).Count(r => r.Kind is "pointer" or "vtable" or "funcptr");
        if (pointers > 0) cues.Add($"{pointers} pointer(s) to it in data or code");
        var shape = $"Ghidra signature: {detail?.Signature ?? "?"} ({detail?.Parameters.Count ?? 0} parameter(s), {f.CallingConvention ?? "?"})";

        var outcome = cues.Count > 0 ? VerificationOutcome.Located : VerificationOutcome.Weak;
        var summary = $"function entry {f.DisplayName} at {Hex.Va(va)}, {f.Size} bytes";
        cues.Add(shape);
        return new AddressCheck(e, outcome, summary, cues, f.Id, null);
    }

    private static AddressCheck CheckData(FersDatabase db, AtlasAddressEntry e, long va, IReadOnlyList<ExportMemoryBlock> blocks)
    {
        var inCode = db.FindContaining(va);
        if (inCode is not null)
            return new AddressCheck(e, VerificationOutcome.Mismatch,
                $"{Hex.Va(va)} is code (inside {inCode.DisplayName}), but the entry is {e.Kind}", Array.Empty<string>(), inCode.Id, null);

        var block = blocks.FirstOrDefault(b => va >= b.Start && va <= b.End);
        if (blocks.Count > 0 && block is null)
            return new AddressCheck(e, VerificationOutcome.NotFound, $"{Hex.Va(va)} is outside every memory block", Array.Empty<string>(), null, null);

        var refs = db.ReferencesTo(va).Where(r => r.FromFunctionId is not null).ToList();
        var cues = new List<string>();
        if (block is not null) cues.Add($"in block {block.Name} ({(block.Read ? "r" : "-")}{(block.Write ? "w" : "-")}{(block.Execute ? "x" : "-")})");
        if (refs.Count > 0)
        {
            var functions = refs.Select(r => r.FromFunctionId).Distinct().Count();
            var kinds = string.Join("/", refs.Select(r => r.Kind).Distinct().OrderBy(k => k));
            cues.Add($"{refs.Count} reference(s) ({kinds}) from {functions} function(s)");
        }
        var outcome = refs.Count > 0 ? VerificationOutcome.Located : VerificationOutcome.Weak;
        return new AddressCheck(e, outcome, $"data at {Hex.Va(va)}", cues, null, null);
    }

    /// <summary>TSV with the suggested 'located' rows, ready to review and merge into the Atlas address database.</summary>
    public static string ToSuggestionFile(IEnumerable<AddressCheck> checks, string profileName)
    {
        var sb = new StringBuilder();
        sb.AppendLine($"# Suggested Atlas address rows produced by FERS from profile {profileName} on {DateTime.UtcNow:yyyy-MM-dd} UTC.");
        sb.AppendLine("# Review each row, then replace the matching 'documented' row in atlas/data/addresses/<runtime>.tsv.");
        sb.AppendLine("# FERS never suggests 'verified': that requires runtime observation (docs/atlas/TESTING.md §3).");
        sb.AppendLine(AtlasAddressFile.Header);
        foreach (var c in checks.Where(c => c.SuggestedRow is not null)) sb.AppendLine(c.SuggestedRow);
        return sb.ToString();
    }
}
