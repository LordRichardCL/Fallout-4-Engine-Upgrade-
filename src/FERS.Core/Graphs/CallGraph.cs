using FERS.Core.Data;

namespace FERS.Core.Graphs;

/// <summary>A function in a call graph. Depth &lt; 0 = caller side, 0 = root, &gt; 0 = callee side.</summary>
public sealed record CallGraphNode(
    long Id, long Entry, string Name, int Depth, bool IsRoot, bool IsThunk, int UnresolvedCalls,
    bool HasMoreCallers, bool HasMoreCallees, bool IsAnnotated)
{
    public string EntryHex => Hex.Va(Entry);
}

public sealed record CallGraphEdge(long From, long To, int CallSites);

public sealed class CallGraph
{
    public required long RootId { get; init; }
    public required IReadOnlyList<CallGraphNode> Nodes { get; init; }
    public required IReadOnlyList<CallGraphEdge> Edges { get; init; }

    /// <summary>True when the node limit stopped the expansion; boundary nodes carry HasMore* flags.</summary>
    public bool Truncated { get; init; }

    /// <summary>For path graphs: the paths found (each a list of function ids from source to target).</summary>
    public IReadOnlyList<IReadOnlyList<long>> Paths { get; init; } = Array.Empty<IReadOnlyList<long>>();
}

public sealed class CallGraphOptions
{
    public int CallerDepth { get; set; } = 1;
    public int CalleeDepth { get; set; } = 2;
    public int MaxNodes { get; set; } = 120;
}

/// <summary>
/// Builds call graphs from resolved direct calls only. Indirect calls (virtual dispatch, function
/// pointers) have no known target and are reported per node as UnresolvedCalls, never guessed.
/// </summary>
public static class CallGraphBuilder
{
    public static CallGraph Neighborhood(FersDatabase db, long rootId, CallGraphOptions options)
    {
        var depth = new Dictionary<long, int> { [rootId] = 0 };
        var truncated = false;
        var max = Math.Max(1, options.MaxNodes);

        void Expand(bool outgoing, int levels)
        {
            var frontier = new List<long> { rootId };
            for (var level = 1; level <= levels && frontier.Count > 0; level++)
            {
                var links = db.GetCallLinks(frontier, outgoing);
                var candidates = links
                    .GroupBy(l => outgoing ? l.CalleeId : l.CallerId)
                    .Where(g => !depth.ContainsKey(g.Key))
                    .OrderByDescending(g => g.Sum(l => l.CallSites))
                    .ThenBy(g => g.Key)
                    .Select(g => g.Key)
                    .ToList();
                var next = new List<long>();
                foreach (var id in candidates)
                {
                    if (depth.Count >= max) { truncated = true; break; }
                    depth[id] = outgoing ? level : -level;
                    next.Add(id);
                }
                frontier = next;
            }
        }

        Expand(outgoing: true, Math.Max(0, options.CalleeDepth));
        Expand(outgoing: false, Math.Max(0, options.CallerDepth));
        return Materialize(db, rootId, depth, truncated, Array.Empty<IReadOnlyList<long>>());
    }

