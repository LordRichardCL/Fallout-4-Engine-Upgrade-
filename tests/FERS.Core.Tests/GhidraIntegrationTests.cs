using FERS.Core.Analysis;
using FERS.Core.Data;
using FERS.Core.Ghidra;
using FERS.Core.Workspace;
using Xunit;
using Xunit.Abstractions;

namespace FERS.Core.Tests;

/// <summary>
/// End-to-end tests against a real Ghidra installation. They are skipped unless both are set:
///   FERS_GHIDRA_HEADLESS  path to support/analyzeHeadless(.bat)
///   FERS_TEST_TARGET      path to a compiled tests/TestTarget/fers_test_target.exe
/// </summary>
public class GhidraIntegrationTests
{
    private readonly ITestOutputHelper _output;

    public GhidraIntegrationTests(ITestOutputHelper output) => _output = output;

    private static (string Launcher, string Target) Require()
    {
        var launcher = Environment.GetEnvironmentVariable("FERS_GHIDRA_HEADLESS");
        var target = Environment.GetEnvironmentVariable("FERS_TEST_TARGET");
        Skip.If(string.IsNullOrEmpty(launcher) || !File.Exists(launcher), "FERS_GHIDRA_HEADLESS not set");
        Skip.If(string.IsNullOrEmpty(target) || !File.Exists(target), "FERS_TEST_TARGET not set");
        return (launcher!, target!);
    }

