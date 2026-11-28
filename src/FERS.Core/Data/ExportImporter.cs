using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using FERS.Core.Analysis;
using Microsoft.Data.Sqlite;

namespace FERS.Core.Data;

public sealed record ImportProgress(string Stage, long Processed, long Total);

public sealed record ImportResult(int Functions, int Calls, int Decompiled, int PreservedAnnotations, TimeSpan Duration);

/// <summary>Reads a FERS Ghidra export (metadata.json + functions.jsonl) into a profile database.</summary>
public static class ExportImporter
{
    public const string MetadataFile = "metadata.json";
    public const string FunctionsFile = "functions.jsonl";
    /// <summary>Format 2 = Phase 2 export; format 3 adds basic blocks (Phase 3).</summary>
    public static readonly IReadOnlyList<int> SupportedFormatVersions = new[] { 2, 3 };

    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.SnakeCaseLower,
        NumberHandling = JsonNumberHandling.AllowReadingFromString
    };

    /// <summary>True when the report folder holds a finished export (metadata.json is written last).</summary>
    public static bool IsCompleteExport(string reportDir) =>
        File.Exists(Path.Combine(reportDir, MetadataFile)) && File.Exists(Path.Combine(reportDir, FunctionsFile));

    public static ExportMetadata ReadMetadata(string reportDir)
    {
        var path = Path.Combine(reportDir, MetadataFile);
        if (!File.Exists(path))
            throw new FileNotFoundException(
                "metadata.json is missing: the Ghidra export did not finish, or this is a Phase 1 report. Re-run the analysis.", path);
        var meta = JsonSerializer.Deserialize<ExportMetadata>(File.ReadAllText(path), JsonOptions)
                   ?? throw new InvalidDataException("metadata.json is empty.");
        if (meta.Format != "fers-export")
            throw new InvalidDataException($"Unexpected export format '{meta.Format}'.");
        if (!SupportedFormatVersions.Contains(meta.FormatVersion))
            throw new InvalidDataException(
                $"Export format version {meta.FormatVersion} is not supported (expected {string.Join(" or ", SupportedFormatVersions)}).");
        return meta;
    }

    public static ImportResult Import(string reportDir, FersDatabase database,
        IProgress<ImportProgress>? progress = null, CancellationToken cancellationToken = default)
    {
        var started = DateTime.UtcNow;
        var meta = ReadMetadata(reportDir);
        var functionsPath = Path.Combine(reportDir, FunctionsFile);
        var total = meta.Stats?.Functions ?? 0;

        using var c = database.Open();
        using var tx = c.BeginTransaction();

        FersDatabase.CreateAnalysisTables(c, tx);

        using var insFn = Prepare(c, tx, """
            INSERT INTO functions(entry, rva, name, full_name, name_source, signature, signature_source,
                calling_convention, return_type, size, min_addr, max_addr, section, is_thunk, thunk_target,
                no_return, varargs, stack_frame_size, refs_to, decompile_status, decompile_error,
                confidence, confidence_reasons, call_count)
            VALUES($entry, $rva, $name, $full, $ns, $sig, $ss, $cc, $ret, $size, $min, $max, $sec, $thunk, $tt,
                $nr, $va, $frame, $refs, $ds, $de, $conf, $reasons, $calls);
            SELECT last_insert_rowid();
            """, "$entry", "$rva", "$name", "$full", "$ns", "$sig", "$ss", "$cc", "$ret", "$size", "$min", "$max",
            "$sec", "$thunk", "$tt", "$nr", "$va", "$frame", "$refs", "$ds", "$de", "$conf", "$reasons", "$calls");
        using var insParam = Prepare(c, tx,
            "INSERT INTO parameters(function_id, ordinal, name, type, storage) VALUES($f, $o, $n, $t, $s)",
            "$f", "$o", "$n", "$t", "$s");
        using var insCode = Prepare(c, tx, "INSERT INTO pseudocode(function_id, text) VALUES($f, $t)", "$f", "$t");
        using var insAsm = Prepare(c, tx, "INSERT INTO assembly(function_id, text) VALUES($f, $t)", "$f", "$t");
        using var insCfg = Prepare(c, tx, "INSERT INTO cfg(function_id, json) VALUES($f, $j)", "$f", "$j");
        using var insCall = Prepare(c, tx,
            "INSERT INTO calls(caller_id, call_site, callee_entry, kind) VALUES($f, $s, $e, $k)",
            "$f", "$s", "$e", "$k");

        int functions = 0, calls = 0, decompiled = 0;
        using (var reader = new StreamReader(functionsPath, Encoding.UTF8, true, 1 << 20))
        {
            string? line;
            var lineNumber = 0;
            while ((line = reader.ReadLine()) is not null)
            {
                lineNumber++;
                if (string.IsNullOrWhiteSpace(line)) continue;
                cancellationToken.ThrowIfCancellationRequested();

                ExportFunction fn;
                try
                {
                    fn = JsonSerializer.Deserialize<ExportFunction>(line, JsonOptions)
                         ?? throw new InvalidDataException("null record");
                }
                catch (JsonException ex)
                {
                    throw new InvalidDataException($"functions.jsonl line {lineNumber} is not valid JSON: {ex.Message}", ex);
                }

                var (level, reasons) = ConfidenceRules.Evaluate(fn.NameSource, fn.SignatureSource, fn.DecompileStatus, fn.IsThunk);
                Bind(insFn, fn.Entry, fn.Entry - meta.ImageBase, fn.Name ?? $"FUN_{fn.Entry:x}", fn.FullName, fn.NameSource,
                    fn.Signature, fn.SignatureSource, fn.CallingConvention, fn.ReturnType, fn.Size, fn.Min, fn.Max,
                    fn.Section, fn.IsThunk ? 1 : 0, fn.ThunkTarget, fn.NoReturn ? 1 : 0, fn.Varargs ? 1 : 0,
                    fn.StackFrameSize, fn.RefsTo, fn.DecompileStatus ?? "skipped", fn.DecompileError,
                    level, string.Join("\n", reasons), fn.Calls?.Count ?? 0);
                var id = Convert.ToInt64(insFn.ExecuteScalar());

                if (fn.Parameters is not null)
                    foreach (var p in fn.Parameters)
                    {
                        Bind(insParam, id, p.Ordinal, p.Name, p.Type, p.Storage);
                        insParam.ExecuteNonQuery();
                    }

                if (!string.IsNullOrEmpty(fn.Pseudocode))
                {
                    Bind(insCode, id, fn.Pseudocode);
                    insCode.ExecuteNonQuery();
                    decompiled++;
                }

                if (!string.IsNullOrEmpty(fn.Asm))
                {
                    Bind(insAsm, id, FormatAssembly(fn.Asm));
                    insAsm.ExecuteNonQuery();
                }

                if (fn.Blocks is { ValueKind: JsonValueKind.Array } blocks)
                {
                    Bind(insCfg, id, blocks.GetRawText());
                    insCfg.ExecuteNonQuery();
                }

                if (fn.Calls is not null)
                    foreach (var call in fn.Calls)
                    {
                        Bind(insCall, id, call.Site, call.Target, call.Kind ?? "direct");
                        insCall.ExecuteNonQuery();
                        calls++;
                    }

                functions++;
                if (functions % 2000 == 0)
                    progress?.Report(new ImportProgress("Importing functions", functions, total));
            }
        }

        progress?.Report(new ImportProgress("Resolving call targets", functions, total));
        FersDatabase.CreateAnalysisIndexes(c, tx);
        FersDatabase.Exec(c, """
            UPDATE calls SET callee_id = (SELECT id FROM functions WHERE functions.entry = calls.callee_entry)
            WHERE callee_entry IS NOT NULL;
            UPDATE functions SET caller_count = (SELECT COUNT(DISTINCT caller_id) FROM calls WHERE calls.callee_id = functions.id);
            """, tx);

        progress?.Report(new ImportProgress("Building pseudocode search index", functions, total));
        FersDatabase.Exec(c, "INSERT INTO pseudocode_fts(pseudocode_fts) VALUES('rebuild')", tx);

        FersDatabase.SetMeta(c, tx, "schema_version", FersDatabase.SchemaVersion.ToString());
        FersDatabase.SetMeta(c, tx, "program_name", meta.ProgramName);
        FersDatabase.SetMeta(c, tx, "executable_sha256", meta.ExecutableSha256?.ToUpperInvariant());
        FersDatabase.SetMeta(c, tx, "image_base", meta.ImageBase.ToString());
        FersDatabase.SetMeta(c, tx, "language", meta.Language);
        FersDatabase.SetMeta(c, tx, "compiler_spec", meta.CompilerSpec);
        FersDatabase.SetMeta(c, tx, "ghidra_version", meta.GhidraVersion);
        FersDatabase.SetMeta(c, tx, "exported_utc", meta.ExportedUtc);
        FersDatabase.SetMeta(c, tx, "imported_utc", DateTime.UtcNow.ToString("O"));
        FersDatabase.SetMeta(c, tx, "report_dir", Path.GetFullPath(reportDir));
        FersDatabase.SetMeta(c, tx, "export_format_version", meta.FormatVersion.ToString());

        int preserved;
        using (var cmd = c.CreateCommand())
        {
            cmd.Transaction = tx;
            cmd.CommandText = "SELECT COUNT(*) FROM annotations a JOIN functions f ON f.entry = a.entry";
            preserved = Convert.ToInt32(cmd.ExecuteScalar());
        }

        tx.Commit();
        progress?.Report(new ImportProgress("Import complete", functions, functions));
        return new ImportResult(functions, calls, decompiled, preserved, DateTime.UtcNow - started);
    }

    /// <summary>Converts "addr\tbytes\ttext" lines into an aligned listing for display.</summary>
    public static string FormatAssembly(string raw)
    {
        var sb = new StringBuilder(raw.Length * 2);
        foreach (var line in raw.Split('\n'))
        {
            var parts = line.Split('\t', 3);
            if (parts.Length < 3) { sb.AppendLine(line); continue; }
            var bytes = new StringBuilder();
            for (var i = 0; i + 1 < parts[1].Length; i += 2)
            {
                if (i > 0) bytes.Append(' ');
                bytes.Append(char.ToUpperInvariant(parts[1][i])).Append(char.ToUpperInvariant(parts[1][i + 1]));
            }
            var address = long.TryParse(parts[0], System.Globalization.NumberStyles.HexNumber, null, out var a)
                ? "0x" + a.ToString("X") : parts[0];
            sb.Append(address).Append("  ").Append(bytes.ToString().PadRight(30)).Append("  ").AppendLine(parts[2]);
        }
        return sb.ToString().TrimEnd();
    }

    private static SqliteCommand Prepare(SqliteConnection c, SqliteTransaction tx, string sql, params string[] names)
    {
        var cmd = c.CreateCommand();
        cmd.Transaction = tx;
        cmd.CommandText = sql;
        foreach (var n in names) cmd.Parameters.Add(new SqliteParameter { ParameterName = n });
        return cmd;
    }

    private static void Bind(SqliteCommand cmd, params object?[] values)
    {
        for (var i = 0; i < values.Length; i++)
            cmd.Parameters[i].Value = values[i] ?? DBNull.Value;
    }
}

