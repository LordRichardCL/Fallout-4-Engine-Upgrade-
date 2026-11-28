using System.Text;
using FERS.Core.Assembly;
using FERS.Core.Data;

namespace FERS.Core.Graphs;

/// <summary>Writes graphs in Graphviz DOT format (render with e.g. <c>dot -Tsvg graph.dot -o graph.svg</c>).</summary>
public static class DotWriter
{
    public static string CallGraph(CallGraph graph, string title)
    {
        var sb = new StringBuilder();
        sb.AppendLine($"digraph \"{Escape(title)}\" {{");
        sb.AppendLine("  rankdir=TB; bgcolor=\"#11151B\";");
        sb.AppendLine("  node [shape=box, style=\"rounded,filled\", fillcolor=\"#222B36\", color=\"#394553\", fontcolor=\"#E7EDF5\", fontname=\"Consolas\", fontsize=10];");
        sb.AppendLine("  edge [color=\"#6E7C8C\", fontcolor=\"#9AA8B8\", fontname=\"Consolas\", fontsize=9];");
        foreach (var n in graph.Nodes)
        {
            var parts = new List<string> { n.Name, n.EntryHex };
            if (n.UnresolvedCalls > 0) parts.Add($"+{n.UnresolvedCalls} indirect");
            var label = string.Join("\\n", parts.Select(Escape));
            var extra = n.IsRoot ? ", color=\"#69C58A\", penwidth=2" : n.IsThunk ? ", style=\"rounded,dashed,filled\"" : "";
            sb.AppendLine($"  f{n.Id} [label=\"{label}\"{extra}];");
        }
        foreach (var e in graph.Edges)
            sb.AppendLine($"  f{e.From} -> f{e.To}" + (e.CallSites > 1 ? $" [label=\"×{e.CallSites}\"]" : "") + ";");
        sb.AppendLine("}");
        return sb.ToString();
    }

    public static string ControlFlow(IReadOnlyList<BasicBlock> blocks,
        IReadOnlyDictionary<long, IReadOnlyList<Instruction>> instructions, string title)
    {
        var sb = new StringBuilder();
        sb.AppendLine($"digraph \"{Escape(title)}\" {{");
        sb.AppendLine("  rankdir=TB; bgcolor=\"#11151B\";");
        sb.AppendLine("  node [shape=box, style=filled, fillcolor=\"#0D1117\", color=\"#394553\", fontcolor=\"#D6DEE8\", fontname=\"Consolas\", fontsize=9];");
        foreach (var b in blocks)
        {
            var lines = new List<string> { Hex.Va(b.Start) + ":" };
            if (instructions.TryGetValue(b.Start, out var list))
                lines.AddRange(list.Select(i => i.Text));
            var label = string.Join("\\l", lines.Select(Escape)) + "\\l";
            sb.AppendLine($"  b{b.Start:x} [label=\"{label}\"];");
        }
        foreach (var b in blocks)
            foreach (var s in b.Successors)
            {
                var color = s.Kind switch { "taken" => "#69C58A", "fallthrough" => "#E06C75", "switch" => "#C792EA", _ => "#6E7C8C" };
                sb.AppendLine($"  b{b.Start:x} -> b{s.To:x} [color=\"{color}\"];");
            }
        sb.AppendLine("}");
        return sb.ToString();
    }

    /// <summary>Escapes text for a quoted DOT string (backslashes and double quotes).</summary>
    internal static string Escape(string text) => text.Replace("\\", "\\\\").Replace("\"", "\\\"");
}
