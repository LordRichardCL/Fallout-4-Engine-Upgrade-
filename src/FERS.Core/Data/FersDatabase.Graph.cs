using FERS.Core.Assembly;

namespace FERS.Core.Data;

public sealed record AssemblyRow(long FunctionId, long Entry, string Name, string Text);

/// <summary>A function-to-function call relationship, aggregated over call sites.</summary>
public sealed record CallLink(long CallerId, long CalleeId, int CallSites);

public sealed partial class FersDatabase
{
    public IReadOnlyList<BasicBlock> GetBlocks(long functionId)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = "SELECT json FROM cfg WHERE function_id=$id";
        cmd.Parameters.AddWithValue("$id", functionId);
        return BasicBlock.ParseJson(cmd.ExecuteScalar() as string);
    }

    /// <summary>Streams every function's assembly listing. <paramref name="containsText"/> pre-filters in SQL (case-insensitive).</summary>
    public IEnumerable<AssemblyRow> EnumerateAssembly(string? containsText = null)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = """
            SELECT f.id, f.entry, COALESCE(NULLIF(an.user_name,''), f.name), a.text
            FROM assembly a JOIN functions f ON f.id = a.function_id
            LEFT JOIN annotations an ON an.entry = f.entry
            """ + (containsText is null ? "" : " WHERE a.text LIKE $like ESCAPE '\\'") + " ORDER BY f.entry";
        if (containsText is not null) cmd.Parameters.AddWithValue("$like", "%" + EscapeLike(containsText) + "%");
        using var r = cmd.ExecuteReader();
        while (r.Read())
            yield return new AssemblyRow(r.GetInt64(0), r.GetInt64(1), r.GetString(2), r.IsDBNull(3) ? "" : r.GetString(3));
    }

    /// <summary>Resolved call links leaving (<paramref name="outgoing"/> = true) or entering the given functions.</summary>
    public IReadOnlyList<CallLink> GetCallLinks(IReadOnlyCollection<long> functionIds, bool outgoing)
    {
        var links = new List<CallLink>();
        if (functionIds.Count == 0) return links;
        using var c = Open();
        var column = outgoing ? "caller_id" : "callee_id";
        // Chunk to stay well below SQLite's parameter limit.
        foreach (var chunk in functionIds.Chunk(500))
        {
            using var cmd = c.CreateCommand();
            var names = chunk.Select((_, i) => "$p" + i).ToArray();
            for (var i = 0; i < chunk.Length; i++) cmd.Parameters.AddWithValue(names[i], chunk[i]);
            cmd.CommandText = $"""
                SELECT caller_id, callee_id, COUNT(*) FROM calls
                WHERE callee_id IS NOT NULL AND {column} IN ({string.Join(",", names)})
                GROUP BY caller_id, callee_id
                """;
            using var r = cmd.ExecuteReader();
            while (r.Read()) links.Add(new CallLink(r.GetInt64(0), r.GetInt64(1), r.GetInt32(2)));
        }
        return links;
    }

    /// <summary>Number of call sites per function whose target could not be resolved (indirect calls).</summary>
    public IReadOnlyDictionary<long, int> GetUnresolvedCallCounts(IReadOnlyCollection<long> functionIds)
    {
        var result = new Dictionary<long, int>();
        if (functionIds.Count == 0) return result;
        using var c = Open();
        foreach (var chunk in functionIds.Chunk(500))
        {
            using var cmd = c.CreateCommand();
            var names = chunk.Select((_, i) => "$p" + i).ToArray();
            for (var i = 0; i < chunk.Length; i++) cmd.Parameters.AddWithValue(names[i], chunk[i]);
            cmd.CommandText = $"""
                SELECT caller_id, COUNT(*) FROM calls
                WHERE kind IN ('indirect','indirect_tailcall') AND caller_id IN ({string.Join(",", names)})
                GROUP BY caller_id
                """;
            using var r = cmd.ExecuteReader();
            while (r.Read()) result[r.GetInt64(0)] = r.GetInt32(1);
        }
        return result;
    }

    public IReadOnlyList<FunctionSummary> GetSummaries(IReadOnlyCollection<long> functionIds)
    {
        var list = new List<FunctionSummary>();
        if (functionIds.Count == 0) return list;
        using var c = Open();
        foreach (var chunk in functionIds.Chunk(500))
        {
            using var cmd = c.CreateCommand();
            var names = chunk.Select((_, i) => "$p" + i).ToArray();
            for (var i = 0; i < chunk.Length; i++) cmd.Parameters.AddWithValue(names[i], chunk[i]);
            cmd.CommandText = $"SELECT {SummaryColumns} FROM functions f LEFT JOIN annotations a ON a.entry = f.entry WHERE f.id IN ({string.Join(",", names)})";
            using var r = cmd.ExecuteReader();
            while (r.Read()) list.Add(ReadSummary(r));
        }
        return list;
    }
}
