using FERS.Core.Assembly;
using FERS.Core.Data;
using FERS.Core.Graphs;
using Xunit;

namespace FERS.Core.Tests;

public class AssemblyTests : IDisposable
{
    private readonly TempDir _tmp = new();
    private readonly FersDatabase _db;

    public AssemblyTests()
    {
        _db = new FersDatabase(_tmp.Combine("fers.db"));
        ExportImporter.Import(Fixtures.ExportDir, _db);
    }

    public void Dispose() => _tmp.Dispose();

    [Fact]
    public void Listing_round_trips_through_formatting()
    {
        var text = ExportImporter.FormatAssembly("1400010a0\t55\tPUSH RBP\n1400010a1\t4889e5\tMOV RBP,RSP\n1400010aa\t48ffe0\tJMP RAX");
        var ins = AssemblyListing.Parse(text);
        Assert.Equal(3, ins.Count);
        Assert.Equal(0x1400010A1, ins[1].Address);
        Assert.Equal(new byte[] { 0x48, 0x89, 0xE5 }, ins[1].Bytes);
        Assert.Equal("MOV", ins[1].Mnemonic);
        Assert.Equal("RBP,RSP", ins[1].Operands);
        Assert.Equal(0x1400010A4, ins[1].End);
        Assert.True(ins[2].IsJump);
        Assert.Null(ins[2].DirectTarget); // JMP RAX: register operand
    }

    [Fact]
    public void Direct_call_target_is_parsed()
    {
        var reg = _db.FindByEntry(Fixtures.RegisterArchive)!;
        var ins = AssemblyListing.Parse(_db.GetDetail(reg.Id)!.Assembly);
        var call = ins.First(i => i.IsCall && i.DirectTarget == Fixtures.ArchiveChecksum);
        Assert.Equal("CALL", call.Mnemonic);
    }

    [Fact]
    public void Blocks_are_imported_and_cover_all_instructions()
    {
        var fn = _db.FindByEntry(Fixtures.ArchiveChecksum)!;
        var blocks = _db.GetBlocks(fn.Id);
        Assert.Equal(5, blocks.Count);
        Assert.Equal(Fixtures.ArchiveChecksum, blocks[0].Start);

        // Entry block: conditional branch -> taken edge and fall-through edge.
        Assert.Contains(blocks[0].Successors, e => e.Kind == "taken");
        Assert.Contains(blocks[0].Successors, e => e.Kind == "fallthrough");

        // The loop body branches back to itself.
        Assert.Contains(blocks, b => b.Successors.Any(e => e.To == b.Start && e.Kind == "taken"));

        var instructions = AssemblyListing.Parse(_db.GetDetail(fn.Id)!.Assembly);
        var assigned = BasicBlock.Assign(blocks, instructions);
        Assert.Equal(instructions.Count, assigned.Values.Sum(v => v.Count));
    }

    [Fact]
    public void Text_search_matches_instruction_text_only()
    {
        var result = InstructionSearch.Run(_db, "JMP RAX", InstructionSearchMode.Text);
        var match = Assert.Single(result.Matches);
        Assert.Equal(Fixtures.Dispatch, match.FunctionEntry);
        Assert.Equal(0x1400010AA, match.Address);

        // Bytes and addresses are not part of the searched text.
        Assert.Empty(InstructionSearch.Run(_db, "48 FF E0", InstructionSearchMode.Text).Matches);
    }

    [Fact]
    public void Regex_search()
    {
        var result = InstructionSearch.Run(_db, @"^CALL 0x140001000$", InstructionSearchMode.Regex);
        Assert.Equal(Fixtures.RegisterArchive, Assert.Single(result.Matches).FunctionEntry);
    }

    [Fact]
    public void Byte_pattern_search_with_wildcards_spans_instructions()
    {
        // MOV RAX,RCX ; MOV ECX,EDX ; POP RBP in dispatch: 48 89 C8 | 89 D1 | 5D
        var result = InstructionSearch.Run(_db, "48 89 ?? 89 D1 5D", InstructionSearchMode.Bytes);
        var match = Assert.Single(result.Matches);
        Assert.Equal(0x1400010A4, match.Address);
        Assert.Equal("MOV RAX,RCX", match.Instruction);
    }