public sealed class ExportMetadata
{
    public string? Format { get; set; }
    public int FormatVersion { get; set; }
    public string? ProgramName { get; set; }
    public string? ExecutablePath { get; set; }
    [JsonPropertyName("executable_sha256")] public string? ExecutableSha256 { get; set; }
    public long ImageBase { get; set; }
    public string? Language { get; set; }
    public string? CompilerSpec { get; set; }
    public string? GhidraVersion { get; set; }
    public string? ExportedUtc { get; set; }
    public int ExportSeconds { get; set; }
    public ExportStats? Stats { get; set; }
    public List<ExportMemoryBlock>? MemoryBlocks { get; set; }
}

public sealed class ExportStats
{
    public int Functions { get; set; }
    public int Calls { get; set; }
    public int IndirectCalls { get; set; }
    public int Blocks { get; set; }
    public int DecompileComplete { get; set; }
    public int DecompileFailed { get; set; }
    public int DecompileTimeout { get; set; }
    public int DecompileSkipped { get; set; }
}

public sealed class ExportMemoryBlock
{
    public string? Name { get; set; }
    public long Start { get; set; }
    public long End { get; set; }
    public long Size { get; set; }
    public bool Read { get; set; }
    public bool Write { get; set; }
    public bool Execute { get; set; }
    public bool Initialized { get; set; }
}

