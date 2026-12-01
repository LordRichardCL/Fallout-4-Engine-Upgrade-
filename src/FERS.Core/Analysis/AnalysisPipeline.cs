using FERS.Core.Data;
using FERS.Core.Ghidra;
using FERS.Core.Pe;
using FERS.Core.Systems;
using FERS.Core.Workspace;

namespace FERS.Core.Analysis;

public sealed record InspectedTarget(string Path, string Sha256, PeImage? Pe, string? PeError, TargetIdentity Identity);

public sealed record PipelineResult(AnalysisProfile Profile, int GhidraExitCode, ImportResult? Import, string? Problem);

/// <summary>
/// The Phase 1 + 2 workflow: identify the executable, make a verified read-only working copy,
/// run Ghidra headless with the FERS export script, then import the export into the profile database.
/// The original executable is only ever opened for reading.
/// </summary>
public sealed class AnalysisPipeline
{
    private readonly FersWorkspace _workspace;

    public AnalysisPipeline(FersWorkspace workspace)
    {
        _workspace = workspace;
    }

    public InspectedTarget Inspect(string exePath)
    {
        var sha = TargetIdentifier.ComputeSha256(exePath);
        PeImage? pe = null;
        string? error = null;
        try { pe = PeImage.Read(exePath); }
        catch (Exception ex) when (ex is InvalidDataException or EndOfStreamException) { error = ex.Message; }
        var catalog = BuildCatalog.Load(_workspace.BuildCatalogPath);
        var identity = TargetIdentifier.Identify(Path.GetFileName(exePath), sha, pe, catalog);
        return new InspectedTarget(exePath, sha, pe, error, identity);
    }

    public async Task<PipelineResult> RunAsync(InspectedTarget target, string ghidraLauncher, string scriptDir,
        ExportOptions options, Action<string> log, IProgress<ImportProgress>? importProgress = null,
        CancellationToken cancellationToken = default)
    {
        _workspace.EnsureCreated();
        var profile = _workspace.CreateProfile(target.Path, target.Sha256, target.Identity, target.Pe?.FileVersion);
        log($"Profile: {profile.Name} ({profile.Label})");

        log("Creating verified read-only working copy…");
        var copied = ReadOnlyCopy.Ensure(target.Path, profile.WorkingCopyPath, target.Sha256);
        log(copied ? $"Working copy created: {profile.WorkingCopyPath}" : $"Working copy verified: {profile.WorkingCopyPath}");

        Directory.CreateDirectory(profile.ReportDir);
        var ghidraLog = Path.Combine(profile.ReportDir, "ghidra.log");
        var exit = 0;

        // Step 1: import + auto-analysis, saved to the Ghidra project. Skipped when a saved analysis of this exact
        // executable by this Ghidra installation exists, so a failed or stopped export never repeats hours of analysis.
        var mode = options.AnalysisMode.ToString();
        if (options.ReuseSavedAnalysis && profile.HasReusableAnalysis(ghidraLauncher, mode))
        {
            log($"Reusing the {mode.ToLowerInvariant()} Ghidra analysis saved {profile.AnalysisSavedUtc!.Value.ToLocalTime():g}: " +
                "skipping import and auto-analysis. (Untick \"Reuse saved Ghidra analysis\" to analyse from scratch.)");
        }
        else
        {
            profile.AnalysisSavedUtc = null;   // -overwrite replaces whatever the project holds
            _workspace.SaveProfile(profile);
            log((options.AnalysisMode == AnalysisMode.Lean
                    ? "Step 1 of 2: Ghidra import and LIGHTER auto-analysis (off: " +
                      string.Join(", ", GhidraCommands.LeanAnalysisOptions.Select(o => o.Split('=')[0])) + "). "
                    : "Step 1 of 2: Ghidra import and full auto-analysis. ") +
                "Fallout4.exe takes hours; the result is saved to the Ghidra project, so if anything after this step fails, " +
                "the next run only repeats the export.");
            var saved = false;
            exit = await GhidraRunner.RunAsync(ghidraLauncher,
                GhidraCommands.ImportAndAnalyze(profile.GhidraProjectDir, profile.GhidraProjectName, profile.WorkingCopyPath, ghidraLog,
                    options.AnalysisMode, scriptDir),
                line => { if (line.Contains("REPORT: Save succeeded", StringComparison.Ordinal)) saved = true; log(line); },
                cancellationToken, options.MaxMemoryGigabytes, options.Heartbeat).ConfigureAwait(false);
            log($"Ghidra analysis step exited with code {exit}.");
            if (exit != 0 || !saved)
            {
                _workspace.SaveProfile(profile);
                return new PipelineResult(profile, exit, null, ExplainIncompleteExport(ghidraLog,
                    "Ghidra's analysis did not complete and was not saved. Review the log above and ghidra.log in the report folder."));
            }
            profile.AnalysisSavedUtc = DateTime.UtcNow;
            profile.AnalysisLauncher = Path.GetFullPath(ghidraLauncher);
            profile.AnalysisSha256 = profile.Sha256;
            profile.AnalysisMode = mode;
            profile.LastAnalyzedUtc = DateTime.UtcNow;
            _workspace.SaveProfile(profile);
            log("Analysis saved to the Ghidra project.");
        }

        // Step 2: FERS export from the saved program (read-only).
        log("Step 2 of 2: FERS export (with decompilation this takes hours for Fallout4.exe). Progress is checkpointed: " +
            "if it is stopped, the next run continues where it left off.");
        exit = await GhidraRunner.RunAsync(ghidraLauncher,
            GhidraCommands.ExportSaved(profile.GhidraProjectDir, profile.GhidraProjectName, profile.ProgramName,
                scriptDir, profile.ReportDir, options, ghidraLog, profile.AnalysisResumeKey),
            log, cancellationToken, options.MaxMemoryGigabytes, options.Heartbeat).ConfigureAwait(false);
        log($"Ghidra exited with code {exit}.");
        _workspace.SaveProfile(profile);

        if (!ExportImporter.IsCompleteExport(profile.ReportDir))
            return new PipelineResult(profile, exit, null, ExplainIncompleteExport(Path.Combine(profile.ReportDir, "ghidra.log")));

        var import = await Task.Run(() => ImportReport(profile, importProgress, cancellationToken), cancellationToken)
            .ConfigureAwait(false);
        log($"Imported {import.Functions:N0} functions, {import.Calls:N0} call sites, {import.Decompiled:N0} decompiled " +
            $"in {import.Duration.TotalSeconds:N1}s. {import.PreservedAnnotations:N0} annotations matched.");
        return new PipelineResult(profile, exit, import, exit == 0 ? null : $"Ghidra reported exit code {exit}; results were imported but check the log.");
    }

