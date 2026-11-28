using FERS.Core.Analysis;
using FERS.Core.Data;
using Xunit;

namespace FERS.Core.Tests;

/// <summary>Imports a subset of a real Ghidra export and checks the Function Explorer queries.</summary>
public class DatabaseTests : IDisposable
{
    private readonly TempDir _tmp = new();
    private readonly FersDatabase _db;
    private readonly ImportResult _import;

    public DatabaseTests()
    {
        _db = new FersDatabase(_tmp.Combine("fers.db"));
        _import = ExportImporter.Import(Fixtures.ExportDir, _db);
    }

    public void Dispose() => _tmp.Dispose();

    [Fact]
    public void Import_counts_match_fixture()
    {
        Assert.Equal(11, _import.Functions);
        Assert.Equal(11, _import.Decompiled);
        var summary = _db.GetSummary();
        Assert.Equal(11, summary.FunctionCount);
        Assert.Equal(Fixtures.ImageBase, summary.ImageBase);
        Assert.Equal("11.4.2", summary.GhidraVersion);
    }

    [Fact]
    public void Rva_is_entry_minus_image_base()
    {
        var f = _db.FindByEntry(Fixtures.RegisterArchive)!;
        Assert.Equal(0x1050, f.Rva);
        Assert.Equal("register_archive", f.Name);
        Assert.Equal("+0x1050", f.RvaHex);
    }

    [Fact]
    public void Search_by_name_address_and_rva()
    {
        Assert.Equal("register_archive", _db.Search(new FunctionQuery { Text = "register" }).Rows.Single().Name);
        Assert.Equal("dispatch", _db.Search(new FunctionQuery { Text = "0x1400010A0" }).Rows.Single().Name);
        Assert.Contains(_db.Search(new FunctionQuery { Text = "10b0" }).Rows, r => r.Name == "main");
    }

    [Fact]
    public void Like_wildcards_are_escaped()
    {
        // "_" must match a literal underscore, not any character
        // (unescaped, "e_i" would also match "regi" in register_archive).
        var rows = _db.Search(new FunctionQuery { Text = "e_i" }).Rows.Select(r => r.Name).OrderBy(n => n);
        Assert.Equal(new[] { "double_it", "negate_it" }, rows);
    }

    [Fact]
    public void Pseudocode_full_text_search_finds_identifiers()
    {
        var rows = _db.Search(new FunctionQuery { Text = "archive_checksum", Mode = SearchMode.Pseudocode }).Rows;
        Assert.Contains(rows, r => r.Name == "register_archive");
        Assert.Contains(rows, r => r.Name == "archive_checksum");
        Assert.DoesNotContain(rows, r => r.Name == "dispatch");
    }

    [Fact]
    public void Pseudocode_prefix_search()
    {
        var rows = _db.Search(new FunctionQuery { Text = "archive_check", Mode = SearchMode.Pseudocode }).Rows;
        Assert.Contains(rows, r => r.Name == "register_archive");
    }

    [Fact]
    public void Sorting_and_limit()
    {
        var bySize = _db.Search(new FunctionQuery { Sort = SortField.Size, Descending = true }).Rows;
        Assert.True(bySize[0].Size >= bySize[^1].Size);
        var limited = _db.Search(new FunctionQuery { Limit = 3 });
        Assert.Equal(3, limited.Rows.Count);
        Assert.Equal(11, limited.TotalMatches);
    }

    [Fact]
    public void Outgoing_and_incoming_calls()
    {
        var main = _db.FindByEntry(Fixtures.Main)!;
        var outgoing = _db.GetOutgoingCalls(main.Id);
        Assert.Contains(outgoing, e => e.OtherName == "register_archive" && e.Kind == "direct" && e.CanNavigate);
        Assert.Contains(outgoing, e => e.OtherName == "dispatch");

        var reg = _db.FindByEntry(Fixtures.RegisterArchive)!;
        var incoming = _db.GetIncomingCalls(reg.Id);
        Assert.Equal("main", incoming.Single().OtherName);
        Assert.Equal(1, reg.CallerCount);
    }

    [Fact]
    public void Indirect_call_sites_are_kept_without_a_target()
    {
        var dispatch = _db.FindByEntry(Fixtures.Dispatch)!;
        var call = _db.GetOutgoingCalls(dispatch.Id).Single();
        Assert.Equal("indirect_tailcall", call.Kind);
        Assert.Null(call.OtherId);
        Assert.False(call.CanNavigate);
    }

    [Fact]
    public void Calls_to_functions_outside_the_database_are_unresolved_not_dropped()
    {
        var printf = _db.FindByName("printf")!;
        Assert.All(_db.GetOutgoingCalls(printf.Id), e => Assert.Null(e.OtherId));
        Assert.Equal(3, _db.GetOutgoingCalls(printf.Id).Count);
    }

