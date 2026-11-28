using System.Text.Json;
using System.Text.RegularExpressions;
using FERS.Core.Data;
using Microsoft.Data.Sqlite;

namespace FERS.Core.Systems;

public sealed record Evidence(string Type, string Detail, double Weight);

public sealed record SubsystemAssignment(
    long FunctionId, string SubsystemId, double Score, string Level, bool IsPrimary, IReadOnlyList<Evidence> Evidence);

public sealed record ClassificationSummary(int FunctionsWithEvidence, int InferredFunctions, IReadOnlyDictionary<string, int> PrimaryCounts, TimeSpan Duration);

public static class EvidenceLevels
{
    /// <summary>Your own tag, or several independent kinds of direct evidence.</summary>
    public const string Strong = "Strong";
    /// <summary>Direct evidence of one kind (strings, imports or RTTI class).</summary>
    public const string Moderate = "Moderate";
    /// <summary>No direct evidence: most of the function's classified callers/callees share the subsystem.</summary>
    public const string Inferred = "Inferred";

    public static int Rank(string level) => level switch { Strong => 3, Moderate => 2, Inferred => 1, _ => 0 };
}

/// <summary>
/// Evidence-based subsystem classification. Direct evidence comes from strings a function references,
/// imported APIs it calls, RTTI classes whose vtables contain it, and your annotation tags. Call-graph
/// inference is used only for functions with no direct evidence, is one hop, and is labelled as such.
/// </summary>
public static class SubsystemClassifier
{
    public const double TagWeight = 5, ClassWeight = 3, ImportWeight = 2, StringWeight = 2, InferredWeight = 1;
    private static readonly Dictionary<string, double> TypeCaps = new()
    {
        ["tag"] = 5, ["class"] = 3, ["import"] = 4, ["string"] = 4
    };
    private const int MaxEvidencePerType = 6;

    private sealed class Compiled
    {
        public required SubsystemRule Rule;
        public required Regex[] Strings, Imports, Classes, Tags;
    }