internal sealed class ExportFunction
{
    public long Entry { get; set; }
    public string? Name { get; set; }
    public string? FullName { get; set; }
    public string? NameSource { get; set; }
    public string? Signature { get; set; }
    public string? SignatureSource { get; set; }
    public string? CallingConvention { get; set; }
    public string? ReturnType { get; set; }
    public List<ExportParameter>? Parameters { get; set; }
    public long Size { get; set; }
    public long Min { get; set; }
    public long Max { get; set; }
    public string? Section { get; set; }
    public bool IsThunk { get; set; }
    public long? ThunkTarget { get; set; }
    public bool NoReturn { get; set; }
    public bool Varargs { get; set; }
    public int StackFrameSize { get; set; }
    public int RefsTo { get; set; }
    public List<ExportCall>? Calls { get; set; }
    public string? Asm { get; set; }
    public JsonElement? Blocks { get; set; }
    public string? DecompileStatus { get; set; }
    public string? DecompileError { get; set; }
    public string? Pseudocode { get; set; }
}

internal sealed class ExportParameter
{
    public int Ordinal { get; set; }
    public string? Name { get; set; }
    public string? Type { get; set; }
    public string? Storage { get; set; }
}

internal sealed class ExportCall
{
    public long Site { get; set; }
    public long? Target { get; set; }
    public string? TargetName { get; set; }
    public string? Kind { get; set; }
}
