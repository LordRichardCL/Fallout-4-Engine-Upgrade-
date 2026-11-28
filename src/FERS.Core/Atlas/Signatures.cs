using System.Globalization;
using System.Text.RegularExpressions;
using FERS.Core.Assembly;
using FERS.Core.Data;

namespace FERS.Core.Atlas;

/// <summary>
/// A byte pattern identifying a function. Wildcards (null) cover bytes that change when code or data moves:
/// call/jump displacements and RIP-relative or absolute address operands.
/// </summary>
public sealed record ByteSignature(long FunctionId, long Entry, IReadOnlyList<byte?> Bytes, bool Unique, int MatchCount, string? Problem)
{
    public string EntryHex => Hex.Va(Entry);
    public int Length => Bytes.Count;
    public int Wildcards => Bytes.Count(b => b is null);
    public string Pattern => string.Join(" ", Bytes.Select(b => b is { } v ? v.ToString("X2") : "??"));
}

/// <summary>
/// All function code of a profile as contiguous byte runs, built once and reused for uniqueness checks.
/// </summary>
public sealed class CodeIndex
{
    private readonly List<(long FunctionId, long Start, byte[] Bytes)> _runs = new();

    public static CodeIndex Build(FersDatabase db, CancellationToken cancellationToken = default)
    {
        var index = new CodeIndex();
        foreach (var row in db.EnumerateAssembly())
        {
            cancellationToken.ThrowIfCancellationRequested();
            var instructions = AssemblyListing.Parse(row.Text);
            var i = 0;
            while (i < instructions.Count)
            {
                var start = instructions[i].Address;
                var bytes = new List<byte>(instructions[i].Bytes);
                while (i + 1 < instructions.Count && instructions[i + 1].Address == instructions[i].End)
                {
                    i++;
                    bytes.AddRange(instructions[i].Bytes);
                }
                index._runs.Add((row.FunctionId, start, bytes.ToArray()));
                i++;
            }
        }
        return index;
    }

    /// <summary>Addresses where the pattern matches anywhere in the indexed code.</summary>
    public List<long> FindAll(IReadOnlyList<byte?> pattern, int stopAfter = 2)
    {
        var hits = new List<long>();
        var anchor = -1;
        for (var k = 0; k < pattern.Count; k++) if (pattern[k] is not null) { anchor = k; break; }
        if (anchor < 0) return hits;
        var anchorByte = pattern[anchor]!.Value;

        foreach (var (_, start, bytes) in _runs)
        {
            if (bytes.Length < pattern.Count) continue;
            var lastStart = bytes.Length - pattern.Count;   // last valid pattern start in this run
            for (var p = Array.IndexOf(bytes, anchorByte, anchor, lastStart + 1); p >= 0;
                 p = p + 1 <= lastStart + anchor ? Array.IndexOf(bytes, anchorByte, p + 1, lastStart + anchor - p) : -1)
            {
                var s = p - anchor;
                var ok = true;
                for (var k = 0; k < pattern.Count && ok; k++)
                    ok = pattern[k] is not { } b || bytes[s + k] == b;
                if (!ok) continue;
                hits.Add(start + s);
                if (hits.Count >= stopAfter) return hits;
            }
        }
        return hits;
    }
}

public static class SignatureGenerator
{
    private static readonly Regex HexLiteral = new(@"0x[0-9a-fA-F]+", RegexOptions.Compiled);

    /// <summary>
    /// Instruction bytes with relocation-sensitive bytes wildcarded. For every address-like literal in the
    /// instruction text (a value inside the image), the byte positions holding it are found by encoding it the
    /// ways x64 can: rel32 relative to the next instruction, absolute 64-bit and absolute 32-bit. Only bytes that
    /// actually match one of these encodings are wildcarded, so the mask is exact, not a guess.
    /// </summary>
    public static byte?[] Mask(Instruction ins, long imageBase, long imageEnd)
    {
        var masked = ins.Bytes.Select(b => (byte?)b).ToArray();
        foreach (Match m in HexLiteral.Matches(ins.Text))
        {
            if (!long.TryParse(m.Value[2..], NumberStyles.HexNumber, CultureInfo.InvariantCulture, out var value)) continue;
            if (value < imageBase || value >= imageEnd) continue;

            var encodings = new List<byte[]>();
            var rel = value - ins.End;
            if (rel is >= int.MinValue and <= int.MaxValue) encodings.Add(BitConverter.GetBytes((int)rel));
            encodings.Add(BitConverter.GetBytes(value));
            if (value <= uint.MaxValue) encodings.Add(BitConverter.GetBytes((uint)value));

            foreach (var enc in encodings)
                for (var pos = 0; pos + enc.Length <= ins.Bytes.Length; pos++)
                {
                    var match = true;
                    for (var k = 0; k < enc.Length && match; k++) match = ins.Bytes[pos + k] == enc[k];
                    if (!match) continue;
                    for (var k = 0; k < enc.Length; k++) masked[pos + k] = null;
                }
        }
        return masked;
    }

    /// <summary>
    /// Shortest prefix of the function (whole instructions, at least <paramref name="minLength"/> bytes) that matches
    /// exactly once in the indexed code, at the function entry.
    /// </summary>
    public static ByteSignature ForFunction(FersDatabase db, CodeIndex index, long functionId, int minLength = 16, int maxLength = 96)
    {
        var detail = db.GetDetail(functionId) ?? throw new ArgumentException($"function {functionId} not found");
        var entry = detail.Summary.Entry;
        var imageBase = FunctionResolver.ImageBase(db);
        var blocks = db.GetMemoryBlocks();
        var imageEnd = blocks.Count > 0 ? blocks.Max(b => b.End) + 1 : imageBase + 0x10000000;

        var instructions = AssemblyListing.Parse(detail.Assembly);
        if (instructions.Count == 0 || instructions[0].Address != entry)
            return new ByteSignature(functionId, entry, Array.Empty<byte?>(), false, 0, "no instructions at the function entry");

        var pattern = new List<byte?>();
        var expected = entry;
        foreach (var ins in instructions)
        {
            if (ins.Address != expected) break;   // stop at the first gap: signatures cover contiguous code only
            pattern.AddRange(Mask(ins, imageBase, imageEnd));
            expected = ins.End;
            // Needs enough length and enough fixed bytes to mean anything before uniqueness is tested.
            if (pattern.Count >= minLength && pattern.Count(b => b is not null) >= 6)
            {
                var hits = index.FindAll(pattern);
                if (hits.Count == 1 && hits[0] == entry)
                    return new ByteSignature(functionId, entry, pattern.ToArray(), true, 1, null);
            }
            if (pattern.Count >= maxLength) break;
        }

        var finalHits = pattern.Count == 0 ? 0 : index.FindAll(pattern).Count;
        if (finalHits == 1 && pattern.Count(b => b is not null) >= 6)   // whole (short) function is unique
            return new ByteSignature(functionId, entry, pattern.ToArray(), true, 1, null);
        var problem = pattern.Count >= maxLength
            ? $"not unique within {maxLength} bytes ({finalHits}+ matches)"
            : $"function code ends before the pattern became unique ({finalHits}+ matches)";
        return new ByteSignature(functionId, entry, pattern.ToArray(), false, finalHits, problem);
    }
}
