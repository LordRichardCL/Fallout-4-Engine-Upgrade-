namespace FERS.Core.Graphs;

public readonly record struct Point2(double X, double Y);

/// <summary>Input node. If every node has a <see cref="Layer"/>, those layers are used as-is.</summary>
public sealed record LayoutNodeInput(long Id, double Width, double Height, int? Layer = null);

public sealed record LayoutEdgeInput(long From, long To);

/// <summary>Placed node; X/Y is the top-left corner.</summary>
public sealed record LayoutNode(long Id, double X, double Y, double Width, double Height, int Layer)
{
    public double CenterX => X + Width / 2;
    public double CenterY => Y + Height / 2;
    public double Right => X + Width;
    public double Bottom => Y + Height;
}

/// <summary>Routed edge from <see cref="From"/> to <see cref="To"/>. Back edges point upwards (loops, recursion).</summary>
public sealed record LayoutEdge(long From, long To, IReadOnlyList<Point2> Points, bool IsBackEdge, bool IsSelfLoop);

public sealed class LayoutResult
{
    public required IReadOnlyDictionary<long, LayoutNode> Nodes { get; init; }
    public required IReadOnlyList<LayoutEdge> Edges { get; init; }
    public double Width { get; init; }
    public double Height { get; init; }
    public int Crossings { get; init; }
}

public sealed class LayoutOptions
{
    public double LayerSpacing { get; set; } = 56;
    public double NodeSpacing { get; set; } = 28;
    public double Margin { get; set; } = 24;
    public int OrderingPasses { get; set; } = 16;
    public int PositioningPasses { get; set; } = 8;
}

/// <summary>
/// Sugiyama-style layered layout, top to bottom: cycle removal, layering (longest path, or caller-supplied
/// layers), dummy nodes for long edges, barycenter crossing reduction, and iterative coordinate assignment.
/// Deterministic: the same input always yields the same layout.
/// </summary>
public static class LayeredLayout
{
    private sealed class V
    {
        public long Id;
        public bool Dummy;
        public double W, H;
        public int Layer;
        public int Order;
        public double X;
        public readonly List<V> Up = new();
        public readonly List<V> Down = new();
    }

    // A chain from an upper node to a lower node through dummies; Original says how to draw it.
    private sealed record Chain(LayoutEdgeInput Original, List<V> Path, bool Reversed);