    [SkippableFact]
    public async Task Full_pipeline_then_single_function_decompile()
    {
        var (launcher, target) = Require();
        using var tmp = new TempDir();
        var scripts = ScriptLocator.Find(AppContext.BaseDirectory)
                      ?? throw new DirectoryNotFoundException("GhidraScripts not found above test output directory");

        var originalHash = TargetIdentifier.ComputeSha256(target);
        var originalWrite = File.GetLastWriteTimeUtc(target);

        var workspace = new FersWorkspace(tmp.Combine("ws"));
        var pipeline = new AnalysisPipeline(workspace);
        var inspected = pipeline.Inspect(target);
        Assert.NotNull(inspected.Pe);

        var lines = new System.Collections.Concurrent.ConcurrentQueue<string>();
        void Log(string line) { lines.Enqueue(line); if (line.Contains("FERS") || line.Contains("Step ") || line.Contains("still running") || line.Contains("Reusing") || line.Contains("ERROR")) _output.WriteLine(line); }
        var exportOptions = new ExportOptions { DecompileTimeoutSeconds = 30, Heartbeat = TimeSpan.FromSeconds(2) };
        var result = await pipeline.RunAsync(inspected, launcher, scripts, exportOptions, Log);

        // Two steps: analysis saved to the project, then the export. Heartbeat lines while Ghidra runs.
        Assert.Contains(lines, l => l.Contains("Step 1 of 2"));
        Assert.Contains(lines, l => l.Contains("REPORT: Save succeeded"));
        Assert.Contains(lines, l => l.Contains("Step 2 of 2"));
        Assert.Contains(lines, l => l.StartsWith("Ghidra still running:"));
        Assert.NotNull(result.Profile.AnalysisSavedUtc);

        Assert.Null(result.Problem);
        Assert.Equal(0, result.GhidraExitCode);
        Assert.NotNull(result.Import);
        Assert.True(result.Import!.Functions > 10);

        // The original executable is untouched; Ghidra analysed the read-only copy.
        Assert.Equal(originalHash, TargetIdentifier.ComputeSha256(target));
        Assert.Equal(originalWrite, File.GetLastWriteTimeUtc(target));
        Assert.True(File.GetAttributes(result.Profile.WorkingCopyPath).HasFlag(FileAttributes.ReadOnly));

        var db = new FersDatabase(result.Profile.DatabasePath);
        // The working copy has no PDB beside it, so Ghidra sees a stripped binary (as with Fallout4.exe):
        // identify functions by their known addresses, not by name.
        var reg = db.FindByEntry(Fixtures.RegisterArchive)!;
        var main = db.FindByEntry(Fixtures.Main)!;
        Assert.StartsWith("FUN_", reg.Name);
        var regDetail = db.GetDetail(reg.Id)!;
        _output.WriteLine($"{reg.Name}: {reg.Confidence} name={regDetail.NameSource} sig={regDetail.SignatureSource}");
        Assert.Equal("DEFAULT", regDetail.NameSource);
        Assert.Equal("Low", reg.Confidence);
        Assert.Contains(db.GetIncomingCalls(reg.Id), e => e.OtherId == main.Id);
        Assert.Contains(db.Search(new FunctionQuery { Text = "registering", Mode = SearchMode.Pseudocode }).Rows,
            r => r.Id == reg.Id);

        // Phase 3: control flow, call paths and instruction search from a fresh Ghidra run.
        var checksum = db.FindByEntry(Fixtures.ArchiveChecksum)!;
        var blocks = db.GetBlocks(checksum.Id);
        Assert.Equal(5, blocks.Count);
        Assert.Contains(blocks, b => b.Successors.Any(e => e.To == b.Start)); // the loop
        Assert.Equal(new[] { main.Id, reg.Id, checksum.Id },
            Assert.Single(FERS.Core.Graphs.CallGraphBuilder.FindPaths(db, main.Id, checksum.Id)));
        Assert.Contains(FERS.Core.Assembly.InstructionSearch.Run(db, "JMP RAX", FERS.Core.Assembly.InstructionSearchMode.Text).Matches,
            m => m.Address == 0x1400010AA);

        // Phase 4: cross-references and classification straight from the pipeline (stripped binary, no RTTI).
        Assert.Contains(db.ReferencesToImport("HeapAlloc"), r => r.FromFunctionId == main.Id);
        var registering = Assert.Single(db.SearchStrings("registering archive"));
        Assert.Contains(db.ReferencesTo(registering.Address), r => r.FromFunctionId == reg.Id && r.Kind == "string");
        Assert.Contains(db.GetDataReferencesFrom(main.Id), r => r.Kind == "write");
        Assert.True(db.HasClassification);
        Assert.Equal("archive", db.GetClassification(reg.Id).Single(a => a.IsPrimary).SubsystemId);
        Assert.Equal("memory", db.GetClassification(main.Id).Single(a => a.IsPrimary).SubsystemId);

        // Phase 5: Atlas address verification and FormID pattern finder on the stripped binary.
        var tsv = FERS.Core.Atlas.AtlasAddressFile.Header + "\n" +
                  "1.10.163.0\tTest::RegisterArchive\tfunction\t0x00001050\tdocumented\tmedium\ttest\t-";
        var check = Assert.Single(FERS.Core.Atlas.AddressVerifier.Verify(db,
            FERS.Core.Atlas.AtlasAddressFile.Parse(tsv, "t").Entries, "1.10.163.0", result.Profile.Sha256, result.Profile.Name));
        Assert.Equal(FERS.Core.Atlas.VerificationOutcome.Located, check.Outcome);
        var patterns = FERS.Core.Atlas.FormIdPatternFinder.Scan(db);
        Assert.Equal(0x140001190, patterns.Candidates[0].Entry);   // make_form_id, found without symbols

        // Phase 6: findings export from a confirmed note; signature written for the C++ cross-check
        // (CI runs: atlas-inspect signature <exe> $FERS_SIGNATURE_OUT Test::RegisterArchive 1.10.163.0).
        db.SaveAnnotation(new Annotation { Entry = Fixtures.RegisterArchive, UserName = "Test::RegisterArchive", Status = ResearchStatuses.Confirmed });
        var findings = FERS.Core.Atlas.FindingsExporter.Collect(db, "1.10.163.0", result.Profile.Sha256, result.Profile.Name,
            new FERS.Core.Atlas.FindingsOptions());
        var record = Assert.Single(findings.Records);
        Assert.NotNull(record.BytePattern);
        Assert.Equal("located", record.AddressStatus);
        if (Environment.GetEnvironmentVariable("FERS_SIGNATURE_OUT") is { Length: > 0 } sigOut)
            File.WriteAllText(sigOut, FERS.Core.Atlas.FindingsExporter.ToSignatureRows(findings));

        // Phase 7: hook-site research on the stripped binary.
        var loop = db.FindByEntry(0x1400011D0)!;
        var sites = FERS.Core.Atlas.HookSiteAnalyzer.Analyze(db, loop.Id);
        Assert.All(sites.EntryDetours, d => Assert.Equal(FERS.Core.Atlas.HookVerdict.Unsafe, d.Verdict));
        Assert.Equal(FERS.Core.Atlas.HookVerdict.Recommended, Assert.Single(sites.CallSites).Verdict);

        // A second run reuses the saved analysis: no import, export only, same result.
        File.Delete(Path.Combine(result.Profile.ReportDir, "metadata.json"));
        lines.Clear();
        var rerun = await new AnalysisPipeline(workspace).RunAsync(inspected, launcher, scripts, exportOptions, Log);
        Assert.Null(rerun.Problem);
        Assert.Contains(lines, l => l.Contains("Reusing the full Ghidra analysis saved"));
        Assert.DoesNotContain(lines, l => l.Contains("Step 1 of 2") || l.Contains("IMPORTING"));
        Assert.Equal(result.Import!.Functions, rerun.Import!.Functions);

        // The lighter analysis is a different saved analysis: it re-analyses with the two analyzers off.
        lines.Clear();
        var lean = await new AnalysisPipeline(workspace).RunAsync(inspected, launcher, scripts,
            new ExportOptions { DecompileTimeoutSeconds = 30, AnalysisMode = AnalysisMode.Lean }, Log);
        Assert.Null(lean.Problem);
        Assert.Contains(lines, l => l.Contains("FERS: analysis option Decompiler Parameter ID = false"));
        Assert.Contains(lines, l => l.Contains("FERS: analysis option Create Address Tables = false"));
        Assert.Equal("Lean", workspace.LoadProfile(result.Profile.Name)!.AnalysisMode);
        Assert.True(lean.Import!.Functions > 10);
        // Back to full: the lean analysis must not be reused for it.
        Assert.False(workspace.LoadProfile(result.Profile.Name)!.HasReusableAnalysis(launcher, "Full"));

        // Profile can be found again by listing the workspace.
        Assert.Contains(workspace.ListProfiles(), p => p.Name == result.Profile.Name);

        var dispatch = db.FindByEntry(Fixtures.Dispatch)!;
        var single = await SingleFunctionDecompiler.RunAsync(launcher, result.Profile.GhidraProjectDir,
            result.Profile.GhidraProjectName, result.Profile.ProgramName, scripts, dispatch.Entry, 60,
            workspace.TempDir, _ => { });
        Assert.Equal("complete", single.Status);
        Assert.Contains("(*", single.Pseudocode); // the indirect call through the function pointer

        db.UpdatePseudocode(dispatch.Id, single.Status, single.Pseudocode, single.Error);
        Assert.Equal("complete", db.GetDetail(dispatch.Id)!.Summary.DecompileStatus);
    }
}
