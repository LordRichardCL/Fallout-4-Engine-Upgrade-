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
        var args = GhidraCommands.Analyze(profile.GhidraProjectDir, profile.GhidraProjectName, profile.WorkingCopyPath,
            scriptDir, profile.ReportDir, options, Path.Combine(profile.ReportDir, "ghidra.log"));
        log("Starting Ghidra headless analysis. Fallout4.exe can take a long time (hours with full decompilation).");

        var exit = await GhidraRunner.RunAsync(ghidraLauncher, args, log, cancellationToken).ConfigureAwait(false);
        log($"Ghidra exited with code {exit}.");
        profile.LastAnalyzedUtc = DateTime.UtcNow;
        _workspace.SaveProfile(profile);

        if (!ExportImporter.IsCompleteExport(profile.ReportDir))
            return new PipelineResult(profile, exit, null,
                "The export did not complete (metadata.json missing). Review the log above and ghidra.log in the report folder.");

        var import = await Task.Run(() => ImportReport(profile, importProgress, cancellationToken), cancellationToken)
            .ConfigureAwait(false);
        log($"Imported {import.Functions:N0} functions, {import.Calls:N0} call sites, {import.Decompiled:N0} decompiled " +
            $"in {import.Duration.TotalSeconds:N1}s. {import.PreservedAnnotations:N0} annotations matched.");
        return new PipelineResult(profile, exit, import, exit == 0 ? null : $"Ghidra reported exit code {exit}; results were imported but check the log.");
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
