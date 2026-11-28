using System.Text;
using FERS.Core.Analysis;
using Microsoft.Data.Sqlite;

namespace FERS.Core.Data;

/// <summary>
/// Per-profile SQLite database. Analysis tables are rebuilt on every import; the annotations
/// table is never dropped, so research notes survive re-analysis.
/// </summary>
public sealed partial class FersDatabase
{
    public const int SchemaVersion = 4;

    /// <summary>Tables added after Phase 2. Created with IF NOT EXISTS so older databases are upgraded in place.</summary>
    private const string LaterTables = """
        CREATE TABLE IF NOT EXISTS cfg(function_id INTEGER PRIMARY KEY, json TEXT);
        CREATE TABLE IF NOT EXISTS data_refs(function_id INTEGER, site INTEGER, target INTEGER, kind TEXT, target_function_id INTEGER);
        CREATE TABLE IF NOT EXISTS strings(address INTEGER PRIMARY KEY, value TEXT);
        CREATE TABLE IF NOT EXISTS pointer_refs(function_id INTEGER, source INTEGER);
        CREATE TABLE IF NOT EXISTS vtables(address INTEGER PRIMARY KEY, class TEXT);
        CREATE TABLE IF NOT EXISTS vtable_slots(vtable INTEGER, slot INTEGER, function_entry INTEGER, function_id INTEGER);
        CREATE TABLE IF NOT EXISTS classification(function_id INTEGER, subsystem TEXT, score REAL, level TEXT, is_primary INTEGER, evidence TEXT);
        """;

    private readonly string _connectionString;

    public FersDatabase(string path)
    {
        Path = System.IO.Path.GetFullPath(path);
        Directory.CreateDirectory(System.IO.Path.GetDirectoryName(Path)!);
        _connectionString = new SqliteConnectionStringBuilder
        {
            DataSource = Path,
            Mode = SqliteOpenMode.ReadWriteCreate,
            Cache = SqliteCacheMode.Private
        }.ToString();
        EnsureBaseSchema();
    }

    public string Path { get; }

    internal SqliteConnection Open()
    {
        var connection = new SqliteConnection(_connectionString);
        connection.Open();
        using var pragma = connection.CreateCommand();
        pragma.CommandText = "PRAGMA foreign_keys=OFF; PRAGMA busy_timeout=5000;";
        pragma.ExecuteNonQuery();
        return connection;
    }

    private void EnsureBaseSchema()
    {
        using var c = Open();
        Exec(c, """
            PRAGMA journal_mode=WAL;
            CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT);
            CREATE TABLE IF NOT EXISTS annotations(
                entry INTEGER PRIMARY KEY,
                user_name TEXT, status TEXT, tags TEXT, comment TEXT, notes TEXT, updated_utc TEXT);
            """);
        if (!TableExists(c, "functions")) CreateAnalysisTables(c);
        // Older databases lack later tables and columns: add them so queries return "nothing" instead of failing.
        Exec(c, LaterTables);
        if (!ColumnExists(c, "calls", "callee_name")) Exec(c, "ALTER TABLE calls ADD COLUMN callee_name TEXT;");
    }

    internal static void CreateAnalysisTables(SqliteConnection c, SqliteTransaction? tx = null)
    {
        Exec(c, """
            DROP TABLE IF EXISTS pseudocode_fts;
            DROP TABLE IF EXISTS functions;
            DROP TABLE IF EXISTS parameters;
            DROP TABLE IF EXISTS pseudocode;
            DROP TABLE IF EXISTS assembly;
            DROP TABLE IF EXISTS calls;
            DROP TABLE IF EXISTS cfg;
            DROP TABLE IF EXISTS data_refs;
            DROP TABLE IF EXISTS strings;
            DROP TABLE IF EXISTS pointer_refs;
            DROP TABLE IF EXISTS vtables;
            DROP TABLE IF EXISTS vtable_slots;
            DROP TABLE IF EXISTS classification;
            CREATE TABLE functions(
                id INTEGER PRIMARY KEY,
                entry INTEGER NOT NULL UNIQUE,
                rva INTEGER NOT NULL,
                name TEXT NOT NULL,
                full_name TEXT, name_source TEXT,
                signature TEXT, signature_source TEXT,
                calling_convention TEXT, return_type TEXT,
                size INTEGER, min_addr INTEGER, max_addr INTEGER, section TEXT,
                is_thunk INTEGER, thunk_target INTEGER, no_return INTEGER, varargs INTEGER,
                stack_frame_size INTEGER, refs_to INTEGER,
                decompile_status TEXT, decompile_error TEXT,
                confidence TEXT, confidence_reasons TEXT,
                call_count INTEGER DEFAULT 0, caller_count INTEGER DEFAULT 0);
            CREATE TABLE parameters(function_id INTEGER, ordinal INTEGER, name TEXT, type TEXT, storage TEXT);
            CREATE TABLE pseudocode(function_id INTEGER PRIMARY KEY, text TEXT);
            CREATE TABLE assembly(function_id INTEGER PRIMARY KEY, text TEXT);
            CREATE TABLE calls(caller_id INTEGER, call_site INTEGER, callee_entry INTEGER, callee_id INTEGER, kind TEXT, callee_name TEXT);
            CREATE VIRTUAL TABLE pseudocode_fts USING fts5(
                text, content='pseudocode', content_rowid='function_id',
                tokenize="unicode61 tokenchars '_'");
            """, tx);
        Exec(c, LaterTables, tx);
    }