    public static LayoutResult Compute(IReadOnlyList<LayoutNodeInput> nodes, IReadOnlyList<LayoutEdgeInput> edges,
        LayoutOptions? options = null, long? rootId = null)
    {
        options ??= new LayoutOptions();
        if (nodes.Count == 0)
            return new LayoutResult { Nodes = new Dictionary<long, LayoutNode>(), Edges = Array.Empty<LayoutEdge>() };

        var byId = new Dictionary<long, V>();
        foreach (var n in nodes)
            byId[n.Id] = new V { Id = n.Id, W = Math.Max(1, n.Width), H = Math.Max(1, n.Height) };
        var validEdges = edges.Where(e => byId.ContainsKey(e.From) && byId.ContainsKey(e.To)).Distinct().ToList();

        // 1. Layers.
        if (nodes.All(n => n.Layer.HasValue))
        {
            var min = nodes.Min(n => n.Layer!.Value);
            foreach (var n in nodes) byId[n.Id].Layer = n.Layer!.Value - min;
        }
        else
        {
            AssignLongestPathLayers(nodes.Select(n => n.Id).ToList(), validEdges, byId, rootId);
        }

        // 2. Chains with dummy nodes so every chain step spans exactly one layer.
        var all = byId.Values.ToList();
        var chains = new List<Chain>();
        var selfLoops = new List<LayoutEdgeInput>();
        var flat = new List<LayoutEdgeInput>();
        long dummyId = -1;
        foreach (var e in validEdges)
        {
            if (e.From == e.To) { selfLoops.Add(e); continue; }
            var a = byId[e.From];
            var b = byId[e.To];
            if (a.Layer == b.Layer) { flat.Add(e); continue; }
            var reversed = a.Layer > b.Layer;
            var (top, bottom) = reversed ? (b, a) : (a, b);
            var path = new List<V> { top };
            for (var layer = top.Layer + 1; layer < bottom.Layer; layer++)
            {
                var d = new V { Id = dummyId--, Dummy = true, W = 1, H = 1, Layer = layer };
                all.Add(d);
                path.Add(d);
            }
            path.Add(bottom);
            for (var i = 0; i + 1 < path.Count; i++)
            {
                path[i].Down.Add(path[i + 1]);
                path[i + 1].Up.Add(path[i]);
            }
            chains.Add(new Chain(e, path, reversed));
        }

        var layerCount = all.Max(v => v.Layer) + 1;
        var layers = Enumerable.Range(0, layerCount).Select(_ => new List<V>()).ToList();
        // Initial order: input order for real nodes (callers pass address/entry order), dummies after their source.
        var inputIndex = nodes.Select((n, i) => (n.Id, i)).ToDictionary(t => t.Id, t => t.i);
        foreach (var v in all.OrderBy(v => v.Dummy ? 1 : 0).ThenBy(v => v.Dummy ? -v.Id : inputIndex[v.Id]))
            layers[v.Layer].Add(v);
        Renumber(layers);

        // 3. Crossing reduction (barycenter sweeps), keeping the best ordering seen.
        var best = Snapshot(layers);
        var bestCrossings = CountCrossings(layers);
        for (var pass = 0; pass < options.OrderingPasses && bestCrossings > 0; pass++)
        {
            var downward = pass % 2 == 0;
            if (downward)
                for (var l = 1; l < layers.Count; l++) SortByBarycenter(layers[l], v => v.Up);
            else
                for (var l = layers.Count - 2; l >= 0; l--) SortByBarycenter(layers[l], v => v.Down);
            Renumber(layers);
            var crossings = CountCrossings(layers);
            if (crossings < bestCrossings)
            {
                bestCrossings = crossings;
                best = Snapshot(layers);
            }
        }
        Restore(layers, best);

        // 4. X coordinates: pack, then pull nodes towards the mean of their neighbours.
        foreach (var layer in layers) Pack(layer, options.NodeSpacing);
        for (var pass = 0; pass < options.PositioningPasses; pass++)
        {
            var downward = pass % 2 == 0;
            var order = downward ? Enumerable.Range(1, layers.Count - 1) : Enumerable.Range(0, layers.Count - 1).Reverse();
            foreach (var l in order)
                Position(layers[l], v => downward ? v.Up : v.Down, v => downward ? v.Down : v.Up, options.NodeSpacing);
        }
        var minX = all.Min(v => v.X - v.W / 2);
        foreach (var v in all) v.X += options.Margin - minX;

        // 5. Y coordinates.
        var layerTop = new double[layers.Count];
        var y = options.Margin;
        for (var l = 0; l < layers.Count; l++)
        {
            layerTop[l] = y;
            y += layers[l].Where(v => !v.Dummy).Select(v => v.H).DefaultIfEmpty(1).Max() + options.LayerSpacing;
        }

        var placed = byId.Values.ToDictionary(v => v.Id,
            v => new LayoutNode(v.Id, v.X - v.W / 2, layerTop[v.Layer], v.W, v.H, v.Layer));

        // 6. Edge routing with spread ports.
        var outPorts = PortOffsets(chains.Select(c => (Node: c.Path[0], Next: c.Path[1])));
        var inPorts = PortOffsets(chains.Select(c => (Node: c.Path[^1], Next: c.Path[^2])));
        var routed = new List<LayoutEdge>();
        foreach (var c in chains)
        {
            var top = placed[c.Path[0].Id];
            var bottom = placed[c.Path[^1].Id];
            var points = new List<Point2> { new(top.X + outPorts[(c.Path[0], c.Path[1])] * top.Width, top.Bottom) };
            foreach (var d in c.Path.Skip(1).Take(c.Path.Count - 2))
            {
                var dy = layerTop[d.Layer];
                points.Add(new Point2(d.X, dy));
                points.Add(new Point2(d.X, dy + LayerHeight(layers[d.Layer])));
            }
            points.Add(new Point2(bottom.X + inPorts[(c.Path[^1], c.Path[^2])] * bottom.Width, bottom.Y));
            if (c.Reversed) points.Reverse();
            routed.Add(new LayoutEdge(c.Original.From, c.Original.To, points, c.Reversed, false));
        }
        foreach (var e in flat)
        {
            var a = placed[e.From];
            var b = placed[e.To];
            var leftToRight = a.CenterX <= b.CenterX;
            var p1 = new Point2(leftToRight ? a.Right : a.X, a.CenterY);
            var p2 = new Point2(leftToRight ? b.X : b.Right, b.CenterY);
            routed.Add(new LayoutEdge(e.From, e.To, new[] { p1, p2 }, false, false));
        }
        foreach (var e in selfLoops)
        {
            var n = placed[e.From];
            var loop = Math.Min(24, options.NodeSpacing * 0.8);
            routed.Add(new LayoutEdge(e.From, e.To, new[]
            {
                new Point2(n.Right, n.Y + n.Height * 0.3),
                new Point2(n.Right + loop, n.Y + n.Height * 0.3),
                new Point2(n.Right + loop, n.Y + n.Height * 0.7),
                new Point2(n.Right, n.Y + n.Height * 0.7)
            }, true, true));
        }

        var width = placed.Values.Max(n => n.Right) + options.Margin + (selfLoops.Count > 0 ? 28 : 0);
        var height = placed.Values.Max(n => n.Bottom) + options.Margin;
        return new LayoutResult { Nodes = placed, Edges = routed, Width = width, Height = height, Crossings = bestCrossings };
    }