    public static ClassificationSummary Run(FersDatabase db, SubsystemRuleSet rules, IProgress<string>? progress = null,
        CancellationToken cancellationToken = default)
    {
        rules.Validate();
        var started = DateTime.UtcNow;
        const RegexOptions Options = RegexOptions.IgnoreCase | RegexOptions.CultureInvariant | RegexOptions.Compiled;
        var compiled = rules.Subsystems.Select(r => new Compiled
        {
            Rule = r,
            Strings = r.Strings.Select(p => new Regex(p, Options)).ToArray(),
            Imports = r.Imports.Select(p => new Regex(p, Options)).ToArray(),
            Classes = r.Classes.Select(p => new Regex(p, Options)).ToArray(),
            Tags = r.Tags.Select(p => new Regex(p, Options)).ToArray()
        }).ToList();

        using var c = db.Open();
        progress?.Report("Reading evidence");
        var strings = Pairs(c, "SELECT d.function_id, s.value FROM data_refs d JOIN strings s ON s.address = d.target WHERE d.kind = 'string'");
        var imports = Pairs(c, "SELECT caller_id, callee_name FROM calls WHERE kind = 'external' AND callee_name IS NOT NULL");
        var classes = Pairs(c, "SELECT vs.function_id, v.class FROM vtable_slots vs JOIN vtables v ON v.address = vs.vtable WHERE vs.function_id IS NOT NULL");
        var tags = Pairs(c, """
            SELECT f.id, COALESCE(a.tags, '') || ' ' || COALESCE(a.user_name, '') FROM annotations a JOIN functions f ON f.entry = a.entry
            """);

        // Direct evidence per function and subsystem.
        progress?.Report("Matching rules");
        var direct = new Dictionary<long, Dictionary<string, List<Evidence>>>();
        void Collect(Dictionary<long, List<string>> source, string type, double weight, Func<Compiled, Regex[]> patterns)
        {
            var cache = new Dictionary<string, List<string>>(); // value -> matching subsystem ids
            foreach (var (functionId, values) in source)
            {
                cancellationToken.ThrowIfCancellationRequested();
                foreach (var value in values.Distinct())
                {
                    if (!cache.TryGetValue(value, out var matches))
                        cache[value] = matches = compiled.Where(cr => patterns(cr).Any(rx => rx.IsMatch(value))).Select(cr => cr.Rule.Id).ToList();
                    foreach (var subsystem in matches)
                    {
                        if (!direct.TryGetValue(functionId, out var bySub)) direct[functionId] = bySub = new();
                        if (!bySub.TryGetValue(subsystem, out var list)) bySub[subsystem] = list = new();
                        list.Add(new Evidence(type, Shorten(value), weight));
                    }
                }
            }
        }
        Collect(tags, "tag", TagWeight, cr => cr.Tags);
        Collect(classes, "class", ClassWeight, cr => cr.Classes);
        Collect(imports, "import", ImportWeight, cr => cr.Imports);
        Collect(strings, "string", StringWeight, cr => cr.Strings);

        var assignments = new List<SubsystemAssignment>();
        foreach (var (functionId, bySub) in direct)
        {
            var scored = bySub.Select(kv =>
            {
                var byType = kv.Value.GroupBy(e => e.Type).ToList();
                var score = byType.Sum(g => Math.Min(TypeCaps[g.Key], g.Sum(e => e.Weight)));
                var level = byType.Any(g => g.Key == "tag") || (score >= 4 && byType.Count >= 2) ? EvidenceLevels.Strong : EvidenceLevels.Moderate;
                var evidence = byType.SelectMany(g => g.Take(MaxEvidencePerType)).ToList();
                return (Subsystem: kv.Key, Score: score, Level: level, Evidence: evidence);
            }).OrderByDescending(t => t.Score).ThenBy(t => t.Subsystem).ToList();
            for (var i = 0; i < scored.Count; i++)
                assignments.Add(new SubsystemAssignment(functionId, scored[i].Subsystem, scored[i].Score, scored[i].Level, i == 0, scored[i].Evidence));
        }

        // One-hop inference for functions without direct evidence.
        progress?.Report("Inferring from the call graph");
        var primary = assignments.Where(a => a.IsPrimary).ToDictionary(a => a.FunctionId, a => a.SubsystemId);
        var names = new Dictionary<long, string>();
        using (var cmd = c.CreateCommand())
        {
            cmd.CommandText = "SELECT f.id, COALESCE(NULLIF(a.user_name,''), f.name) FROM functions f LEFT JOIN annotations a ON a.entry = f.entry";
            using var r = cmd.ExecuteReader();
            while (r.Read()) names[r.GetInt64(0)] = r.GetString(1);
        }
        var neighbours = new Dictionary<long, HashSet<long>>();
        using (var cmd = c.CreateCommand())
        {
            cmd.CommandText = "SELECT DISTINCT caller_id, callee_id FROM calls WHERE callee_id IS NOT NULL AND callee_id <> caller_id";
            using var r = cmd.ExecuteReader();
            while (r.Read())
            {
                var a = r.GetInt64(0);
                var b = r.GetInt64(1);
                if (!neighbours.TryGetValue(a, out var na)) neighbours[a] = na = new();
                if (!neighbours.TryGetValue(b, out var nb)) neighbours[b] = nb = new();
                na.Add(b);
                nb.Add(a);
            }
        }
        var inferredCount = 0;
        foreach (var (functionId, set) in neighbours)
        {
            cancellationToken.ThrowIfCancellationRequested();
            if (direct.ContainsKey(functionId)) continue;
            var classified = set.Where(primary.ContainsKey).ToList();
            if (classified.Count < 2) continue;
            var best = classified.GroupBy(n => primary[n]).OrderByDescending(g => g.Count()).ThenBy(g => g.Key).First();
            if (best.Count() < 2 || best.Count() * 2 < classified.Count) continue;
            var examples = string.Join(", ", best.Take(4).Select(n => names.GetValueOrDefault(n, "?")));
            assignments.Add(new SubsystemAssignment(functionId, best.Key, InferredWeight, EvidenceLevels.Inferred, true,
                new[] { new Evidence("inferred", $"{best.Count()} of {classified.Count} classified callers/callees are in this subsystem: {examples}", InferredWeight) }));
            inferredCount++;
        }

        progress?.Report("Saving");
        using (var tx = c.BeginTransaction())
        {
            FersDatabase.Exec(c, "DELETE FROM classification", tx);
            using var ins = c.CreateCommand();
            ins.Transaction = tx;
            ins.CommandText = "INSERT INTO classification(function_id, subsystem, score, level, is_primary, evidence) VALUES($f, $s, $sc, $l, $p, $e)";
            var pf = ins.Parameters.Add("$f", SqliteType.Integer);
            var ps = ins.Parameters.Add("$s", SqliteType.Text);
            var psc = ins.Parameters.Add("$sc", SqliteType.Real);
            var pl = ins.Parameters.Add("$l", SqliteType.Text);
            var pp = ins.Parameters.Add("$p", SqliteType.Integer);
            var pe = ins.Parameters.Add("$e", SqliteType.Text);
            foreach (var a in assignments)
            {
                pf.Value = a.FunctionId; ps.Value = a.SubsystemId; psc.Value = a.Score; pl.Value = a.Level;
                pp.Value = a.IsPrimary ? 1 : 0; pe.Value = JsonSerializer.Serialize(a.Evidence);
                ins.ExecuteNonQuery();
            }
            FersDatabase.SetMeta(c, tx, "classified_utc", DateTime.UtcNow.ToString("O"));
            FersDatabase.SetMeta(c, tx, "classification_rules", JsonSerializer.Serialize(rules.Subsystems.Select(r => r.Id)));
            tx.Commit();
        }

        var counts = assignments.Where(a => a.IsPrimary).GroupBy(a => a.SubsystemId).ToDictionary(g => g.Key, g => g.Count());
        return new ClassificationSummary(direct.Count, inferredCount, counts, DateTime.UtcNow - started);
    }

    private static Dictionary<long, List<string>> Pairs(SqliteConnection c, string sql)
    {
        var map = new Dictionary<long, List<string>>();
        using var cmd = c.CreateCommand();
        cmd.CommandText = sql;
        using var r = cmd.ExecuteReader();
        while (r.Read())
        {
            if (r.IsDBNull(1)) continue;
            var key = r.GetInt64(0);
            if (!map.TryGetValue(key, out var list)) map[key] = list = new();
            list.Add(r.GetString(1));
        }
        return map;
    }

    private static string Shorten(string value)
    {
        var oneLine = value.Replace("\r", "\\r").Replace("\n", "\\n");
        return oneLine.Length > 120 ? oneLine[..117] + "…" : oneLine;
    }
}
