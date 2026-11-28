using FERS.Core.Data;
using FERS.Core.Systems;
using Xunit;

namespace FERS.Core.Tests;

/// <summary>Phase 4: cross-references and subsystem classification, against a real Ghidra export (format 4).</summary>
public class CrossReferenceTests : IDisposable
{
    // Addresses from the fixture (real Ghidra output for tests/TestTarget).
    private const long RegisteringString = 0x14002A000;   // "FERS_TEST: registering archive %s\n"
    private const long Ba2String = 0x14002A023;           // "Fallout4 - Textures1.ba2"
    private const long HandlerTable = 0x14002A040;        // g_handlers, labelled BSResource::ArchiveHandler::vftable
    private const long LastResult = 0x140037058;          // g_last_result
    private const long DoubleIt = 0x140001080;
    private const long NegateIt = 0x140001090;

    private readonly TempDir _tmp = new();
    private readonly FersDatabase _db;

    public CrossReferenceTests()
    {
        _db = new FersDatabase(_tmp.Combine("fers.db"));
        ExportImporter.Import(Fixtures.ExportDir, _db);
    }

    public void Dispose() => _tmp.Dispose();

    private long Id(long entry) => _db.FindByEntry(entry)!.Id;

    [Fact]
    public void Calls_to_a_function()
    {
        var refs = _db.ReferencesTo(Fixtures.RegisterArchive);
        var call = Assert.Single(refs);
        Assert.Equal("direct", call.Kind);
        Assert.Equal(Fixtures.Main, call.FromFunctionEntry);
    }

    [Fact]
    public void String_reference_with_value()
    {
        var refs = _db.ReferencesTo(RegisteringString);
        var r = Assert.Single(refs);
        Assert.Equal("string", r.Kind);
        Assert.Equal(Fixtures.RegisterArchive, r.FromFunctionEntry);
        Assert.Contains("registering archive", r.Detail);
    }

    [Fact]
    public void Global_reads_and_writes()
    {
        var refs = _db.ReferencesTo(LastResult);
        Assert.Contains(refs, r => r.Kind == "write" && r.FromFunctionEntry == Fixtures.Main);
        Assert.Contains(refs, r => r.Kind == "read" && r.FromFunctionEntry == Fixtures.Main);
    }

    [Fact]
    public void Vtable_slots_reference_methods()
    {
        var refs = _db.ReferencesTo(DoubleIt);
        var slot = Assert.Single(refs, r => r.Kind == "vtable");
        Assert.Equal(HandlerTable, slot.FromAddress);
        Assert.Equal("BSResource::ArchiveHandler::vftable slot 0", slot.Detail);
        Assert.Null(slot.FromFunctionId);

        var membership = Assert.Single(_db.GetVtableMemberships(Id(NegateIt)));
        Assert.Equal(("BSResource::ArchiveHandler", 1), (membership.Class, membership.Slot));
    }

    [Fact]
    public void The_table_itself_is_referenced_by_main()
    {
        Assert.Contains(_db.ReferencesTo(HandlerTable), r => r.Kind == "data" && r.FromFunctionEntry == Fixtures.Main);
    }

    [Theory]
    [InlineData("HeapAlloc")]
    [InlineData("KERNEL32.DLL::HeapAlloc")]
    [InlineData("heapalloc")]
    public void Import_call_sites_by_name(string name)
    {
        var refs = _db.ReferencesToImport(name);
        var r = Assert.Single(refs);
        Assert.Equal(Fixtures.Main, r.FromFunctionEntry);
        Assert.Equal("KERNEL32.DLL::HeapAlloc", r.Detail);
    }

    [Fact]
    public void Import_list()
    {
        var imports = _db.ListImports("heap");
        Assert.Contains(imports, i => i.Name == "KERNEL32.DLL::HeapAlloc" && i.Callers == 1);
        Assert.Contains(imports, i => i.Name == "KERNEL32.DLL::HeapFree");
        Assert.DoesNotContain(imports, i => i.Name.Contains("GetProcessHeap") == false && !i.Name.Contains("Heap", StringComparison.OrdinalIgnoreCase));
    }

    [Fact]
    public void Outgoing_calls_name_imports()
    {
        var heap = _db.GetOutgoingCalls(Id(Fixtures.Main)).Where(e => e.Kind == "external").Select(e => e.DisplayName).ToList();
        Assert.Contains("KERNEL32.DLL::HeapAlloc", heap);
        Assert.DoesNotContain("(no function at target)", heap);
    }

