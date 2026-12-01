using System.Text.Json;
using FERS.Core.Analysis;

namespace FERS.Core.Workspace;

/// <summary>
/// Everything FERS knows about one analysed executable build. Stored as profile.json in
/// &lt;workspace&gt;/Profiles/&lt;name&gt;/.
/// </summary>
public sealed class AnalysisProfile
{
    public string Name { get; set; } = "";
    public string Label { get; set; } = "";
    public TargetGeneration Generation { get; set; }
    public bool HashVerified { get; set; }
    public string Sha256 { get; set; } = "";
    public string? FileVersion { get; set; }
    public string OriginalPath { get; set; } = "";
    public string WorkingCopyPath { get; set; } = "";
    public string GhidraProjectDir { get; set; } = "";
    public string GhidraProjectName { get; set; } = "";
    public string ProgramName { get; set; } = "";
    public string ReportDir { get; set; } = "";
    public string DatabasePath { get; set; } = "";
    public DateTime CreatedUtc { get; set; } = DateTime.UtcNow;
    public DateTime? LastAnalyzedUtc { get; set; }
    public DateTime? LastImportedUtc { get; set; }

    /// <summary>Set when Ghidra's import + auto-analysis finished and was saved to the Ghidra project
    /// ("REPORT: Save succeeded"). Cleared before every new analysis. Lets a later run repeat only the export.</summary>
    public DateTime? AnalysisSavedUtc { get; set; }
    /// <summary>The launcher (Ghidra installation) that produced the saved analysis; another Ghidra version must re-analyse.</summary>
    public string? AnalysisLauncher { get; set; }
    /// <summary>SHA-256 of the executable the saved analysis belongs to.</summary>
    public string? AnalysisSha256 { get; set; }
    /// <summary>"Full" or "Lean" (see FERS.Core.Ghidra.AnalysisMode); null = saved before modes existed (full).</summary>
    public string? AnalysisMode { get; set; }

    /// <summary>Identifies the saved analysis; the export checkpoint is only resumed against the same one.</summary>
    public string? AnalysisResumeKey =>
        AnalysisSavedUtc is { } t ? $"{t.Ticks:x}-{(AnalysisMode ?? "Full").ToLowerInvariant()}" : null;

    /// <summary>True if the saved Ghidra analysis can be reused for an export with this launcher and analysis mode.</summary>
    public bool HasReusableAnalysis(string launcher, string mode = "Full") =>
        AnalysisSavedUtc is not null &&
        string.Equals(AnalysisMode ?? "Full", mode, StringComparison.OrdinalIgnoreCase) &&
        string.Equals(AnalysisSha256, Sha256, StringComparison.OrdinalIgnoreCase) &&
        AnalysisLauncher is not null &&
        string.Equals(Path.GetFullPath(AnalysisLauncher), Path.GetFullPath(launcher), StringComparison.OrdinalIgnoreCase) &&
        File.Exists(Path.Combine(GhidraProjectDir, GhidraProjectName + ".gpr"));

    public override string ToString() => string.IsNullOrEmpty(Label) ? Name : $"{Label}  ·  {Name}";
}

public sealed class FersWorkspace
{
    private static readonly JsonSerializerOptions JsonOptions = new() { WriteIndented = true };

    public FersWorkspace(string root)
    {
        Root = Path.GetFullPath(root);
    }

    public string Root { get; }
    public string TargetsDir => Path.Combine(Root, "Targets");
    public string GhidraProjectsDir => Path.Combine(Root, "GhidraProjects");
    public string ReportsDir => Path.Combine(Root, "Reports");
    public string ProfilesDir => Path.Combine(Root, "Profiles");
    public string TempDir => Path.Combine(Root, "Temp");
    public string BuildCatalogPath => Path.Combine(Root, "known-builds.json");

    /// <summary>Editable subsystem rules; the built-in defaults are used while this file does not exist.</summary>
    public string SubsystemRulesPath => Path.Combine(Root, "subsystem-rules.json");

    public void EnsureCreated()
    {
        foreach (var dir in new[] { Root, TargetsDir, GhidraProjectsDir, ReportsDir, ProfilesDir, TempDir })
            Directory.CreateDirectory(dir);
    }