    [Fact]
    public void Find_containing_resolves_mid_function_address()
    {
        Assert.Equal("register_archive", _db.FindContaining(Fixtures.RegisterArchive + 4)!.Name);
    }

    [Fact]
    public void Detail_has_metadata_pseudocode_and_assembly()
    {
        var id = _db.FindByEntry(Fixtures.RegisterArchive)!.Id;
        var d = _db.GetDetail(id)!;
        Assert.Equal("IMPORTED", d.NameSource);
        Assert.Contains("register_archive", d.Signature);
        Assert.Single(d.Parameters);
        Assert.Contains("archive_checksum", d.Pseudocode);
        Assert.StartsWith("0x140001050  ", d.Assembly);
        Assert.Equal(ConfidenceRules.High, d.Summary.Confidence);
        Assert.NotEmpty(d.ConfidenceReasons);
    }

    [Fact]
    public void Annotations_change_display_name_and_survive_reimport()
    {
        _db.SaveAnnotation(new Annotation
        {
            Entry = Fixtures.ArchiveChecksum, UserName = "BSArchive_HashName", Status = ResearchStatuses.Hypothesis,
            Tags = "ba2", Notes = "Looks like a name hash."
        });

        Assert.Equal("BSArchive_HashName", _db.FindByEntry(Fixtures.ArchiveChecksum)!.DisplayName);
        Assert.Contains(_db.Search(new FunctionQuery { Text = "BSArchive" }).Rows, r => r.Entry == Fixtures.ArchiveChecksum);
        Assert.Contains(_db.Search(new FunctionQuery { Text = "ba2" }).Rows, r => r.Entry == Fixtures.ArchiveChecksum);
        Assert.Single(_db.Search(new FunctionQuery { OnlyAnnotated = true }).Rows);

        var reimport = ExportImporter.Import(Fixtures.ExportDir, _db);
        Assert.Equal(1, reimport.PreservedAnnotations);
        var a = _db.GetAnnotation(Fixtures.ArchiveChecksum)!;
        Assert.Equal("Looks like a name hash.", a.Notes);
        Assert.Equal(ResearchStatuses.Hypothesis, a.Status);
    }

    [Fact]
    public void Empty_annotation_is_deleted()
    {
        _db.SaveAnnotation(new Annotation { Entry = Fixtures.Main, Comment = "x" });
        _db.SaveAnnotation(new Annotation { Entry = Fixtures.Main });
        Assert.Null(_db.GetAnnotation(Fixtures.Main));
    }

    [Fact]
    public void Updating_pseudocode_keeps_search_index_in_sync()
    {
        var id = _db.FindByEntry(Fixtures.Dispatch)!.Id;
        _db.UpdatePseudocode(id, "complete", "int dispatch(void) { return UniqueMarkerToken; }", null);

        var found = _db.Search(new FunctionQuery { Text = "UniqueMarkerToken", Mode = SearchMode.Pseudocode }).Rows;
        Assert.Equal(id, found.Single().Id);
        // The old text must no longer match.
        var old = _db.Search(new FunctionQuery { Text = "param_1", Mode = SearchMode.Pseudocode }).Rows;
        Assert.DoesNotContain(old, r => r.Id == id);

        _db.UpdatePseudocode(id, "failed", null, "boom");
        var d = _db.GetDetail(id)!;
        Assert.Null(d.Pseudocode);
        Assert.Equal("failed", d.Summary.DecompileStatus);
        Assert.Equal("boom", d.DecompileError);
        Assert.Single(_db.Search(new FunctionQuery { OnlyDecompileProblems = true }).Rows);
    }

    [Fact]
    public void Incomplete_export_is_rejected()
    {
        using var tmp = new TempDir();
        File.Copy(Path.Combine(Fixtures.ExportDir, "functions.jsonl"), tmp.Combine("functions.jsonl"));
        Assert.False(ExportImporter.IsCompleteExport(tmp.Path));
        Assert.Throws<FileNotFoundException>(() => ExportImporter.Import(tmp.Path, new FersDatabase(tmp.Combine("x.db"))));
    }

    [Fact]
    public void Assembly_formatting()
    {
        var text = ExportImporter.FormatAssembly("1400010a0\t4889e5\tMOV RBP,RSP");
        Assert.Equal("0x1400010A0  48 89 E5" + new string(' ', 22) + "  MOV RBP,RSP", text);
    }

    [Fact]
    public void Fts_query_quotes_terms()
    {
        Assert.Equal("\"a\" \"b\"\"c\"*", FersDatabase.BuildFtsQuery("a b\"c"));
    }
}