    internal static void CreateAnalysisIndexes(SqliteConnection c, SqliteTransaction? tx = null)
    {
        Exec(c, """
            CREATE INDEX IF NOT EXISTS ix_functions_name ON functions(name COLLATE NOCASE);
            CREATE INDEX IF NOT EXISTS ix_functions_rva ON functions(rva);
            CREATE INDEX IF NOT EXISTS ix_functions_min ON functions(min_addr);
            CREATE INDEX IF NOT EXISTS ix_parameters_fn ON parameters(function_id);
            CREATE INDEX IF NOT EXISTS ix_calls_caller ON calls(caller_id);
            CREATE INDEX IF NOT EXISTS ix_calls_callee ON calls(callee_id);
            CREATE INDEX IF NOT EXISTS ix_calls_callee_entry ON calls(callee_entry);
            CREATE INDEX IF NOT EXISTS ix_calls_callee_name ON calls(callee_name);
            CREATE INDEX IF NOT EXISTS ix_data_refs_target ON data_refs(target);
            CREATE INDEX IF NOT EXISTS ix_data_refs_fn ON data_refs(function_id);
            CREATE INDEX IF NOT EXISTS ix_pointer_refs_fn ON pointer_refs(function_id);
            CREATE INDEX IF NOT EXISTS ix_pointer_refs_source ON pointer_refs(source);
            CREATE INDEX IF NOT EXISTS ix_vtable_slots_fn ON vtable_slots(function_id);
            CREATE INDEX IF NOT EXISTS ix_classification_fn ON classification(function_id);
            CREATE INDEX IF NOT EXISTS ix_classification_sub ON classification(subsystem);
            """, tx);
    }

    // ------------------------------------------------------------------ metadata