    [Theory]
    [InlineData("48 8B ?? 05", new[] { 0x48, 0x8B, -1, 0x05 })]
    [InlineData("488B??05", new[] { 0x48, 0x8B, -1, 0x05 })]
    [InlineData("48 ? e8", new[] { 0x48, -1, 0xE8 })]
    public void Byte_patterns_parse(string text, int[] expected)
    {
        var parsed = InstructionSearch.ParseBytePattern(text).Select(b => b.HasValue ? (int)b.Value : -1);
        Assert.Equal(expected, parsed);
    }

    [Theory]
    [InlineData("")]
    [InlineData("?? ??")]
    [InlineData("4")]
    [InlineData("ZZ")]
    public void Bad_byte_patterns_are_rejected(string text) =>
        Assert.ThrowsAny<FormatException>(() => InstructionSearch.ParseBytePattern(text));

    [Fact]
    public void Search_limit_is_reported()
    {
        var result = InstructionSearch.Run(_db, "MOV", InstructionSearchMode.Text, limit: 3);
        Assert.Equal(3, result.Matches.Count);
        Assert.True(result.LimitReached);
    }

    [Fact]
    public void Phase2_export_without_blocks_still_imports()
    {
        using var tmp = new TempDir();
        var lines = File.ReadAllLines(Path.Combine(Fixtures.ExportDir, "functions.jsonl")).Select(l =>
        {
            var node = System.Text.Json.Nodes.JsonNode.Parse(l)!.AsObject();
            Assert.True(node.Remove("blocks"));
            return node.ToJsonString();
        });
        File.WriteAllLines(tmp.Combine("functions.jsonl"), lines);
        var meta = File.ReadAllText(Path.Combine(Fixtures.ExportDir, "metadata.json")).Replace($"\"format_version\": {ExportImporter.SupportedFormatVersions.Max()}", "\"format_version\": 2");
        File.WriteAllText(tmp.Combine("metadata.json"), meta);

        var db = new FersDatabase(tmp.Combine("x.db"));
        var result = ExportImporter.Import(tmp.Path, db);
        Assert.Equal(10, result.Functions);
        Assert.Equal("2", db.GetMeta("export_format_version"));
    }
}

public class CallGraphTests : IDisposable
{
    private readonly TempDir _tmp = new();
    private readonly FersDatabase _db;

    public CallGraphTests()
    {
        _db = new FersDatabase(_tmp.Combine("fers.db"));
        ExportImporter.Import(Fixtures.ExportDir, _db);
    }

    public void Dispose() => _tmp.Dispose();

    private long Id(long entry) => _db.FindByEntry(entry)!.Id;

    [Fact]
    public void Neighborhood_of_register_archive()
    {
        var g = CallGraphBuilder.Neighborhood(_db, Id(Fixtures.RegisterArchive),
            new CallGraphOptions { CallerDepth = 1, CalleeDepth = 1 });

        Assert.Equal(-1, g.Nodes.Single(n => n.Name == "main").Depth);
        Assert.True(g.Nodes.Single(n => n.Name == "register_archive").IsRoot);
        Assert.Equal(1, g.Nodes.Single(n => n.Name == "archive_checksum").Depth);
        Assert.Equal(1, g.Nodes.Single(n => n.Name == "printf").Depth);
        Assert.Contains(g.Edges, e => e.From == Id(Fixtures.Main) && e.To == Id(Fixtures.RegisterArchive));
        // main has callees outside this graph (dispatch, __main).
        Assert.True(g.Nodes.Single(n => n.Name == "main").HasMoreCallees);
        Assert.False(g.Truncated);
    }

    [Fact]
    public void Unresolved_indirect_calls_are_counted_not_drawn()
    {
        var g = CallGraphBuilder.Neighborhood(_db, Id(Fixtures.Dispatch), new CallGraphOptions { CallerDepth = 0, CalleeDepth = 2 });
        var node = Assert.Single(g.Nodes);
        Assert.Equal(1, node.UnresolvedCalls);
        Assert.Empty(g.Edges);
    }