    public static string ProfileNameFor(string exePath, string sha256) =>
        SafeName(Path.GetFileNameWithoutExtension(exePath) + "_" + sha256[..12]);

    /// <summary>Creates (or refreshes) the profile for an executable, without touching the original file.</summary>
    public AnalysisProfile CreateProfile(string exePath, string sha256, TargetIdentity identity, Version? fileVersion)
    {
        EnsureCreated();
        var name = ProfileNameFor(exePath, sha256);
        var existing = LoadProfile(name);
        var profile = existing ?? new AnalysisProfile { Name = name };

        profile.Label = identity.Label;
        profile.Generation = identity.Generation;
        profile.HashVerified = identity.HashVerified;
        profile.Sha256 = sha256;
        profile.FileVersion = fileVersion?.ToString();
        profile.OriginalPath = Path.GetFullPath(exePath);
        profile.WorkingCopyPath = Path.Combine(TargetsDir, name, Path.GetFileName(exePath));
        profile.GhidraProjectDir = GhidraProjectsDir;
        profile.GhidraProjectName = name;
        profile.ProgramName = Path.GetFileName(exePath);
        profile.ReportDir = Path.Combine(ReportsDir, name);
        profile.DatabasePath = Path.Combine(ProfilesDir, name, "fers.db");

        SaveProfile(profile);
        return profile;
    }

    public void SaveProfile(AnalysisProfile profile)
    {
        var dir = Path.Combine(ProfilesDir, profile.Name);
        Directory.CreateDirectory(dir);
        File.WriteAllText(Path.Combine(dir, "profile.json"), JsonSerializer.Serialize(profile, JsonOptions));
    }

    public AnalysisProfile? LoadProfile(string name)
    {
        var path = Path.Combine(ProfilesDir, name, "profile.json");
        if (!File.Exists(path)) return null;
        return JsonSerializer.Deserialize<AnalysisProfile>(File.ReadAllText(path), JsonOptions);
    }

    public IReadOnlyList<AnalysisProfile> ListProfiles()
    {
        if (!Directory.Exists(ProfilesDir)) return Array.Empty<AnalysisProfile>();
        return Directory.GetDirectories(ProfilesDir)
            .Select(d => LoadProfile(Path.GetFileName(d)))
            .Where(p => p is not null)
            .Select(p => p!)
            .OrderBy(p => p.Name, StringComparer.OrdinalIgnoreCase)
            .ToList();
    }

    public static string SafeName(string value)
    {
        foreach (var c in Path.GetInvalidFileNameChars()) value = value.Replace(c, '_');
        return value.Replace(' ', '_');
    }
}

public static class ReadOnlyCopy
{
    /// <summary>
    /// Ensures <paramref name="destinationPath"/> is a byte-identical, read-only copy of the source.
    /// The source is only ever opened for reading. Returns true if a new copy was made.
    /// </summary>
    public static bool Ensure(string sourcePath, string destinationPath, string expectedSha256)
    {
        if (Path.GetFullPath(sourcePath).Equals(Path.GetFullPath(destinationPath), StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("The working copy must not be the original executable.");

        Directory.CreateDirectory(Path.GetDirectoryName(destinationPath)!);

        if (File.Exists(destinationPath))
        {
            if (TargetIdentifier.ComputeSha256(destinationPath).Equals(expectedSha256, StringComparison.OrdinalIgnoreCase))
            {
                MakeReadOnly(destinationPath);
                return false;
            }
            File.SetAttributes(destinationPath, FileAttributes.Normal);
            File.Delete(destinationPath);
        }

        File.Copy(sourcePath, destinationPath);
        MakeReadOnly(destinationPath);

        var copyHash = TargetIdentifier.ComputeSha256(destinationPath);
        if (!copyHash.Equals(expectedSha256, StringComparison.OrdinalIgnoreCase))
            throw new IOException($"Working copy hash {copyHash} does not match source hash {expectedSha256}.");
        return true;
    }

    private static void MakeReadOnly(string path) =>
        File.SetAttributes(path, File.GetAttributes(path) | FileAttributes.ReadOnly);
}
