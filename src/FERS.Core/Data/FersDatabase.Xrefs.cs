namespace FERS.Core.Data;

/// <summary>One reference to an address or function.</summary>
public sealed record XrefEntry(
    string Kind, long FromAddress, long? FromFunctionId, string? FromFunctionName, long? FromFunctionEntry, string Detail)
{
    public string FromAddressHex => Hex.Va(FromAddress);
    public string FromFunctionDisplay => FromFunctionName ?? "(data, not in a function)";
    public bool CanNavigate => FromFunctionId is not null;

    public static string Describe(string kind) => kind switch
    {
        "direct" or "computed" => "call",
        "tailcall" => "tail call (jump)",
        "external" => "call to import",
        "read" => "data read",
        "write" => "data write",
        "data" => "address taken / data",
        "string" => "string reference",
        "funcptr" => "function pointer taken in code",
        "pointer" => "pointer stored in data",
        "vtable" => "virtual method slot",
        _ => kind
    };
}

public sealed record StringHit(long Address, string Value, int ReferenceCount)
{
    public string AddressHex => Hex.Va(Address);
}

public sealed record ImportHit(string Name, int CallSites, int Callers);

public sealed record DataRefFrom(long Site, long Target, string Kind, string? StringValue, long? TargetFunctionId, string? TargetFunctionName)
{
    public string SiteHex => Hex.Va(Site);
    public string TargetHex => Hex.Va(Target);
    public string KindText => XrefEntry.Describe(Kind);
    public string Detail => StringValue is not null ? "\"" + StringValue + "\"" : TargetFunctionName ?? "";
}

public sealed record VtableMembership(long Vtable, string Class, int Slot)
{
    public string VtableHex => Hex.Va(Vtable);
}

public sealed partial class FersDatabase
{
    private static readonly System.Text.Json.JsonSerializerOptions BlockJsonOptions = new()
    {
        PropertyNamingPolicy = System.Text.Json.JsonNamingPolicy.SnakeCaseLower
    };

    /// <summary>Memory blocks (sections) of the analysed program, from the export metadata. Empty for older imports.</summary>
    public IReadOnlyList<ExportMemoryBlock> GetMemoryBlocks()
    {
        var json = GetMeta("memory_blocks");
        if (string.IsNullOrEmpty(json)) return Array.Empty<ExportMemoryBlock>();
        return System.Text.Json.JsonSerializer.Deserialize<List<ExportMemoryBlock>>(json, BlockJsonOptions) ?? new List<ExportMemoryBlock>();
    }

    /// <summary>
    /// Everything that refers to <paramref name="address"/>: calls and tail calls, data reads/writes, strings,
    /// function pointers taken in code, pointers stored in data tables, and vtable slots.
    /// When the address is a function entry, references to the function are included.
    /// </summary>
    public IReadOnlyList<XrefEntry> ReferencesTo(long address, int limit = 5000)
    {
        using var c = Open();
        var list = new List<XrefEntry>();
        var targetFn = FindByEntry(address);

        void Read(string sql, Func<Microsoft.Data.Sqlite.SqliteDataReader, XrefEntry> map)
        {
            using var cmd = c.CreateCommand();
            cmd.CommandText = sql;
            cmd.Parameters.AddWithValue("$a", address);
            cmd.Parameters.AddWithValue("$id", targetFn?.Id ?? -1);
            cmd.Parameters.AddWithValue("$limit", limit);
            using var r = cmd.ExecuteReader();
            while (r.Read()) list.Add(map(r));
        }

        const string FromFunction = "COALESCE(NULLIF(an.user_name,''), f.name)";
        Read($"""
            SELECT c.kind, c.call_site, f.id, {FromFunction}, f.entry FROM calls c
            JOIN functions f ON f.id = c.caller_id LEFT JOIN annotations an ON an.entry = f.entry
            WHERE c.callee_id = $id OR (c.callee_entry = $a AND c.kind <> 'external') ORDER BY c.call_site LIMIT $limit
            """, r => new XrefEntry(r.GetString(0), r.GetInt64(1), r.GetInt64(2), r.GetString(3), r.GetInt64(4), ""));
        Read($"""
            SELECT d.kind, d.site, f.id, {FromFunction}, f.entry, s.value FROM data_refs d
            JOIN functions f ON f.id = d.function_id LEFT JOIN annotations an ON an.entry = f.entry
            LEFT JOIN strings s ON s.address = d.target
            WHERE d.target = $a ORDER BY d.site LIMIT $limit
            """, r => new XrefEntry(r.GetString(0), r.GetInt64(1), r.GetInt64(2), r.GetString(3), r.GetInt64(4),
                r.IsDBNull(5) ? "" : "\"" + r.GetString(5) + "\""));
        Read("""
            SELECT p.source, v.class, vs.slot FROM pointer_refs p
            LEFT JOIN vtable_slots vs ON vs.function_id = p.function_id
                AND p.source = vs.vtable + vs.slot * 8
            LEFT JOIN vtables v ON v.address = vs.vtable
            WHERE p.function_id = $id ORDER BY p.source LIMIT $limit
            """, r => r.IsDBNull(1)
                ? new XrefEntry("pointer", r.GetInt64(0), null, null, null, "")
                : new XrefEntry("vtable", r.GetInt64(0), null, null, null, $"{r.GetString(1)}::vftable slot {r.GetInt32(2)}"));
        return list;
    }