    [Fact]
    public void Node_limit_truncates_and_flags_boundary()
    {
        var g = CallGraphBuilder.Neighborhood(_db, Id(Fixtures.Main), new CallGraphOptions { CalleeDepth = 3, MaxNodes = 3 });
        Assert.Equal(3, g.Nodes.Count);
        Assert.True(g.Truncated);
        Assert.True(g.Nodes.Single(n => n.IsRoot).HasMoreCallees);
    }

    [Fact]
    public void Shortest_paths_main_to_archive_checksum()
    {
        var paths = CallGraphBuilder.FindPaths(_db, Id(Fixtures.Main), Id(Fixtures.ArchiveChecksum));
        var path = Assert.Single(paths);
        Assert.Equal(new[] { Id(Fixtures.Main), Id(Fixtures.RegisterArchive), Id(Fixtures.ArchiveChecksum) }, path);

        var g = CallGraphBuilder.FromPaths(_db, Id(Fixtures.Main), paths);
        Assert.Equal(3, g.Nodes.Count);
        Assert.Equal(2, g.Edges.Count);
        Assert.Equal(2, g.Nodes.Single(n => n.Entry == Fixtures.ArchiveChecksum).Depth);
    }

    [Fact]
    public void No_path_against_call_direction()
    {
        Assert.Empty(CallGraphBuilder.FindPaths(_db, Id(Fixtures.ArchiveChecksum), Id(Fixtures.Main)));
    }

    [Fact]
    public void Dot_output_is_well_formed()
    {
        var g = CallGraphBuilder.Neighborhood(_db, Id(Fixtures.RegisterArchive), new CallGraphOptions());
        var dot = DotWriter.CallGraph(g, "test \"graph\"");
        Assert.StartsWith("digraph \"test \\\"graph\\\"\" {", dot);
        Assert.Contains($"f{Id(Fixtures.Main)} -> f{Id(Fixtures.RegisterArchive)}", dot);
        Assert.EndsWith("}" + Environment.NewLine, dot);

        var fn = Id(Fixtures.ArchiveChecksum);
        var blocks = _db.GetBlocks(fn);
        var cfg = DotWriter.ControlFlow(blocks, BasicBlock.Assign(blocks, AssemblyListing.Parse(_db.GetDetail(fn)!.Assembly)), "cfg");
        Assert.Contains("b140001000 -> b14000103d", cfg);
    }
}

public class LayoutTests
{
    private static LayoutResult Layout(IEnumerable<(long, long)> edges, int nodeCount, int?[]? layers = null, long? root = null)
    {
        var nodes = Enumerable.Range(1, nodeCount)
            .Select(i => new LayoutNodeInput(i, 80, 30, layers?[i - 1]))
            .ToList();
        return LayeredLayout.Compute(nodes, edges.Select(e => new LayoutEdgeInput(e.Item1, e.Item2)).ToList(), null, root);
    }

    private static void AssertNoOverlaps(LayoutResult r)
    {
        foreach (var a in r.Nodes.Values)
            foreach (var b in r.Nodes.Values)
                if (a.Id < b.Id)
                    Assert.False(a.X < b.Right && b.X < a.Right && a.Y < b.Bottom && b.Y < a.Bottom, $"{a.Id} overlaps {b.Id}");
    }

    [Fact]
    public void Diamond_is_layered_top_to_bottom()
    {
        var r = Layout(new[] { (1L, 2L), (1L, 3L), (2L, 4L), (3L, 4L) }, 4);
        Assert.Equal(0, r.Nodes[1].Layer);
        Assert.Equal(1, r.Nodes[2].Layer);
        Assert.Equal(1, r.Nodes[3].Layer);
        Assert.Equal(2, r.Nodes[4].Layer);
        Assert.Equal(0, r.Crossings);
        AssertNoOverlaps(r);
        // Every edge starts at the bottom of its source and ends at the top of its target.
        foreach (var e in r.Edges)
        {
            Assert.Equal(r.Nodes[e.From].Bottom, e.Points[0].Y, 3);
            Assert.Equal(r.Nodes[e.To].Y, e.Points[^1].Y, 3);
        }
    }