    private static double LayerHeight(List<V> layer) => layer.Where(v => !v.Dummy).Select(v => v.H).DefaultIfEmpty(1).Max();

    /// <summary>DFS from the root (then remaining nodes) to find back edges; longest-path layering on the rest.</summary>
    private static void AssignLongestPathLayers(List<long> order, List<LayoutEdgeInput> edges, Dictionary<long, V> byId, long? rootId)
    {
        var successors = order.ToDictionary(id => id, _ => new List<long>());
        foreach (var e in edges.Where(e => e.From != e.To)) successors[e.From].Add(e.To);

        var state = new Dictionary<long, int>(); // 1 = on stack, 2 = done
        var back = new HashSet<(long, long)>();
        var starts = rootId is { } r && successors.ContainsKey(r) ? new[] { r }.Concat(order) : order;
        foreach (var start in starts)
        {
            if (state.ContainsKey(start)) continue;
            // Iterative DFS to survive large functions.
            var stack = new Stack<(long Node, int Next)>();
            stack.Push((start, 0));
            state[start] = 1;
            while (stack.Count > 0)
            {
                var (node, next) = stack.Pop();
                var succ = successors[node];
                if (next < succ.Count)
                {
                    stack.Push((node, next + 1));
                    var to = succ[next];
                    if (!state.TryGetValue(to, out var s)) { state[to] = 1; stack.Push((to, 0)); }
                    else if (s == 1) back.Add((node, to));
                }
                else state[node] = 2;
            }
        }

        var forward = edges.Where(e => e.From != e.To && !back.Contains((e.From, e.To))).ToList();
        var indegree = order.ToDictionary(id => id, _ => 0);
        var outs = order.ToDictionary(id => id, _ => new List<long>());
        foreach (var e in forward) { indegree[e.To]++; outs[e.From].Add(e.To); }
        var layer = order.ToDictionary(id => id, _ => 0);
        var queue = new Queue<long>(order.Where(id => indegree[id] == 0));
        while (queue.Count > 0)
        {
            var id = queue.Dequeue();
            foreach (var to in outs[id])
            {
                layer[to] = Math.Max(layer[to], layer[id] + 1);
                if (--indegree[to] == 0) queue.Enqueue(to);
            }
        }
        foreach (var id in order) byId[id].Layer = layer[id];
    }

    private static void SortByBarycenter(List<V> layer, Func<V, List<V>> neighbours)
    {
        var keyed = layer.Select(v =>
        {
            var n = neighbours(v);
            return (V: v, Key: n.Count == 0 ? v.Order : n.Average(u => (double)u.Order));
        }).OrderBy(t => t.Key).ThenBy(t => t.V.Order).Select(t => t.V).ToList();
        layer.Clear();
        layer.AddRange(keyed);
    }

    private static void Renumber(List<List<V>> layers)
    {
        foreach (var layer in layers)
            for (var i = 0; i < layer.Count; i++) layer[i].Order = i;
    }

    private static List<List<V>> Snapshot(List<List<V>> layers) => layers.Select(l => l.ToList()).ToList();

