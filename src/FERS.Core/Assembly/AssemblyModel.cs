using System.Globalization;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace FERS.Core.Assembly;

/// <summary>One disassembled instruction (Ghidra syntax).</summary>
public sealed record Instruction(long Address, byte[] Bytes, string Text)
{
    public string Mnemonic => Text.Split(' ', 2)[0];
    public string Operands => Text.Contains(' ') ? Text.Split(' ', 2)[1] : "";
    public long End => Address + Math.Max(1, Bytes.Length);
    public string BytesHex => string.Join(" ", Bytes.Select(b => b.ToString("X2")));

    public bool IsCall => Mnemonic.Equals("CALL", StringComparison.OrdinalIgnoreCase);
    public bool IsReturn => Mnemonic.StartsWith("RET", StringComparison.OrdinalIgnoreCase);
    public bool IsJump => Mnemonic.StartsWith('J') || Mnemonic.StartsWith('j');

    /// <summary>A literal target operand such as "CALL 0x140001e60"; null for register or memory operands.</summary>
    public long? DirectTarget
    {
        get
        {
            if (!IsCall && !IsJump) return null;
            var op = Operands.Trim();
            if (!op.StartsWith("0x", StringComparison.OrdinalIgnoreCase)) return null;
            return long.TryParse(op[2..], NumberStyles.HexNumber, null, out var v) ? v : null;
        }
    }
}

public static class AssemblyListing
{
    // "0x1400010A0  48 89 E5<padding>  MOV RBP,RSP" (as written by ExportImporter.FormatAssembly).
    private static readonly Regex Line = new(
        @"^0x(?<addr>[0-9A-Fa-f]+)  (?<bytes>[0-9A-Fa-f]{2}(?: [0-9A-Fa-f]{2})*)?\s{2,}(?<text>\S.*)$",
        RegexOptions.Compiled | RegexOptions.CultureInvariant);

    public static IReadOnlyList<Instruction> Parse(string? listing)
    {
        var result = new List<Instruction>();
        if (string.IsNullOrEmpty(listing)) return result;
        foreach (var raw in listing.Split('\n'))
        {
            var m = Line.Match(raw.TrimEnd('\r'));
            if (!m.Success) continue;
            var address = long.Parse(m.Groups["addr"].Value, NumberStyles.HexNumber, CultureInfo.InvariantCulture);
            var bytes = m.Groups["bytes"].Success
                ? m.Groups["bytes"].Value.Split(' ').Select(b => byte.Parse(b, NumberStyles.HexNumber, CultureInfo.InvariantCulture)).ToArray()
                : Array.Empty<byte>();
            result.Add(new Instruction(address, bytes, m.Groups["text"].Value.TrimEnd()));
        }
        return result;
    }
}

public sealed record BlockEdge(long To, string Kind);

/// <summary>A basic block from Ghidra's BasicBlockModel. <see cref="End"/> is the last address in the block (inclusive).</summary>
public sealed record BasicBlock(long Start, long End, IReadOnlyList<BlockEdge> Successors)
{
    public bool Contains(long address) => address >= Start && address <= End;

    public static IReadOnlyList<BasicBlock> ParseJson(string? json)
    {
        if (string.IsNullOrWhiteSpace(json)) return Array.Empty<BasicBlock>();
        using var doc = JsonDocument.Parse(json);
        var blocks = new List<BasicBlock>();
        foreach (var b in doc.RootElement.EnumerateArray())
        {
            var succ = new List<BlockEdge>();
            if (b.TryGetProperty("succ", out var s))
                foreach (var e in s.EnumerateArray())
                    succ.Add(new BlockEdge(e[0].GetInt64(), e[1].GetString() ?? "other"));
            blocks.Add(new BasicBlock(b.GetProperty("start").GetInt64(), b.GetProperty("end").GetInt64(), succ));
        }
        return blocks.OrderBy(b => b.Start).ToList();
    }

    /// <summary>Groups a function's instructions by the block that contains them.</summary>
    public static IReadOnlyDictionary<long, IReadOnlyList<Instruction>> Assign(
        IReadOnlyList<BasicBlock> blocks, IReadOnlyList<Instruction> instructions)
    {
        var map = blocks.ToDictionary(b => b.Start, _ => (IReadOnlyList<Instruction>)new List<Instruction>());
        foreach (var ins in instructions)
        {
            var block = blocks.FirstOrDefault(b => b.Contains(ins.Address));
            if (block is not null) ((List<Instruction>)map[block.Start]).Add(ins);
        }
        return map;
    }
}