    [Fact]
    public void Loop_back_edge_points_upwards()
    {
        var r = Layout(new[] { (1L, 2L), (2L, 3L), (3L, 2L), (3L, 4L) }, 4, root: 1);
        Assert.True(r.Nodes[3].Layer > r.Nodes[2].Layer);
        var back = r.Edges.Single(e => e.From == 3 && e.To == 2);
        Assert.True(back.IsBackEdge);
        Assert.True(back.Points[0].Y > back.Points[^1].Y); // starts at the lower node, ends at the upper one
        Assert.False(r.Edges.Single(e => e.From == 2 && e.To == 3).IsBackEdge);
    }

    [Fact]
    public void Long_edges_get_bend_points()
    {
        var r = Layout(new[] { (1L, 2L), (2L, 3L), (3L, 4L), (1L, 4L) }, 4);
        var longEdge = r.Edges.Single(e => e.From == 1 && e.To == 4);
        Assert.Equal(2 + 2 * 2, longEdge.Points.Count); // start, two points per dummy layer, end
        AssertNoOverlaps(r);
    }

    [Fact]
    public void Self_loop_is_routed_beside_the_node()
    {
        var r = Layout(new[] { (1L, 1L), (1L, 2L) }, 2);
        var loop = r.Edges.Single(e => e.From == 1 && e.To == 1);
        Assert.True(loop.IsSelfLoop);
        Assert.All(loop.Points, p => Assert.True(p.X >= r.Nodes[1].Right - 0.001));
    }

    [Fact]
    public void Fixed_layers_are_respected_and_shifted_to_zero()
    {
        // Call-graph style: caller at -1, root at 0, callees at 1.
        var r = Layout(new[] { (1L, 2L), (2L, 3L), (2L, 4L) }, 4, new int?[] { -1, 0, 1, 1 });
        Assert.Equal(0, r.Nodes[1].Layer);
        Assert.Equal(1, r.Nodes[2].Layer);
        Assert.Equal(2, r.Nodes[3].Layer);
        Assert.True(r.Nodes[1].Y < r.Nodes[2].Y && r.Nodes[2].Y < r.Nodes[3].Y);
        AssertNoOverlaps(r);
    }

    [Fact]
    public void Crossing_reduction_untangles_a_simple_case()
    {
        // Initial order 1,2 over 3,4 with edges 1->4, 2->3 crosses; layout should fix it.
        var r = Layout(new[] { (1L, 4L), (2L, 3L) }, 4, new int?[] { 0, 0, 1, 1 });
        Assert.Equal(0, r.Crossings);
    }

    [Fact]
    public void Layout_is_deterministic_and_handles_wide_graphs()
    {
        var edges = Enumerable.Range(2, 60).Select(i => (1L, (long)i)).Concat(Enumerable.Range(2, 59).Select(i => ((long)i, (long)i + 1))).ToList();
        var a = Layout(edges, 61);
        var b = Layout(edges, 61);
        Assert.Equal(a.Nodes.Values.Select(n => (n.Id, n.X, n.Y)), b.Nodes.Values.Select(n => (n.Id, n.X, n.Y)));
        AssertNoOverlaps(a);
    }

    [Fact]
    public void Compiler_shaped_cfg_stays_compact()
    {
        // Fall-through chain with short forward branches and a few loops, like real functions.
        // Regression guard: greedy placement used to drift this to ~18,000 px wide.
        var rnd = new Random(11);
        const int n = 100;
        var nodes = Enumerable.Range(0, n).Select(i => new LayoutNodeInput(i, 160 + rnd.Next(120), 30 + 13 * rnd.Next(1, 12))).ToList();
        var edges = new List<LayoutEdgeInput>();
        for (var i = 0; i + 1 < n; i++)
        {
            if (rnd.NextDouble() < 0.85) edges.Add(new LayoutEdgeInput(i, i + 1));
            if (rnd.NextDouble() < 0.45) edges.Add(new LayoutEdgeInput(i, Math.Min(n - 1, i + rnd.Next(2, 9))));
            if (rnd.NextDouble() < 0.08 && i > 4) edges.Add(new LayoutEdgeInput(i, i - rnd.Next(1, 5)));
        }
        var r = LayeredLayout.Compute(nodes, edges, new LayoutOptions { LayerSpacing = 46, NodeSpacing = 34 }, 0);

        var widestLayer = r.Nodes.Values.GroupBy(x => x.Layer).Max(g => g.Sum(x => x.Width + 34));
        Assert.True(r.Width < widestLayer * 1.6, $"layout width {r.Width:0} vs widest layer {widestLayer:0}");
        AssertNoOverlaps(r);
    }