    [Fact]
    public void External_calls_do_not_resolve_to_internal_functions()
    {
        // External call targets live in Ghidra's EXTERNAL address space (small numbers) and must never
        // be matched against real function entries.
        Assert.DoesNotContain(_db.GetOutgoingCalls(Id(Fixtures.Main)), e => e.Kind == "external" && e.OtherId is not null);
    }

    [Fact]
    public void String_search()
    {
        var hit = Assert.Single(_db.SearchStrings(".ba2"));
        Assert.Equal(Ba2String, hit.Address);
        Assert.Equal("Fallout4 - Textures1.ba2", hit.Value);
        Assert.Equal(1, hit.ReferenceCount);
        // "%" is matched literally: unescaped, "%s" would match every string containing an "s".
        Assert.Equal("FERS_TEST: registering archive %s\n", Assert.Single(_db.SearchStrings("%s")).Value);
    }

    [Fact]
    public void Data_references_from_a_function()
    {
        var refs = _db.GetDataReferencesFrom(Id(Fixtures.Main));
        Assert.Contains(refs, r => r.Kind == "string" && r.StringValue == "Fallout4 - Textures1.ba2");
        Assert.Contains(refs, r => r.Kind == "write" && r.Target == LastResult);
    }

    [Fact]
    public void Older_databases_are_upgraded_in_place()
    {
        var path = _tmp.Combine("old.db");
        var db = new FersDatabase(path);
        ExportImporter.Import(Fixtures.ExportDir, db);
        using (var c = db.Open())
            FersDatabase.Exec(c, "DROP INDEX ix_calls_callee_name; DROP TABLE data_refs; DROP TABLE vtables; DROP TABLE vtable_slots; DROP TABLE classification; ALTER TABLE calls DROP COLUMN callee_name;");

        var reopened = new FersDatabase(path);
        Assert.Empty(reopened.GetDataReferencesFrom(Id(Fixtures.Main)));
        Assert.Empty(reopened.ReferencesToImport("HeapAlloc"));
        Assert.Empty(reopened.GetSubsystemCounts());
        Assert.Single(reopened.ReferencesTo(Fixtures.RegisterArchive)); // calls still work
    }
}

public class SubsystemClassifierTests : IDisposable
{
    private readonly TempDir _tmp = new();
    private readonly FersDatabase _db;

    public SubsystemClassifierTests()
    {
        _db = new FersDatabase(_tmp.Combine("fers.db"));
        ExportImporter.Import(Fixtures.ExportDir, _db);
    }

    public void Dispose() => _tmp.Dispose();

    private long Id(long entry) => _db.FindByEntry(entry)!.Id;

    private IReadOnlyList<SubsystemAssignment> Classify(long entry) => _db.GetClassification(Id(entry));

    [Fact]
    public void Default_rules_load_and_cover_the_eight_subsystems()
    {
        var rules = SubsystemRuleSet.Default();
        rules.Validate();
        Assert.Equal(new[] { "memory", "archive", "plugin", "papyrus", "rendering", "world", "actor", "save" },
            rules.Subsystems.Select(s => s.Id));
    }

    [Fact]
    public void String_evidence_classifies_register_archive()
    {
        SubsystemClassifier.Run(_db, SubsystemRuleSet.Default());
        var a = Assert.Single(Classify(Fixtures.RegisterArchive));
        Assert.Equal("archive", a.SubsystemId);
        Assert.Equal(EvidenceLevels.Moderate, a.Level);
        Assert.Contains(a.Evidence, e => e.Type == "string" && e.Detail.Contains("registering archive"));
    }

    [Fact]
    public void Import_evidence_wins_over_string_evidence_in_main()
    {
        SubsystemClassifier.Run(_db, SubsystemRuleSet.Default());
        var result = Classify(Fixtures.Main);
        var primary = Assert.Single(result, a => a.IsPrimary);
        Assert.Equal("memory", primary.SubsystemId);       // HeapAlloc + HeapFree (+ GetProcessHeap) = capped at 4
        Assert.Equal(4, primary.Score);
        Assert.Contains(primary.Evidence, e => e.Type == "import" && e.Detail == "KERNEL32.DLL::HeapAlloc");
        Assert.Contains(result, a => a.SubsystemId == "archive" && !a.IsPrimary); // the .ba2 string is still recorded
    }