    /// <summary>Turns known fatal errors in ghidra.log into an actionable message.</summary>
    public static string ExplainIncompleteExport(string ghidraLog, string? generic = null)
    {
        generic ??= "The export did not complete (metadata.json missing). Review the log above and ghidra.log in the report folder." +
                    " The saved Ghidra analysis is kept: running again repeats only the export.";
        string tail;
        try
        {
            using var stream = new FileStream(ghidraLog, FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
            stream.Seek(Math.Max(0, stream.Length - 256 * 1024), SeekOrigin.Begin);
            tail = new StreamReader(stream).ReadToEnd();
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return generic; }

        // Only the last run in the (appended) log counts.
        var lastRun = tail.LastIndexOf("REPORT: Processing", StringComparison.Ordinal);
        if (lastRun >= 0) tail = tail[lastRun..];
        if (tail.Contains("java.lang.OutOfMemoryError", StringComparison.Ordinal))
            return "Ghidra ran out of memory (java.lang.OutOfMemoryError). Raise \"Java memory (GB)\" in Export options " +
                   "(Fallout4.exe needs about 8 GB or more) and run the analysis again.";
        return generic;
    }

    public ImportResult ImportReport(AnalysisProfile profile, IProgress<ImportProgress>? progress = null,
        CancellationToken cancellationToken = default)
    {
        var meta = ExportImporter.ReadMetadata(profile.ReportDir);
        if (!string.IsNullOrEmpty(meta.ExecutableSha256) &&
            !meta.ExecutableSha256.Equals(profile.Sha256, StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException(
                $"The export was produced from a different executable (SHA-256 {meta.ExecutableSha256}) than profile {profile.Name}.");

        var db = new FersDatabase(profile.DatabasePath);
        var result = ExportImporter.Import(profile.ReportDir, db, progress, cancellationToken);

        progress?.Report(new ImportProgress("Classifying engine subsystems", result.Functions, result.Functions));
        SubsystemClassifier.Run(db, SubsystemRuleSet.LoadOrDefault(_workspace.SubsystemRulesPath), null, cancellationToken);
        profile.LastImportedUtc = DateTime.UtcNow;
        _workspace.SaveProfile(profile);
        return result;
    }
}