    /// <summary>Call sites of an imported function, matched on its name ("HeapAlloc" or "KERNEL32.DLL::HeapAlloc").</summary>
    public IReadOnlyList<XrefEntry> ReferencesToImport(string name, int limit = 5000)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = """
            SELECT c.call_site, f.id, COALESCE(NULLIF(an.user_name,''), f.name), f.entry, c.callee_name FROM calls c
            JOIN functions f ON f.id = c.caller_id LEFT JOIN annotations an ON an.entry = f.entry
            WHERE c.kind = 'external' AND (c.callee_name = $n COLLATE NOCASE OR c.callee_name LIKE '%::' || $n ESCAPE '\')
            ORDER BY c.call_site LIMIT $limit
            """;
        cmd.Parameters.AddWithValue("$n", name.Trim());
        cmd.Parameters.AddWithValue("$limit", limit);
        var list = new List<XrefEntry>();
        using var r = cmd.ExecuteReader();
        while (r.Read())
            list.Add(new XrefEntry("external", r.GetInt64(0), r.GetInt64(1), r.GetString(2), r.GetInt64(3), r.GetString(4)));
        return list;
    }

    /// <summary>Imported functions called anywhere in the program, optionally filtered by name.</summary>
    public IReadOnlyList<ImportHit> ListImports(string? filter = null)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = """
            SELECT callee_name, COUNT(*), COUNT(DISTINCT caller_id) FROM calls
            WHERE kind = 'external' AND callee_name IS NOT NULL
            """ + (string.IsNullOrWhiteSpace(filter) ? "" : " AND callee_name LIKE $f ESCAPE '\\'") +
            " GROUP BY callee_name ORDER BY callee_name COLLATE NOCASE";
        if (!string.IsNullOrWhiteSpace(filter)) cmd.Parameters.AddWithValue("$f", "%" + EscapeLike(filter.Trim()) + "%");
        var list = new List<ImportHit>();
        using var r = cmd.ExecuteReader();
        while (r.Read()) list.Add(new ImportHit(r.GetString(0), r.GetInt32(1), r.GetInt32(2)));
        return list;
    }

    /// <summary>Referenced strings containing <paramref name="text"/> (case-insensitive).</summary>
    public IReadOnlyList<StringHit> SearchStrings(string text, int limit = 2000)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = """
            SELECT s.address, s.value, (SELECT COUNT(*) FROM data_refs d WHERE d.target = s.address)
            FROM strings s WHERE s.value LIKE $like ESCAPE '\' ORDER BY s.value COLLATE NOCASE LIMIT $limit
            """;
        cmd.Parameters.AddWithValue("$like", "%" + EscapeLike(text) + "%");
        cmd.Parameters.AddWithValue("$limit", limit);
        var list = new List<StringHit>();
        using var r = cmd.ExecuteReader();
        while (r.Read()) list.Add(new StringHit(r.GetInt64(0), r.GetString(1), r.GetInt32(2)));
        return list;
    }

    /// <summary>Data references made by a function (strings, globals, function pointers).</summary>
    public IReadOnlyList<DataRefFrom> GetDataReferencesFrom(long functionId)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = """
            SELECT d.site, d.target, d.kind, s.value, d.target_function_id, COALESCE(NULLIF(an.user_name,''), f.name)
            FROM data_refs d
            LEFT JOIN strings s ON s.address = d.target
            LEFT JOIN functions f ON f.id = d.target_function_id
            LEFT JOIN annotations an ON an.entry = f.entry
            WHERE d.function_id = $id ORDER BY d.site
            """;
        cmd.Parameters.AddWithValue("$id", functionId);
        var list = new List<DataRefFrom>();
        using var r = cmd.ExecuteReader();
        while (r.Read())
            list.Add(new DataRefFrom(r.GetInt64(0), r.GetInt64(1), r.GetString(2), r.IsDBNull(3) ? null : r.GetString(3),
                r.IsDBNull(4) ? null : r.GetInt64(4), r.IsDBNull(5) ? null : r.GetString(5)));
        return list;
    }

    /// <summary>Vtables (from RTTI analysis) that contain this function, with the slot index.</summary>
    public IReadOnlyList<VtableMembership> GetVtableMemberships(long functionId)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = """
            SELECT vs.vtable, v.class, vs.slot FROM vtable_slots vs JOIN vtables v ON v.address = vs.vtable
            WHERE vs.function_id = $id ORDER BY v.class, vs.slot
            """;
        cmd.Parameters.AddWithValue("$id", functionId);
        var list = new List<VtableMembership>();
        using var r = cmd.ExecuteReader();
        while (r.Read()) list.Add(new VtableMembership(r.GetInt64(0), r.GetString(1), r.GetInt32(2)));
        return list;
    }
}

public sealed partial class FersDatabase
{
    /// <summary>Calls and jumps from OTHER functions that land inside this function's body (not at its entry).</summary>
    public IReadOnlyList<(long Target, string Kind, string From)> GetBranchesIntoBody(long functionId, long entry, long maxAddress)
    {
        using var c = Open();
        using var cmd = c.CreateCommand();
        cmd.CommandText = """
            SELECT c.callee_entry, c.kind, COALESCE(NULLIF(an.user_name,''), f.name) FROM calls c
            JOIN functions f ON f.id = c.caller_id LEFT JOIN annotations an ON an.entry = f.entry
            WHERE c.callee_entry > $entry AND c.callee_entry <= $max AND c.caller_id <> $id AND c.kind <> 'external'
            ORDER BY c.callee_entry
            """;
        cmd.Parameters.AddWithValue("$entry", entry);
        cmd.Parameters.AddWithValue("$max", maxAddress);
        cmd.Parameters.AddWithValue("$id", functionId);
        var list = new List<(long, string, string)>();
        using var r = cmd.ExecuteReader();
        while (r.Read()) list.Add((r.GetInt64(0), r.GetString(1), r.GetString(2)));
        return list;
    }
}
