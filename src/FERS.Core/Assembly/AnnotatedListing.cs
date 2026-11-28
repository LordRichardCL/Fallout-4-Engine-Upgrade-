using System.Text;
using FERS.Core.Data;

namespace FERS.Core.Assembly;

/// <summary>A listing with block headers and resolved call/jump target names, plus a line index for navigation.</summary>
public sealed class AnnotatedListing
{
    public required string Text { get; init; }

    /// <summary>1-based line number of each instruction address.</summary>
    public required IReadOnlyDictionary<long, int> LineOfAddress { get; init; }

    /// <summary>1-based line number of each block header.</summary>
    public required IReadOnlyDictionary<long, int> LineOfBlock { get; init; }

    public static AnnotatedListing Build(IReadOnlyList<Instruction> instructions, IReadOnlyList<BasicBlock> blocks,
        IReadOnlyDictionary<long, string> functionNames, string functionName)
    {
        var sb = new StringBuilder();
        var line = 1;
        var lineOfAddress = new Dictionary<long, int>();
        var lineOfBlock = new Dictionary<long, int>();
        var blockStarts = blocks.ToDictionary(b => b.Start);
        var predecessors = blocks
            .SelectMany(b => b.Successors.Select(s => (From: b.Start, s.To)))
            .GroupBy(p => p.To)
            .ToDictionary(g => g.Key, g => g.Select(p => p.From).Distinct().OrderBy(x => x).ToList());

        void Append(string text) { sb.AppendLine(text); line++; }

        Append($"; {functionName}");
        Append($"; {instructions.Count} instructions, {blocks.Count} basic blocks");

        foreach (var ins in instructions)
        {
            if (blockStarts.TryGetValue(ins.Address, out var block))
            {
                Append("");
                lineOfBlock[block.Start] = line;
                var from = predecessors.TryGetValue(block.Start, out var p)
                    ? " ← " + string.Join(", ", p.Select(Hex.Va))
                    : "";
                var to = block.Successors.Count > 0
                    ? " → " + string.Join(", ", block.Successors.Select(s => $"{Hex.Va(s.To)} ({s.Kind})"))
                    : "";
                Append($"; ── block {Hex.Va(block.Start)}{from}{to}");
            }

            lineOfAddress[ins.Address] = line;
            var comment = "";
            if (ins.DirectTarget is { } target)
            {
                if (functionNames.TryGetValue(target, out var name)) comment = "    ; → " + name;
                else if (blockStarts.ContainsKey(target)) comment = "    ; → block " + Hex.Va(target);
            }
            else if (ins.IsCall)
            {
                comment = "    ; → indirect (target unresolved)";
            }
            Append($"{Hex.Va(ins.Address)}  {ins.BytesHex,-30}  {ins.Text}{comment}");
        }
        return new AnnotatedListing { Text = sb.ToString().TrimEnd(), LineOfAddress = lineOfAddress, LineOfBlock = lineOfBlock };
    }
}