    /// <summary>
    /// Shortest call paths from <paramref name="fromId"/> to <paramref name="toId"/> along resolved
    /// calls (breadth-first, so every returned path has the minimum length found).
    /// </summary>
    public static IReadOnlyList<IReadOnlyList<long>> FindPaths(FersDatabase db, long fromId, long toId,
        int maxDepth = 8, int maxPaths = 25, int maxVisited = 50_000, CancellationToken cancellationToken = default)
    {
        if (fromId == toId) return new[] { (IReadOnlyList<long>)new[] { fromId } };

        var parents = new Dictionary<long, List<long>> { [fromId] = new() };
        var frontier = new List<long> { fromId };
        var found = false;
        for (var level = 1; level <= maxDepth && frontier.Count > 0 && !found; level++)
        {
            cancellationToken.ThrowIfCancellationRequested();
            var nextLevel = new Dictionary<long, List<long>>();
            foreach (var link in db.GetCallLinks(frontier, outgoing: true))
            {
                if (parents.ContainsKey(link.CalleeId)) continue; // reached at a shorter distance already
                if (!nextLevel.TryGetValue(link.CalleeId, out var list)) nextLevel[link.CalleeId] = list = new List<long>();
                if (!list.Contains(link.CallerId)) list.Add(link.CallerId);
            }
            foreach (var (id, list) in nextLevel) parents[id] = list;
            found = nextLevel.ContainsKey(toId);
            frontier = nextLevel.Keys.OrderBy(k => k).ToList();
            if (parents.Count > maxVisited) break;
        }
        if (!found) return Array.Empty<IReadOnlyList<long>>();

        var paths = new List<IReadOnlyList<long>>();
        var stack = new List<long> { toId };
        void Walk(long node)
        {
            if (paths.Count >= maxPaths) return;
            if (node == fromId)
            {
                paths.Add(Enumerable.Reverse(stack).ToList());
                return;
            }
            foreach (var parent in parents[node].OrderBy(p => p))
            {
                stack.Add(parent);
                Walk(parent);
                stack.RemoveAt(stack.Count - 1);
            }
        }
        Walk(toId);
        return paths;
    }

    /// <summary>A graph containing exactly the nodes and edges of the given paths.</summary>
    public static CallGraph FromPaths(FersDatabase db, long fromId, IReadOnlyList<IReadOnlyList<long>> paths)
    {
        var depth = new Dictionary<long, int> { [fromId] = 0 };
        var pathEdges = new HashSet<(long, long)>();
        foreach (var path in paths)
            for (var i = 0; i < path.Count; i++)
            {
                depth[path[i]] = depth.TryGetValue(path[i], out var d) ? Math.Min(d, i) : i;
                if (i > 0) pathEdges.Add((path[i - 1], path[i]));
            }
        return Materialize(db, fromId, depth, false, paths, pathEdges);
    }

    private static CallGraph Materialize(FersDatabase db, long rootId, Dictionary<long, int> depth, bool truncated,
        IReadOnlyList<IReadOnlyList<long>> paths, HashSet<(long, long)>? onlyEdges = null)
    {
        var ids = depth.Keys.ToList();
        var summaries = db.GetSummaries(ids).ToDictionary(s => s.Id);
        var outgoing = db.GetCallLinks(ids, outgoing: true);
        var incoming = db.GetCallLinks(ids, outgoing: false);
        var unresolved = db.GetUnresolvedCallCounts(ids);

        var edges = outgoing
            .Where(l => depth.ContainsKey(l.CalleeId))
            .Where(l => onlyEdges is null || onlyEdges.Contains((l.CallerId, l.CalleeId)))
            .Select(l => new CallGraphEdge(l.CallerId, l.CalleeId, l.CallSites))
            .OrderBy(e => e.From).ThenBy(e => e.To)
            .ToList();
        var moreCallees = outgoing.Where(l => !depth.ContainsKey(l.CalleeId)).Select(l => l.CallerId).ToHashSet();
        var moreCallers = incoming.Where(l => !depth.ContainsKey(l.CallerId)).Select(l => l.CalleeId).ToHashSet();

        var nodes = ids
            .Where(summaries.ContainsKey)
            .Select(id =>
            {
                var s = summaries[id];
                return new CallGraphNode(id, s.Entry, s.DisplayName, depth[id], id == rootId, s.IsThunk,
                    unresolved.GetValueOrDefault(id), moreCallers.Contains(id), moreCallees.Contains(id), s.HasAnnotation);
            })
            .OrderBy(n => n.Depth).ThenBy(n => n.Entry)
            .ToList();

        return new CallGraph { RootId = rootId, Nodes = nodes, Edges = edges, Truncated = truncated, Paths = paths };
    }
}