    public string? GetMeta(string key)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = "SELECT value FROM meta WHERE key=$k";
        cmd.Parameters.AddWithValue("$k", key);
        return cmd.ExecuteScalar() as string;
    }

    internal static void SetMeta(SqliteConnection c, SqliteTransaction? tx, string key, string? value)
    {
        using var cmd = c.CreateCommand();
        cmd.Transaction = tx;
        cmd.CommandText = "INSERT INTO meta(key,value) VALUES($k,$v) ON CONFLICT(key) DO UPDATE SET value=excluded.value";
        cmd.Parameters.AddWithValue("$k", key);
        cmd.Parameters.AddWithValue("$v", (object?)value ?? DBNull.Value);
        cmd.ExecuteNonQuery();
    }

    public DatabaseSummary GetSummary()
    {
        using var c = Open();
        int Count(string sql) { using var cmd = c.CreateCommand(); cmd.CommandText = sql; return Convert.ToInt32(cmd.ExecuteScalar()); }
        string? Meta(string k) { using var cmd = c.CreateCommand(); cmd.CommandText = "SELECT value FROM meta WHERE key=$k"; cmd.Parameters.AddWithValue("$k", k); return cmd.ExecuteScalar() as string; }
        long.TryParse(Meta("image_base"), out var imageBase);
        return new DatabaseSummary(
            Count("SELECT COUNT(*) FROM functions"),
            Count("SELECT COUNT(*) FROM calls"),
            Count("SELECT COUNT(*) FROM functions WHERE decompile_status='complete'"),
            Count("SELECT COUNT(*) FROM annotations"),
            Meta("program_name"), Meta("executable_sha256"), imageBase, Meta("ghidra_version"), Meta("exported_utc"));
    }

    // ------------------------------------------------------------------ search

    private const string SummaryColumns = """
        f.id, f.entry, f.rva, f.name, a.user_name, f.size, f.section, f.calling_convention,
        f.decompile_status, f.confidence, f.refs_to, f.call_count, f.caller_count, f.is_thunk, a.status
        """;

    private static FunctionSummary ReadSummary(SqliteDataReader r) => new()
    {
        Id = r.GetInt64(0),
        Entry = r.GetInt64(1),
        Rva = r.GetInt64(2),
        Name = r.GetString(3),
        UserName = r.IsDBNull(4) ? null : r.GetString(4),
        Size = r.IsDBNull(5) ? 0 : r.GetInt64(5),
        Section = r.IsDBNull(6) ? null : r.GetString(6),
        CallingConvention = r.IsDBNull(7) ? null : r.GetString(7),
        DecompileStatus = r.IsDBNull(8) ? "" : r.GetString(8),
        Confidence = r.IsDBNull(9) ? "" : r.GetString(9),
        RefsTo = r.IsDBNull(10) ? 0 : r.GetInt32(10),
        CallCount = r.IsDBNull(11) ? 0 : r.GetInt32(11),
        CallerCount = r.IsDBNull(12) ? 0 : r.GetInt32(12),
        IsThunk = !r.IsDBNull(13) && r.GetInt64(13) != 0,
        ResearchStatus = r.IsDBNull(14) ? null : r.GetString(14)
    };

    public QueryResult Search(FunctionQuery query)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        var where = new List<string>();
        var from = "functions f LEFT JOIN annotations a ON a.entry = f.entry";
        var text = query.Text?.Trim();

        if (!string.IsNullOrEmpty(text))
        {
            if (query.Mode == SearchMode.Pseudocode)
            {
                from = "pseudocode_fts JOIN functions f ON f.id = pseudocode_fts.rowid LEFT JOIN annotations a ON a.entry = f.entry";
                where.Add("pseudocode_fts MATCH $fts");
                cmd.Parameters.AddWithValue("$fts", BuildFtsQuery(text));
            }
            else
            {
                var clause = "(f.name LIKE $like ESCAPE '\\' OR f.full_name LIKE $like ESCAPE '\\' OR a.user_name LIKE $like ESCAPE '\\' OR a.tags LIKE $like ESCAPE '\\'";
                cmd.Parameters.AddWithValue("$like", "%" + EscapeLike(text) + "%");
                if (Hex.TryParse(text, out var address))
                {
                    clause += " OR f.entry = $addr OR f.rva = $addr OR ($addr BETWEEN f.min_addr AND f.max_addr)";
                    cmd.Parameters.AddWithValue("$addr", address);
                }
                where.Add(clause + ")");
            }
        }
        if (query.HideThunks) where.Add("f.is_thunk = 0");
        if (query.OnlyAnnotated) where.Add("a.entry IS NOT NULL");
        if (query.OnlyDecompileProblems) where.Add("f.decompile_status IN ('failed','timeout')");

        var whereSql = where.Count > 0 ? " WHERE " + string.Join(" AND ", where) : "";
        var order = query.Sort switch
        {
            SortField.Name => "COALESCE(NULLIF(a.user_name,''), f.name) COLLATE NOCASE",
            SortField.Size => "f.size",
            SortField.RefsTo => "f.refs_to",
            SortField.Callers => "f.caller_count",
            SortField.Calls => "f.call_count",
            _ => "f.entry"
        } + (query.Descending ? " DESC" : " ASC");

        cmd.CommandText = $"SELECT COUNT(*) FROM {from}{whereSql}";
        var total = Convert.ToInt32(cmd.ExecuteScalar());

        cmd.CommandText = $"SELECT {SummaryColumns} FROM {from}{whereSql} ORDER BY {order}, f.entry LIMIT $limit";
        cmd.Parameters.AddWithValue("$limit", Math.Max(1, query.Limit));
        var rows = new List<FunctionSummary>();
        using (var r = cmd.ExecuteReader())
            while (r.Read()) rows.Add(ReadSummary(r));
        return new QueryResult(rows, total);
    }

    /// <summary>Turns free text into an FTS5 query: every term quoted, last term as a prefix.</summary>
    internal static string BuildFtsQuery(string text)
    {
        var terms = text.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries)
            .Select(t => "\"" + t.Replace("\"", "\"\"") + "\"")
            .ToList();
        if (terms.Count == 0) return "\"\"";
        terms[^1] += "*";
        return string.Join(" ", terms);
    }

    internal static string EscapeLike(string text) =>
        text.Replace("\\", "\\\\").Replace("%", "\\%").Replace("_", "\\_");

    // ------------------------------------------------------------------ lookups

    public FunctionSummary? FindById(long id) => FindOne("f.id = $v", id);
    public FunctionSummary? FindByEntry(long entry) => FindOne("f.entry = $v", entry);

    /// <summary>Smallest function whose address range contains <paramref name="address"/>.</summary>
    public FunctionSummary? FindContaining(long address) =>
        FindByEntry(address) ?? FindOne("$v BETWEEN f.min_addr AND f.max_addr", address, "(f.max_addr - f.min_addr)");

    public FunctionSummary? FindByName(string name)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = $"""
            SELECT {SummaryColumns} FROM functions f LEFT JOIN annotations a ON a.entry = f.entry
            WHERE f.name = $n OR f.full_name = $n OR a.user_name = $n ORDER BY f.entry LIMIT 1
            """;
        cmd.Parameters.AddWithValue("$n", name);
        using var r = cmd.ExecuteReader();
        return r.Read() ? ReadSummary(r) : null;
    }

    private FunctionSummary? FindOne(string condition, long value, string order = "f.entry")
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = $"SELECT {SummaryColumns} FROM functions f LEFT JOIN annotations a ON a.entry = f.entry WHERE {condition} ORDER BY {order} LIMIT 1";
        cmd.Parameters.AddWithValue("$v", value);
        using var r = cmd.ExecuteReader();
        return r.Read() ? ReadSummary(r) : null;
    }

    public FunctionDetail? GetDetail(long id)
    {
        using var c = Open();
        FunctionSummary summary;
        string? fullName, nameSource, signature, signatureSource, returnType, decompileError, reasons;
        long min, max; long? thunk; bool noReturn, varArgs; int frame;

        using (var cmd = c.CreateCommand())
        {
            cmd.CommandText = $"""
                SELECT {SummaryColumns}, f.full_name, f.name_source, f.signature, f.signature_source, f.return_type,
                       f.min_addr, f.max_addr, f.thunk_target, f.no_return, f.varargs, f.stack_frame_size,
                       f.decompile_error, f.confidence_reasons
                FROM functions f LEFT JOIN annotations a ON a.entry = f.entry WHERE f.id = $id
                """;
            cmd.Parameters.AddWithValue("$id", id);
            using var r = cmd.ExecuteReader();
            if (!r.Read()) return null;
            summary = ReadSummary(r);
            string? S(int i) => r.IsDBNull(i) ? null : r.GetString(i);
            fullName = S(15); nameSource = S(16); signature = S(17); signatureSource = S(18); returnType = S(19);
            min = r.IsDBNull(20) ? summary.Entry : r.GetInt64(20);
            max = r.IsDBNull(21) ? summary.Entry : r.GetInt64(21);
            thunk = r.IsDBNull(22) ? null : r.GetInt64(22);
            noReturn = !r.IsDBNull(23) && r.GetInt64(23) != 0;
            varArgs = !r.IsDBNull(24) && r.GetInt64(24) != 0;
            frame = r.IsDBNull(25) ? 0 : r.GetInt32(25);
            decompileError = S(26); reasons = S(27);
        }

        var parameters = new List<FunctionParameter>();
        using (var cmd = c.CreateCommand())
        {
            cmd.CommandText = "SELECT ordinal, name, type, storage FROM parameters WHERE function_id=$id ORDER BY ordinal";
            cmd.Parameters.AddWithValue("$id", id);
            using var r = cmd.ExecuteReader();
            while (r.Read())
                parameters.Add(new FunctionParameter
                {
                    Ordinal = r.GetInt32(0),
                    Name = r.IsDBNull(1) ? "" : r.GetString(1),
                    Type = r.IsDBNull(2) ? "" : r.GetString(2),
                    Storage = r.IsDBNull(3) ? "" : r.GetString(3)
                });
        }

        return new FunctionDetail
        {
            Summary = summary,
            FullName = fullName,
            NameSource = nameSource,
            Signature = signature,
            SignatureSource = signatureSource,
            ReturnType = returnType,
            MinAddress = min,
            MaxAddress = max,
            ThunkTarget = thunk,
            NoReturn = noReturn,
            VarArgs = varArgs,
            StackFrameSize = frame,
            DecompileError = decompileError,
            ConfidenceReasons = (reasons ?? "").Split('\n', StringSplitOptions.RemoveEmptyEntries),
            Parameters = parameters,
            Pseudocode = ScalarText(c, "SELECT text FROM pseudocode WHERE function_id=$id", id),
            Assembly = ScalarText(c, "SELECT text FROM assembly WHERE function_id=$id", id)
        };
    }

    private static string? ScalarText(SqliteConnection c, string sql, long id)
    {
        using var cmd = c.CreateCommand();
        cmd.CommandText = sql;
        cmd.Parameters.AddWithValue("$id", id);
        return cmd.ExecuteScalar() as string;
    }

    public IReadOnlyList<CallEdge> GetOutgoingCalls(long functionId)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = """
            SELECT c.call_site, c.callee_entry, f.id, COALESCE(NULLIF(a.user_name,''), f.name, c.callee_name), c.kind
            FROM calls c
            LEFT JOIN functions f ON f.id = c.callee_id
            LEFT JOIN annotations a ON a.entry = f.entry
            WHERE c.caller_id = $id ORDER BY c.call_site
            """;
        cmd.Parameters.AddWithValue("$id", functionId);
        return ReadEdges(cmd);
    }

    public IReadOnlyList<CallEdge> GetIncomingCalls(long functionId)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = """
            SELECT c.call_site, f.entry, f.id, COALESCE(NULLIF(a.user_name,''), f.name), c.kind
            FROM calls c
            JOIN functions f ON f.id = c.caller_id
            LEFT JOIN annotations a ON a.entry = f.entry
            WHERE c.callee_id = $id ORDER BY f.entry, c.call_site
            """;
        cmd.Parameters.AddWithValue("$id", functionId);
        return ReadEdges(cmd);
    }

    private static IReadOnlyList<CallEdge> ReadEdges(SqliteCommand cmd)
    {
        var list = new List<CallEdge>();
        using var r = cmd.ExecuteReader();
        while (r.Read())
            list.Add(new CallEdge
            {
                CallSite = r.GetInt64(0),
                OtherEntry = r.IsDBNull(1) ? null : r.GetInt64(1),
                OtherId = r.IsDBNull(2) ? null : r.GetInt64(2),
                OtherName = r.IsDBNull(3) ? null : r.GetString(3),
                Kind = r.IsDBNull(4) ? "" : r.GetString(4)
            });
        return list;
    }

    // ------------------------------------------------------------------ annotations

    public Annotation? GetAnnotation(long entry)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = "SELECT entry, user_name, status, tags, comment, notes, updated_utc FROM annotations WHERE entry=$e";
        cmd.Parameters.AddWithValue("$e", entry);
        using var r = cmd.ExecuteReader();
        if (!r.Read()) return null;
        string? S(int i) => r.IsDBNull(i) ? null : r.GetString(i);
        return new Annotation
        {
            Entry = r.GetInt64(0), UserName = S(1), Status = S(2), Tags = S(3), Comment = S(4), Notes = S(5),
            UpdatedUtc = DateTime.TryParse(S(6), null, System.Globalization.DateTimeStyles.RoundtripKind, out var t) ? t : null
        };
    }

    /// <summary>Saves an annotation; an empty annotation is deleted.</summary>
    public void SaveAnnotation(Annotation annotation)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        if (annotation.IsEmpty)
        {
            cmd.CommandText = "DELETE FROM annotations WHERE entry=$e";
            cmd.Parameters.AddWithValue("$e", annotation.Entry);
            cmd.ExecuteNonQuery();
            return;
        }
        annotation.UpdatedUtc = DateTime.UtcNow;
        cmd.CommandText = """
            INSERT INTO annotations(entry, user_name, status, tags, comment, notes, updated_utc)
            VALUES($e, $n, $s, $t, $c, $no, $u)
            ON CONFLICT(entry) DO UPDATE SET user_name=excluded.user_name, status=excluded.status,
                tags=excluded.tags, comment=excluded.comment, notes=excluded.notes, updated_utc=excluded.updated_utc
            """;
        cmd.Parameters.AddWithValue("$e", annotation.Entry);
        cmd.Parameters.AddWithValue("$n", Db(annotation.UserName));
        cmd.Parameters.AddWithValue("$s", Db(annotation.Status));
        cmd.Parameters.AddWithValue("$t", Db(annotation.Tags));
        cmd.Parameters.AddWithValue("$c", Db(annotation.Comment));
        cmd.Parameters.AddWithValue("$no", Db(annotation.Notes));
        cmd.Parameters.AddWithValue("$u", annotation.UpdatedUtc.Value.ToString("O"));
        cmd.ExecuteNonQuery();
    }

    private static object Db(string? value) => string.IsNullOrWhiteSpace(value) ? DBNull.Value : value.Trim();

    // ------------------------------------------------------------------ updates

    /// <summary>Stores the result of an on-demand re-decompile and keeps the full-text index in sync.</summary>
    public void UpdatePseudocode(long functionId, string status, string? pseudocode, string? error)
    {
        using var c = Open();
        using var tx = c.BeginTransaction();

        var old = ScalarText(c, "SELECT text FROM pseudocode WHERE function_id=$id", functionId);
        if (old is not null)
        {
            using var del = c.CreateCommand();
            del.Transaction = tx;
            del.CommandText = "INSERT INTO pseudocode_fts(pseudocode_fts, rowid, text) VALUES('delete', $id, $t)";
            del.Parameters.AddWithValue("$id", functionId);
            del.Parameters.AddWithValue("$t", old);
            del.ExecuteNonQuery();
        }

        using (var cmd = c.CreateCommand())
        {
            cmd.Transaction = tx;
            if (pseudocode is not null)
            {
                cmd.CommandText = """
                    INSERT INTO pseudocode(function_id, text) VALUES($id, $t)
                    ON CONFLICT(function_id) DO UPDATE SET text=excluded.text;
                    INSERT INTO pseudocode_fts(rowid, text) VALUES($id, $t);
                    """;
                cmd.Parameters.AddWithValue("$t", pseudocode);
            }
            else
            {
                cmd.CommandText = "DELETE FROM pseudocode WHERE function_id=$id";
            }
            cmd.Parameters.AddWithValue("$id", functionId);
            cmd.ExecuteNonQuery();
        }

        string? nameSource, signatureSource; bool isThunk;
        using (var cmd = c.CreateCommand())
        {
            cmd.Transaction = tx;
            cmd.CommandText = "SELECT name_source, signature_source, is_thunk FROM functions WHERE id=$id";
            cmd.Parameters.AddWithValue("$id", functionId);
            using var r = cmd.ExecuteReader();
            if (!r.Read()) throw new InvalidOperationException($"Function id {functionId} not found.");
            nameSource = r.IsDBNull(0) ? null : r.GetString(0);
            signatureSource = r.IsDBNull(1) ? null : r.GetString(1);
            isThunk = !r.IsDBNull(2) && r.GetInt64(2) != 0;
        }
        var (level, reasons) = ConfidenceRules.Evaluate(nameSource, signatureSource, status, isThunk);

        using (var cmd = c.CreateCommand())
        {
            cmd.Transaction = tx;
            cmd.CommandText = """
                UPDATE functions SET decompile_status=$s, decompile_error=$e, confidence=$c, confidence_reasons=$r
                WHERE id=$id
                """;
            cmd.Parameters.AddWithValue("$s", status);
            cmd.Parameters.AddWithValue("$e", (object?)error ?? DBNull.Value);
            cmd.Parameters.AddWithValue("$c", level);
            cmd.Parameters.AddWithValue("$r", string.Join("\n", reasons));
            cmd.Parameters.AddWithValue("$id", functionId);
            cmd.ExecuteNonQuery();
        }
        tx.Commit();
    }

    // ------------------------------------------------------------------ helpers

    internal static void Exec(SqliteConnection c, string sql, SqliteTransaction? tx = null)
    {
        using var cmd = c.CreateCommand();
        cmd.Transaction = tx;
        cmd.CommandText = sql;
        cmd.ExecuteNonQuery();
    }

    private static bool ColumnExists(SqliteConnection c, string table, string column)
    {
        using var cmd = c.CreateCommand();
        cmd.CommandText = $"SELECT 1 FROM pragma_table_info('{table}') WHERE name=$c";
        cmd.Parameters.AddWithValue("$c", column);
        return cmd.ExecuteScalar() is not null;
    }

    private static bool TableExists(SqliteConnection c, string name)
    {
        using var cmd = c.CreateCommand();
        cmd.CommandText = "SELECT 1 FROM sqlite_master WHERE type='table' AND name=$n";
        cmd.Parameters.AddWithValue("$n", name);
        return cmd.ExecuteScalar() is not null;
    }
}
