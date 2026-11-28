using System.Text.RegularExpressions;

namespace FERS.Core.Data;

/// <summary>Turns what a user types or double-clicks into a function of the current profile.</summary>
public static class FunctionResolver
{
    private static readonly Regex GeneratedName =
        new(@"^(?:thunk_)?(?:FUN|SUB|LAB|DAT|PTR|code)_([0-9A-Fa-f]{6,16})$", RegexOptions.Compiled);

    /// <summary>True for tokens that are clearly code references (0x… or Ghidra generated names).</summary>
    public static bool LooksLikeReference(string token) =>
        token.StartsWith("0x", StringComparison.OrdinalIgnoreCase) || GeneratedName.IsMatch(token);

    /// <summary>
    /// Resolves a VA (0x1400…), an RVA ("+0x…" or "rva:…"), a generated name (FUN_…, LAB_…) or a function /
    /// research name. Addresses inside a function resolve to that function.
    /// </summary>
    public static FunctionSummary? Resolve(FersDatabase db, string token, long imageBase)
    {
        token = token.Trim();
        if (token.Length == 0) return null;

        if (token.StartsWith('+') || token.StartsWith("rva:", StringComparison.OrdinalIgnoreCase))
        {
            var rvaText = token.StartsWith('+') ? token[1..] : token[4..];
            return Hex.TryParse(rvaText, out var rva) ? db.FindContaining(imageBase + rva) : null;
        }

        var generated = GeneratedName.Match(token);
        if (generated.Success && Hex.TryParse(generated.Groups[1].Value, out var genAddress))
            return db.FindContaining(genAddress);

        var byName = db.FindByName(token);
        if (byName is not null) return byName;

        return Hex.TryParse(token, out var address) ? db.FindContaining(address) : null;
    }

    public static long ImageBase(FersDatabase db) => long.TryParse(db.GetMeta("image_base"), out var b) ? b : 0;

    /// <summary>The identifier-like token around <paramref name="offset"/> (letters, digits, _, :, `).</summary>
    public static string TokenAt(string text, int offset)
    {
        static bool IsPart(char c) => char.IsLetterOrDigit(c) || c is '_' or ':' or '`';
        if (text.Length == 0) return "";
        if (offset >= text.Length) offset = text.Length - 1;
        if (offset < 0) return "";
        int start = offset, end = offset;
        while (start > 0 && IsPart(text[start - 1])) start--;
        while (end < text.Length && IsPart(text[end])) end++;
        return text[start..end].Trim(':');
    }
}