    [Fact]
    public void Rtti_class_evidence_classifies_virtual_methods()
    {
        SubsystemClassifier.Run(_db, SubsystemRuleSet.Default());
        var a = Assert.Single(Classify(0x140001080));
        Assert.Equal("archive", a.SubsystemId);
        Assert.Equal(SubsystemClassifier.ClassWeight, a.Score);
        Assert.Equal("BSResource::ArchiveHandler", Assert.Single(a.Evidence).Detail);
    }

    [Fact]
    public void Functions_without_evidence_are_not_classified()
    {
        SubsystemClassifier.Run(_db, SubsystemRuleSet.Default());
        Assert.Empty(Classify(Fixtures.Dispatch)); // one classified neighbour is not enough to infer
    }

    [Fact]
    public void User_tags_are_strong_and_drive_one_hop_inference()
    {
        _db.SaveAnnotation(new Annotation { Entry = Fixtures.Main, Tags = "archive, startup" });
        SubsystemClassifier.Run(_db, SubsystemRuleSet.Default());

        var main = Assert.Single(Classify(Fixtures.Main), a => a.IsPrimary);
        Assert.Equal("archive", main.SubsystemId);
        Assert.Equal(EvidenceLevels.Strong, main.Level);

        // printf has no direct evidence; both of its classified neighbours (main, register_archive) are archive.
        var printf = _db.FindByName("printf")!;
        var inferred = Assert.Single(_db.GetClassification(printf.Id));
        Assert.Equal(EvidenceLevels.Inferred, inferred.Level);
        Assert.Equal("archive", inferred.SubsystemId);
        Assert.Contains("2 of 2", Assert.Single(inferred.Evidence).Detail);
    }

    [Fact]
    public void Inference_does_not_chain()
    {
        _db.SaveAnnotation(new Annotation { Entry = Fixtures.Main, Tags = "archive" });
        SubsystemClassifier.Run(_db, SubsystemRuleSet.Default());
        // Every inferred function must have at least two neighbours with *direct* evidence.
        var inferred = _db.GetSubsystemMembers("archive", primaryOnly: true, includeInferred: true).Where(m => m.Level == EvidenceLevels.Inferred);
        Assert.All(inferred, m => Assert.Contains("of", m.Evidence.Single().Detail));
    }

    [Fact]
    public void Counts_and_members()
    {
        SubsystemClassifier.Run(_db, SubsystemRuleSet.Default());
        Assert.True(_db.HasClassification);
        var archive = _db.GetSubsystemCounts().Single(c => c.SubsystemId == "archive");
        Assert.Equal(3, archive.Moderate); // register_archive, double_it, negate_it
        Assert.Equal(4, archive.AnyMembership); // + main (secondary)
        var members = _db.GetSubsystemMembers("archive", primaryOnly: false, includeInferred: true);
        Assert.Equal(4, members.Count);
        Assert.Contains("1 class", members.First(m => m.Function.Entry == 0x140001080).EvidenceSummary);
    }

    [Fact]
    public void Reimport_clears_stale_classification()
    {
        SubsystemClassifier.Run(_db, SubsystemRuleSet.Default());
        ExportImporter.Import(Fixtures.ExportDir, _db);
        Assert.False(_db.HasClassification);
        Assert.Empty(_db.GetSubsystemCounts());
    }

    [Fact]
    public void Custom_rules_round_trip_and_bad_patterns_are_reported()
    {
        var path = _tmp.Combine("subsystem-rules.json");
        var rules = SubsystemRuleSet.Default();
        rules.Subsystems.Single(s => s.Id == "save").Strings.Add("result %d");
        rules.Save(path);

        SubsystemClassifier.Run(_db, SubsystemRuleSet.LoadOrDefault(path));
        Assert.Contains(Classify(Fixtures.Main), a => a.SubsystemId == "save");

        File.WriteAllText(path, File.ReadAllText(path).Replace("\"result %d\"", "\"([unclosed\""));
        var ex = Assert.Throws<InvalidDataException>(() => SubsystemRuleSet.LoadOrDefault(path));
        Assert.Contains("Subsystem 'save', strings", ex.Message);
    }

    [Fact]
    public void Missing_rules_file_falls_back_to_defaults()
    {
        Assert.Equal(8, SubsystemRuleSet.LoadOrDefault(_tmp.Combine("nope.json")).Subsystems.Count);
    }
}
