using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using FERS.Core.Data;

namespace FERS.Core.Atlas;

public sealed class FindingsOptions
{
    /// <summary>Also export functions marked "Hypothesis" (records only; never address rows).</summary>
    public bool IncludeHypotheses { get; set; }

    /// <summary>Generate byte signatures (needs a full code index; slower on large executables).</summary>
    public bool IncludeSignatures { get; set; } = true;

    public int MaxCallersListed { get; set; } = 25;
}

public sealed record CallRef(string Name, string Entry, string Site);

/// <summary>
/// One Atlas function record with every field required by Atlas engineering rule 10
/// (docs/atlas/FUNCTION_DATABASE.md). Values come from the FERS profile and your notes; nothing is invented.
/// </summary>
public sealed class FunctionRecord
{
    public required string Identifier { get; init; }
    public required string GhidraName { get; init; }
    public required string Runtime { get; init; }
    public required string Va { get; init; }
    public required string Rva { get; init; }
    public required string ResearchStatus { get; init; }
    public required string AddressStatus { get; init; }
    public required string Confidence { get; init; }
    public string? Signature { get; init; }
    public string? SignatureSource { get; init; }
    public string? CallingConvention { get; init; }
    public string? ReturnType { get; init; }
    public IReadOnlyList<FunctionParameter> Parameters { get; init; } = Array.Empty<FunctionParameter>();
    public IReadOnlyList<string> ReferencedStructures { get; init; } = Array.Empty<string>();
    public IReadOnlyList<CallRef> Callers { get; init; } = Array.Empty<CallRef>();
    public int CallerCount { get; init; }
    public IReadOnlyList<CallRef> Callees { get; init; } = Array.Empty<CallRef>();
    public int UnresolvedCalls { get; init; }
    public required string VerificationMethod { get; init; }
    public string? Notes { get; init; }
    public string? Tags { get; init; }
    public string? BytePattern { get; init; }
    public string? BytePatternProblem { get; init; }
    [JsonIgnore] public long FunctionId { get; init; }
    [JsonIgnore] public long RvaValue { get; init; }
}

public sealed record FindingsResult(IReadOnlyList<FunctionRecord> Records, string ProfileName, string Runtime, string Sha256, IReadOnlyList<string> Warnings);

