namespace FERS.Core.Data;

public static class Hex
{
    public static string Va(long value) => "0x" + value.ToString("X");
    public static string Rva(long value) => "+0x" + value.ToString("X");

    /// <summary>Parses "0x1400010A0", "1400010a0", "140001_0a0" style hex. Returns false for non-hex text.</summary>
    public static bool TryParse(string? text, out long value)
    {
        value = 0;
        if (string.IsNullOrWhiteSpace(text)) return false;
        var t = text.Trim().Replace("_", "").Replace("`", "");
        if (t.StartsWith("0x", StringComparison.OrdinalIgnoreCase)) t = t[2..];
        if (t.Length is 0 or > 16) return false;
        return long.TryParse(t, System.Globalization.NumberStyles.HexNumber, null, out value);
    }
}

/// <summary>A row in the Function Explorer list.</summary>
public sealed class FunctionSummary
{
    public long Id { get; init; }
    public long Entry { get; init; }
    public long Rva { get; init; }
    public string Name { get; init; } = "";
    public string? UserName { get; init; }
    public long Size { get; init; }
    public string? Section { get; init; }
    public string? CallingConvention { get; init; }
    public string DecompileStatus { get; init; } = "";
    public string Confidence { get; init; } = "";
    public int RefsTo { get; init; }
    public int CallCount { get; init; }
    public int CallerCount { get; init; }
    public bool IsThunk { get; init; }
    public string? ResearchStatus { get; init; }

    public string DisplayName => string.IsNullOrWhiteSpace(UserName) ? Name : UserName!;
    public string EntryHex => Hex.Va(Entry);
    public string RvaHex => Hex.Rva(Rva);
    public bool HasAnnotation => !string.IsNullOrWhiteSpace(UserName) || !string.IsNullOrWhiteSpace(ResearchStatus);
}

public sealed class FunctionParameter
{
    public int Ordinal { get; init; }
    public string Name { get; init; } = "";
    public string Type { get; init; } = "";
    public string Storage { get; init; } = "";
}

public sealed class FunctionDetail
{
    public required FunctionSummary Summary { get; init; }
    public string? FullName { get; init; }
    public string? NameSource { get; init; }
    public string? Signature { get; init; }
    public string? SignatureSource { get; init; }
    public string? ReturnType { get; init; }
    public long MinAddress { get; init; }
    public long MaxAddress { get; init; }
    public long? ThunkTarget { get; init; }
    public bool NoReturn { get; init; }
    public bool VarArgs { get; init; }
    public int StackFrameSize { get; init; }
    public string? DecompileError { get; init; }
    public IReadOnlyList<string> ConfidenceReasons { get; init; } = Array.Empty<string>();
    public IReadOnlyList<FunctionParameter> Parameters { get; init; } = Array.Empty<FunctionParameter>();
    public string? Pseudocode { get; init; }
    public string? Assembly { get; init; }
}

/// <summary>One call site. For outgoing calls "Other" is the callee; for incoming calls it is the caller.</summary>
public sealed class CallEdge
{
    public long CallSite { get; init; }
    public long? OtherEntry { get; init; }
    public long? OtherId { get; init; }
    public string? OtherName { get; init; }
    public string Kind { get; init; } = "";

    public string CallSiteHex => Hex.Va(CallSite);
    public string OtherEntryHex => OtherEntry is { } e ? Hex.Va(e) : "—";
    public string DisplayName => OtherName ?? (Kind.StartsWith("indirect") ? "(unresolved indirect target)" : "(no function at target)");
    public bool CanNavigate => OtherId is not null;
}

public static class ResearchStatuses
{
    public const string Unreviewed = "";
    public const string Hypothesis = "Hypothesis";
    public const string Confirmed = "Confirmed";
    public const string Rejected = "Rejected";
    public static readonly IReadOnlyList<string> All = new[] { Unreviewed, Hypothesis, Confirmed, Rejected };
}

/// <summary>User research notes. Keyed by entry address so they survive re-analysis of the same build.</summary>
public sealed class Annotation
{
    public long Entry { get; set; }
    public string? UserName { get; set; }
    public string? Status { get; set; }
    public string? Tags { get; set; }
    public string? Comment { get; set; }
    public string? Notes { get; set; }
    public DateTime? UpdatedUtc { get; set; }

    public bool IsEmpty =>
        string.IsNullOrWhiteSpace(UserName) && string.IsNullOrWhiteSpace(Status) &&
        string.IsNullOrWhiteSpace(Tags) && string.IsNullOrWhiteSpace(Comment) && string.IsNullOrWhiteSpace(Notes);
}

public enum SearchMode
{
    NameOrAddress,
    Pseudocode
}

public enum SortField
{
    Entry,
    Name,
    Size,
    RefsTo,
    Callers,
    Calls
}

public sealed class FunctionQuery
{
    public string? Text { get; set; }
    public SearchMode Mode { get; set; } = SearchMode.NameOrAddress;
    public bool HideThunks { get; set; }
    public bool OnlyAnnotated { get; set; }
    public bool OnlyDecompileProblems { get; set; }
    public SortField Sort { get; set; } = SortField.Entry;
    public bool Descending { get; set; }
    public int Limit { get; set; } = 5000;
}

public sealed record QueryResult(IReadOnlyList<FunctionSummary> Rows, int TotalMatches);

public sealed record DatabaseSummary(
    int FunctionCount, int CallCount, int DecompiledCount, int AnnotationCount,
    string? ProgramName, string? Sha256, long ImageBase, string? GhidraVersion, string? ExportedUtc);
