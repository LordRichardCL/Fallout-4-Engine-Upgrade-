using System.Globalization;
using System.Text.RegularExpressions;
using FERS.Core.Data;

namespace FERS.Core.Assembly;

public enum InstructionSearchMode
{
    /// <summary>Case-insensitive substring of the instruction text, e.g. "CALL qword ptr [RAX + 0x".</summary>
    Text,
    /// <summary>.NET regular expression over the instruction text.</summary>
    Regex,
    /// <summary>Byte pattern such as "48 8B 05 ?? ?? ?? ??", matched across contiguous instructions.</summary>
    Bytes
}

public sealed record InstructionMatch(long FunctionId, long FunctionEntry, string FunctionName, long Address, string Instruction)
{
    public string AddressHex => Hex.Va(Address);
    public string FunctionEntryHex => Hex.Va(FunctionEntry);
}

public sealed record InstructionSearchResult(IReadOnlyList<InstructionMatch> Matches, int FunctionsScanned, bool LimitReached);

public static class InstructionSearch
{
    /// <summary>Parses "48 8B ?? 05", "488B??05" or "48 8b ? 05". Null entries are wildcards.</summary>
    public static byte?[] ParseBytePattern(string pattern)
    {
        var tokens = new List<string>();
        foreach (var token in pattern.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries))
        {
            if (token is "?" or "??") { tokens.Add("??"); continue; }
            if (token.Length % 2 != 0) throw new FormatException($"Byte token '{token}' has an odd number of characters.");
            for (var i = 0; i < token.Length; i += 2) tokens.Add(token.Substring(i, 2));
        }
        if (tokens.Count == 0) throw new FormatException("The byte pattern is empty.");
        if (tokens.All(t => t == "??")) throw new FormatException("The byte pattern needs at least one concrete byte.");

        return tokens.Select(t => t == "??"
                ? (byte?)null
                : byte.TryParse(t, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out var b)
                    ? b
                    : throw new FormatException($"'{t}' is not a hex byte."))
            .ToArray();
    }

    public static InstructionSearchResult Run(FersDatabase db, string pattern, InstructionSearchMode mode,
        int limit = 2000, IProgress<int>? progress = null, CancellationToken cancellationToken = default)
    {
        if (string.IsNullOrWhiteSpace(pattern)) throw new ArgumentException("Enter a search pattern.", nameof(pattern));

        Func<IReadOnlyList<Instruction>, IEnumerable<(long Address, string Text)>> matcher;
        string? prefilter = null;
        switch (mode)
        {
            case InstructionSearchMode.Text:
                var needle = pattern.Trim();
                prefilter = needle;
                matcher = ins => ins.Where(i => i.Text.Contains(needle, StringComparison.OrdinalIgnoreCase)).Select(i => (i.Address, i.Text));
                break;
            case InstructionSearchMode.Regex:
                var regex = new Regex(pattern, RegexOptions.IgnoreCase | RegexOptions.CultureInvariant, TimeSpan.FromSeconds(1));
                matcher = ins => ins.Where(i => regex.IsMatch(i.Text)).Select(i => (i.Address, i.Text));
                break;
            default:
                var bytes = ParseBytePattern(pattern);
                matcher = ins => MatchBytes(ins, bytes);
                break;
        }

        var matches = new List<InstructionMatch>();
        var scanned = 0;
        foreach (var row in db.EnumerateAssembly(prefilter))
        {
            cancellationToken.ThrowIfCancellationRequested();
            scanned++;
            if (scanned % 5000 == 0) progress?.Report(scanned);
            foreach (var (address, text) in matcher(AssemblyListing.Parse(row.Text)))
            {
                matches.Add(new InstructionMatch(row.FunctionId, row.Entry, row.Name, address, text));
                if (matches.Count >= limit) return new InstructionSearchResult(matches, scanned, true);
            }
        }
        progress?.Report(scanned);
        return new InstructionSearchResult(matches, scanned, false);
    }

    /// <summary>Matches a byte pattern within runs of address-contiguous instructions.</summary>
    internal static IEnumerable<(long Address, string Text)> MatchBytes(IReadOnlyList<Instruction> instructions, byte?[] pattern)
    {
        var i = 0;
        while (i < instructions.Count)
        {
            // Collect one contiguous run.
            var run = new List<Instruction> { instructions[i] };
            while (i + 1 < instructions.Count && instructions[i + 1].Address == run[^1].End)
                run.Add(instructions[++i]);
            i++;

            var buffer = run.SelectMany(r => r.Bytes).ToArray();
            var owners = run.SelectMany(r => Enumerable.Repeat(r, r.Bytes.Length)).ToArray();
            var baseAddress = run[0].Address;
            for (var start = 0; start + pattern.Length <= buffer.Length; start++)
            {
                var ok = true;
                for (var k = 0; k < pattern.Length && ok; k++)
                    ok = pattern[k] is not { } b || buffer[start + k] == b;
                if (ok) yield return (baseAddress + start, owners[start].Text);
            }
        }
    }
}