/// <summary>
/// Turns FERS research notes into Atlas artefacts:
/// function records (Markdown and JSON), address rows (status 'located', Confirmed notes only) and byte signatures.
/// FERS never produces 'verified': that needs runtime observation (docs/atlas/TESTING.md §3).
/// </summary>
public static class FindingsExporter
{
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true,
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull
    };

    public static FindingsResult Collect(FersDatabase db, string? runtime, string sha256, string profileName,
        FindingsOptions options, IProgress<string>? progress = null, CancellationToken cancellationToken = default)
    {
        var warnings = new List<string>();
        var normalizedRuntime = AtlasAddressFile.NormalizeRuntime(runtime);
        if (normalizedRuntime is null)
            warnings.Add("The profile has no runtime version (no version resource): records are exported, address rows are not.");

        var statuses = options.IncludeHypotheses
            ? new[] { ResearchStatuses.Confirmed, ResearchStatuses.Hypothesis }
            : new[] { ResearchStatuses.Confirmed };
        var annotated = db.GetAnnotatedFunctions(statuses);
        var ghidraVersion = db.GetMeta("ghidra_version") ?? "?";
        var imageBase = FunctionResolver.ImageBase(db);
        var shortSha = sha256.Length >= 12 ? sha256[..12] : sha256;

        CodeIndex? index = null;
        if (options.IncludeSignatures && annotated.Count > 0)
        {
            progress?.Report("Indexing code for signatures");
            index = CodeIndex.Build(db, cancellationToken);
        }

        var records = new List<FunctionRecord>();
        foreach (var (f, note) in annotated)
        {
            cancellationToken.ThrowIfCancellationRequested();
            progress?.Report($"Exporting {f.DisplayName}");
            var detail = db.GetDetail(f.Id)!;
            var callers = db.GetIncomingCalls(f.Id);
            var callees = db.GetOutgoingCalls(f.Id);
            var dataRefs = db.GetDataReferencesFrom(f.Id);
            var vtables = db.GetVtableMemberships(f.Id);

            var structures = new List<string>();
            structures.AddRange(vtables.Select(v => $"virtual method: {v.Class}::vftable slot {v.Slot} (vftable {v.VtableHex})"));
            structures.AddRange(dataRefs.Where(r => r.Kind is "read" or "write" or "data")
                .GroupBy(r => r.Target)
                .Select(g => $"global {Hex.Va(g.Key)} (RVA +0x{g.Key - imageBase:X}): {string.Join("/", g.Select(r => r.Kind).Distinct())}"));
            structures.AddRange(dataRefs.Where(r => r.Kind == "string" && r.StringValue is not null)
                .Select(r => r.StringValue!).Distinct().Take(10)
                .Select(s => "string \"" + (s.Length > 80 ? s[..79] + "…" : s).Replace("\n", "\\n") + "\""));

            ByteSignature? signature = index is null ? null : SignatureGenerator.ForFunction(db, index, f.Id);
            var confirmed = note.Status == ResearchStatuses.Confirmed;

            var verification = new StringBuilder();
            verification.Append($"FERS static analysis (Ghidra {ghidraVersion}) of profile {profileName}, SHA-256 {shortSha}…; ");
            verification.Append(confirmed ? "researcher marked Confirmed" : "researcher hypothesis, not confirmed");
            verification.Append("; not runtime-verified");

            records.Add(new FunctionRecord
            {
                FunctionId = f.Id,
                RvaValue = f.Rva,
                Identifier = string.IsNullOrWhiteSpace(note.UserName) ? f.Name : note.UserName!,
                GhidraName = f.Name,
                Runtime = normalizedRuntime ?? "unknown",
                Va = f.EntryHex,
                Rva = "0x" + f.Rva.ToString("X8"),
                ResearchStatus = note.Status ?? "",
                AddressStatus = confirmed && normalizedRuntime is not null ? "located" : "not exported (hypothesis)",
                Confidence = $"{(confirmed ? "medium" : "low")} (FERS metadata confidence: {f.Confidence})",
                Signature = detail.Signature,
                SignatureSource = detail.SignatureSource,
                CallingConvention = f.CallingConvention,
                ReturnType = detail.ReturnType,
                Parameters = detail.Parameters,
                ReferencedStructures = structures,
                CallerCount = callers.Select(c => c.OtherId).Distinct().Count(),
                Callers = callers.Take(options.MaxCallersListed)
                    .Select(c => new CallRef(c.DisplayName, c.OtherEntryHex, c.CallSiteHex)).ToList(),
                Callees = callees.Where(c => c.OtherId is not null || c.Kind == "external")
                    .Select(c => new CallRef(c.DisplayName, c.OtherEntryHex, c.CallSiteHex)).ToList(),
                UnresolvedCalls = callees.Count(c => c.Kind.StartsWith("indirect", StringComparison.Ordinal)),
                VerificationMethod = verification.ToString(),
                Notes = string.Join("\n", new[] { note.Comment, note.Notes }.Where(s => !string.IsNullOrWhiteSpace(s))),
                Tags = note.Tags,
                BytePattern = signature is { Unique: true } ? signature.Pattern : null,
                BytePatternProblem = signature is null ? null : signature.Problem
            });
        }

        if (annotated.Count == 0)
            warnings.Add("No functions have research status Confirmed" + (options.IncludeHypotheses ? " or Hypothesis" : "") +
                         ". Mark functions in the Function Explorer's Notes tab first.");
        return new FindingsResult(records, profileName, normalizedRuntime ?? "unknown", sha256, warnings);
    }

    public static string ToJson(FindingsResult result) => JsonSerializer.Serialize(new
    {
        format = "fers-atlas-findings",
        formatVersion = 1,
        generatedUtc = DateTime.UtcNow.ToString("O"),
        profile = result.ProfileName,
        runtime = result.Runtime,
        sha256 = result.Sha256,
        records = result.Records
    }, JsonOptions);

    public static string ToMarkdown(FindingsResult result)
    {
        var sb = new StringBuilder();
        sb.AppendLine($"<!-- Generated by FERS from profile {result.ProfileName} (runtime {result.Runtime}, SHA-256 {result.Sha256}) on {DateTime.UtcNow:yyyy-MM-dd} UTC. -->");
        sb.AppendLine("<!-- Review, assign FN-#### ids, and merge into docs/atlas/FUNCTION_DATABASE.md. -->");
        sb.AppendLine();
        foreach (var r in result.Records)
        {
            sb.AppendLine($"## {r.Identifier} (RVA {r.Rva})");
            sb.AppendLine();
            sb.AppendLine("| Field | Value |");
            sb.AppendLine("|---|---|");
            void Row(string k, string? v) => sb.AppendLine($"| {k} | {Escape(string.IsNullOrWhiteSpace(v) ? "—" : v!)} |");
            Row("Identifier", $"`{r.Identifier}` (Ghidra: `{r.GhidraName}`)");
            Row("Runtime", r.Runtime);
            Row("Address / RVA", $"`{r.Va}` / `{r.Rva}`");
            Row("Signature", r.Signature is null ? null : $"`{r.Signature}` (Ghidra, source {r.SignatureSource ?? "?"}; not verified)");
            Row("Calling convention", r.CallingConvention);
            Row("Parameters", r.Parameters.Count == 0 ? "none recovered" :
                string.Join("<br>", r.Parameters.Select(p => $"`{p.Type} {p.Name}` @ {p.Storage}")));
            Row("Return type", r.ReturnType);
            Row("Referenced structures", r.ReferencedStructures.Count == 0 ? "none recorded" : string.Join("<br>", r.ReferencedStructures));
            Row("Known callers", r.CallerCount == 0 ? "none (direct)" :
                $"{r.CallerCount} function(s): " + string.Join(", ", r.Callers.Select(c => $"`{c.Name}` {c.Entry}")) +
                (r.CallerCount > r.Callers.Select(c => c.Entry).Distinct().Count() ? " …" : ""));
            Row("Known callees", (r.Callees.Count == 0 ? "none (direct)" : string.Join(", ", r.Callees.Select(c => $"`{c.Name}`").Distinct())) +
                (r.UnresolvedCalls > 0 ? $"; {r.UnresolvedCalls} indirect call site(s) unresolved" : ""));
            Row("Verification method", r.VerificationMethod);
            Row("Research status / address status", $"{r.ResearchStatus} / {r.AddressStatus}");
            Row("Confidence", r.Confidence);
            Row("Byte signature", r.BytePattern is null ? (r.BytePatternProblem ?? "not generated") : $"`{r.BytePattern}`");
            if (!string.IsNullOrWhiteSpace(r.Tags)) Row("Tags", r.Tags);
            if (!string.IsNullOrWhiteSpace(r.Notes)) Row("Notes", r.Notes!.Replace("\n", "<br>"));
            sb.AppendLine();
        }
        return sb.ToString();
    }

    /// <summary>Address rows for Confirmed findings only (status 'located').</summary>
    public static string ToAddressRows(FindingsResult result)
    {
        var sb = new StringBuilder();
        sb.AppendLine($"# FERS findings from profile {result.ProfileName} (SHA-256 {result.Sha256}). Confirmed notes only; status 'located'.");
        sb.AppendLine("# Review, then merge into atlas/data/addresses/<runtime>.tsv. FERS never produces 'verified'.");
        sb.AppendLine(AtlasAddressFile.Header);
        if (result.Runtime == "unknown") return sb.ToString();
        var shortSha = result.Sha256.Length >= 12 ? result.Sha256[..12] : result.Sha256;
        foreach (var r in result.Records.Where(r => r.AddressStatus == "located"))
            sb.AppendLine(AtlasAddressFile.FormatRow(result.Runtime, r.Identifier, "function", r.RvaValue, AtlasStatus.Located, "medium",
                $"FERS profile {result.ProfileName} (SHA-256 {shortSha}…)",
                $"Researcher-confirmed in FERS; {r.CallerCount} caller(s); Ghidra signature {r.Signature}"));
        return sb.ToString();
    }

    /// <summary>Signature rows (runtime, id, rva, pattern, source) for atlas/data/signatures/&lt;runtime&gt;.tsv.</summary>
    public static string ToSignatureRows(FindingsResult result)
    {
        var sb = new StringBuilder();
        sb.AppendLine("# Byte signatures generated by FERS. ?? = relocation-sensitive byte (displacement or address operand).");
        sb.AppendLine("# Unique within the analysed function code of the profile; checked by the Atlas hook manager at the exact RVA before installing.");
        sb.AppendLine("runtime\tid\trva\tpattern\tsource");
        foreach (var r in result.Records.Where(r => r.BytePattern is not null && r.AddressStatus == "located"))
            sb.AppendLine($"{result.Runtime}\t{r.Identifier}\t0x{r.RvaValue:X8}\t{r.BytePattern}\tFERS profile {result.ProfileName}");
        return sb.ToString();
    }

    private static string Escape(string s) => s.Replace("|", "\\|").Replace("\r", "").Replace("\n", " ");
}
