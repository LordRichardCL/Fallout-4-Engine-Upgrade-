namespace FERS.Core.Analysis;

/// <summary>
/// Transparent, rule-based confidence for a function record. It measures how much recovered
/// metadata backs the record (symbols, signature provenance, decompiler success), NOT whether the
/// function's behaviour is understood. Every level comes with the reasons that produced it.
/// </summary>
public static class ConfidenceRules
{
    public const string High = "High";
    public const string Medium = "Medium";
    public const string Low = "Low";

    public static (string Level, IReadOnlyList<string> Reasons) Evaluate(
        string? nameSource, string? signatureSource, string? decompileStatus, bool isThunk)
    {
        var score = 0;
        var reasons = new List<string>();

        switch (Normalize(nameSource))
        {
            case "USER_DEFINED":
                score += 2; reasons.Add("Name was set by a user in Ghidra (+2)."); break;
            case "IMPORTED":
                score += 2; reasons.Add("Name comes from imported symbol data, e.g. exports or a PDB (+2)."); break;
            case "ANALYSIS":
                score += 1; reasons.Add("Name was assigned by a Ghidra analyzer (+1)."); break;
            default:
                reasons.Add("Default generated name; no symbol information (+0)."); break;
        }

        switch (Normalize(signatureSource))
        {
            case "USER_DEFINED":
            case "IMPORTED":
                score += 2; reasons.Add($"Signature is {signatureSource} (+2)."); break;
            case "ANALYSIS":
                score += 1; reasons.Add("Signature was inferred by analysis (+1)."); break;
            default:
                reasons.Add("Signature is Ghidra's default; parameters and return type are unconfirmed (+0)."); break;
        }

        switch (decompileStatus)
        {
            case "complete":
                score += 1; reasons.Add("Decompiler completed (+1)."); break;
            case "failed":
            case "timeout":
                score -= 1; reasons.Add($"Decompiler {decompileStatus} (−1)."); break;
            default:
                reasons.Add("Not decompiled (+0)."); break;
        }

        if (isThunk) reasons.Add("Thunk: forwards to another function; inspect the target instead.");

        // A default-named function tops out at 2 (inferred signature + decompiled), so it stays Low:
        // Medium needs some naming evidence, High needs symbol-backed name and signature.
        var level = score >= 4 ? High : score >= 3 ? Medium : Low;
        return (level, reasons);
    }

    private static string Normalize(string? source) => (source ?? "DEFAULT").Trim().ToUpperInvariant();
}