    private static void Restore(List<List<V>> layers, List<List<V>> snapshot)
    {
        for (var i = 0; i < layers.Count; i++) { layers[i].Clear(); layers[i].AddRange(snapshot[i]); }
        Renumber(layers);
    }

    private static int CountCrossings(List<List<V>> layers)
    {
        var total = 0;
        for (var l = 0; l + 1 < layers.Count; l++)
            total += CountPairs(layers[l].SelectMany(u => u.Down.Select(v => (u.Order, v.Order))).ToList());
        return total;
    }

    private static int CountPairs(List<(int Upper, int Lower)> pairs)
    {
        var count = 0;
        for (var i = 0; i < pairs.Count; i++)
            for (var j = i + 1; j < pairs.Count; j++)
                if ((pairs[i].Upper - pairs[j].Upper) * (pairs[i].Lower - pairs[j].Lower) < 0) count++;
        return count;
    }

    /// <summary>Gap between neighbours: full spacing between real nodes, much less next to edge bend points.</summary>
    private static double Gap(V a, V b, double spacing) => a.Dummy || b.Dummy ? Math.Max(6, spacing * 0.3) : spacing;

    private static void Pack(List<V> layer, double spacing)
    {
        for (var i = 0; i < layer.Count; i++)
            layer[i].X = i == 0 ? layer[i].W / 2 : layer[i - 1].X + layer[i - 1].W / 2 + Gap(layer[i - 1], layer[i], spacing) + layer[i].W / 2;
    }

    /// <summary>
    /// Places a layer's nodes as close as possible (least squares) to the mean x of their neighbours while
    /// keeping their order and minimum gaps. With y_i = x_i − G_i (G = cumulative minimum offsets) the
    /// constraints become y_i ≤ y_{i+1}, so this is isotonic regression, solved exactly by
    /// pool-adjacent-violators. Unlike greedy left-to-right packing it has no drift in either direction.
    /// </summary>
    private static void Position(List<V> layer, Func<V, List<V>> primary, Func<V, List<V>> secondary, double spacing)
    {
        var count = layer.Count;
        if (count == 0) return;

        var offset = new double[count];
        for (var i = 1; i < count; i++)
            offset[i] = offset[i - 1] + layer[i - 1].W / 2 + Gap(layer[i - 1], layer[i], spacing) + layer[i].W / 2;

        // Blocks of pooled values: (mean, weight, count).
        var means = new double[count];
        var weights = new double[count];
        var sizes = new int[count];
        var blocks = 0;
        for (var i = 0; i < count; i++)
        {
            var v = layer[i];
            var n = primary(v).Count > 0 ? primary(v) : secondary(v);
            var desired = n.Count == 0 ? v.X : n.Average(u => u.X);
            // Real nodes resist movement more than edge bend points, which keeps boxes aligned.
            var weight = v.Dummy ? 0.5 : 1.0;
            means[blocks] = desired - offset[i];
            weights[blocks] = weight;
            sizes[blocks] = 1;
            blocks++;
            while (blocks > 1 && means[blocks - 2] > means[blocks - 1])
            {
                var w = weights[blocks - 2] + weights[blocks - 1];
                means[blocks - 2] = (means[blocks - 2] * weights[blocks - 2] + means[blocks - 1] * weights[blocks - 1]) / w;
                weights[blocks - 2] = w;
                sizes[blocks - 2] += sizes[blocks - 1];
                blocks--;
            }
        }

        var index = 0;
        for (var b = 0; b < blocks; b++)
            for (var k = 0; k < sizes[b]; k++, index++)
                layer[index].X = means[b] + offset[index];
    }

    /// <summary>Fractional port positions (0..1 of node width), spread by the x order of the neighbour.</summary>
    private static Dictionary<(V, V), double> PortOffsets(IEnumerable<(V Node, V Next)> ends)
    {
        var result = new Dictionary<(V, V), double>();
        foreach (var group in ends.GroupBy(e => e.Node))
        {
            var sorted = group.Select(g => g.Next).Distinct().OrderBy(n => n.X).ToList();
            for (var i = 0; i < sorted.Count; i++) result[(group.Key, sorted[i])] = (i + 1.0) / (sorted.Count + 1.0);
        }
        return result;
    }
}
