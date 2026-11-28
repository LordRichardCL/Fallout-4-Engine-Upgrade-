using System.Text.Json;
using FERS.Core.Systems;

namespace FERS.Core.Data;

public sealed record SubsystemCount(string SubsystemId, int Strong, int Moderate, int Inferred, int AnyMembership)
{
    public int PrimaryTotal => Strong + Moderate + Inferred;
}

public sealed record SubsystemMember(FunctionSummary Function, double Score, string Level, bool IsPrimary, IReadOnlyList<Evidence> Evidence)
{
    public string EvidenceSummary => string.Join("; ", Evidence.GroupBy(e => e.Type).Select(g => $"{g.Count()} {g.Key}"));
}

public sealed partial class FersDatabase
{
    public bool HasClassification => GetMeta("classified_utc") is not null;

    /// <summary>Per subsystem: primary assignments by evidence level, plus any (non-primary) membership.</summary>
    public IReadOnlyList<SubsystemCount> GetSubsystemCounts()
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = """
            SELECT subsystem,
                   SUM(is_primary = 1 AND level = 'Strong'),
                   SUM(is_primary = 1 AND level = 'Moderate'),
                   SUM(is_primary = 1 AND level = 'Inferred'),
                   COUNT(*)
            FROM classification GROUP BY subsystem
            """;
        var list = new List<SubsystemCount>();
        using var r = cmd.ExecuteReader();
        while (r.Read()) list.Add(new SubsystemCount(r.GetString(0), r.GetInt32(1), r.GetInt32(2), r.GetInt32(3), r.GetInt32(4)));
        return list;
    }

    public IReadOnlyList<SubsystemMember> GetSubsystemMembers(string subsystemId, bool primaryOnly, bool includeInferred, int limit = 5000)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = $"""
            SELECT {SummaryColumns}, cl.score, cl.level, cl.is_primary, cl.evidence
            FROM classification cl JOIN functions f ON f.id = cl.function_id LEFT JOIN annotations a ON a.entry = f.entry
            WHERE cl.subsystem = $s
            """ + (primaryOnly ? " AND cl.is_primary = 1" : "") + (includeInferred ? "" : " AND cl.level <> 'Inferred'") +
            " ORDER BY cl.score DESC, f.entry LIMIT $limit";
        cmd.Parameters.AddWithValue("$s", subsystemId);
        cmd.Parameters.AddWithValue("$limit", limit);
        var list = new List<SubsystemMember>();
        using var r = cmd.ExecuteReader();
        while (r.Read())
            list.Add(new SubsystemMember(ReadSummary(r), r.GetDouble(15), r.GetString(16), r.GetInt64(17) != 0,
                JsonSerializer.Deserialize<List<Evidence>>(r.GetString(18)) ?? new List<Evidence>()));
        return list;
    }

    public IReadOnlyList<SubsystemAssignment> GetClassification(long functionId)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = "SELECT subsystem, score, level, is_primary, evidence FROM classification WHERE function_id = $id ORDER BY score DESC";
        cmd.Parameters.AddWithValue("$id", functionId);
        var list = new List<SubsystemAssignment>();
        using var r = cmd.ExecuteReader();
        while (r.Read())
            list.Add(new SubsystemAssignment(functionId, r.GetString(0), r.GetDouble(1), r.GetString(2), r.GetInt64(3) != 0,
                JsonSerializer.Deserialize<List<Evidence>>(r.GetString(4)) ?? new List<Evidence>()));
        return list;
    }
}

public sealed partial class FersDatabase
{
    /// <summary>Functions you have annotated with one of the given research statuses (e.g. "Confirmed").</summary>
    public IReadOnlyList<(FunctionSummary Function, Annotation Note)> GetAnnotatedFunctions(IReadOnlyCollection<string> statuses)
    {
        var list = new List<(FunctionSummary, Annotation)>();
        if (statuses.Count == 0) return list;
        using var c = Open();
        using var cmd = c.CreateCommand();
        var names = statuses.Select((_, i) => "$s" + i).ToArray();
        var n = 0;
        foreach (var s in statuses) cmd.Parameters.AddWithValue(names[n++], s);
        cmd.CommandText = $"""
            SELECT {SummaryColumns}, a.tags, a.comment, a.notes, a.updated_utc
            FROM annotations a JOIN functions f ON f.entry = a.entry
            WHERE a.status IN ({string.Join(",", names)}) ORDER BY f.entry
            """;
        using var r = cmd.ExecuteReader();
        while (r.Read())
        {
            var summary = ReadSummary(r);
            string? S(int k) => r.IsDBNull(k) ? null : r.GetString(k);
            list.Add((summary, new Annotation
            {
                Entry = summary.Entry, UserName = summary.UserName, Status = summary.ResearchStatus,
                Tags = S(15), Comment = S(16), Notes = S(17),
                UpdatedUtc = DateTime.TryParse(S(18), null, System.Globalization.DateTimeStyles.RoundtripKind, out var t) ? t : null
            }));
        }
        return list;
    }
}