    [Fact]
    public void Empty_graph()
    {
        var r = LayeredLayout.Compute(Array.Empty<LayoutNodeInput>(), Array.Empty<LayoutEdgeInput>());
        Assert.Empty(r.Nodes);
    }
}

public class ResolverAndListingTests : IDisposable
{
    private readonly TempDir _tmp = new();
    private readonly FersDatabase _db;

    public ResolverAndListingTests()
    {
        _db = new FersDatabase(_tmp.Combine("fers.db"));
        ExportImporter.Import(Fixtures.ExportDir, _db);
    }

    public void Dispose() => _tmp.Dispose();

    [Theory]
    [InlineData("0x140001050")]
    [InlineData("140001054")]          // inside the function
    [InlineData("+0x1050")]
    [InlineData("rva:1050")]
    [InlineData("FUN_140001050")]
    [InlineData("register_archive")]
    public void Resolves_all_reference_forms(string token)
    {
        var f = FunctionResolver.Resolve(_db, token, FunctionResolver.ImageBase(_db));
        Assert.Equal(Fixtures.RegisterArchive, f?.Entry);
    }

    [Fact]
    public void Unknown_token_resolves_to_null()
    {
        Assert.Null(FunctionResolver.Resolve(_db, "no_such_function", Fixtures.ImageBase));
        Assert.Null(FunctionResolver.Resolve(_db, "0x1", Fixtures.ImageBase));
    }

    [Theory]
    [InlineData("  iVar1 = FUN_140001000(param_1);", 14, "FUN_140001000")]
    [InlineData("CALL 0x140001e60", 8, "0x140001e60")]
    [InlineData("Foo::Bar(x)", 2, "Foo::Bar")]
    public void Token_extraction(string text, int offset, string expected) =>
        Assert.Equal(expected, FunctionResolver.TokenAt(text, offset));

    [Fact]
    public void Annotated_listing_has_block_headers_and_call_names()
    {
        var reg = _db.FindByEntry(Fixtures.RegisterArchive)!;
        var names = _db.GetOutgoingCalls(reg.Id).Where(c => c.OtherEntry is not null)
            .GroupBy(c => c.OtherEntry!.Value).ToDictionary(g => g.Key, g => g.First().DisplayName);
        var instructions = AssemblyListing.Parse(_db.GetDetail(reg.Id)!.Assembly);
        var listing = AnnotatedListing.Build(instructions, _db.GetBlocks(reg.Id), names, "register_archive");

        Assert.Contains("; → archive_checksum", listing.Text);
        Assert.Contains("; ── block 0x140001050", listing.Text);
        var lines = listing.Text.Split('\n');
        Assert.StartsWith("0x140001050", lines[listing.LineOfAddress[0x140001050] - 1]);
        Assert.StartsWith("; ── block", lines[listing.LineOfBlock[0x140001050] - 1]);
    }

    [Fact]
    public void Loop_blocks_show_predecessors_and_kinds()
    {
        var fn = _db.FindByEntry(Fixtures.ArchiveChecksum)!;
        var listing = AnnotatedListing.Build(AssemblyListing.Parse(_db.GetDetail(fn.Id)!.Assembly), _db.GetBlocks(fn.Id),
            new Dictionary<long, string>(), "archive_checksum");
        Assert.Contains("(taken)", listing.Text);
        Assert.Contains("(fallthrough)", listing.Text);
        Assert.Contains("→ block 0x140001020", listing.Text); // the loop's backward jump target
    }
}
