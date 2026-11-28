using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;
using FERS.Core.Pe;

namespace FERS.Core.Analysis;

[JsonConverter(typeof(JsonStringEnumConverter))]
public enum TargetGeneration
{
    Unknown,
    OldGen,
    NextGen
}

/// <summary>A build whose SHA-256 the user has confirmed and registered.</summary>
public sealed class KnownBuild
{
    public string Sha256 { get; set; } = "";
    public string Label { get; set; } = "";
    public TargetGeneration Generation { get; set; }
    public string? Version { get; set; }
    public string? Notes { get; set; }
    public DateTime RegisteredUtc { get; set; } = DateTime.UtcNow;
}

/// <summary>
/// User-maintained catalogue of verified executable hashes (known-builds.json in the workspace).
/// FERS ships with no hard-coded hashes: a hash is only trusted once you register it yourself.
/// </summary>
public sealed class BuildCatalog
{
    private static readonly JsonSerializerOptions JsonOptions = new() { WriteIndented = true };

    public List<KnownBuild> Builds { get; set; } = new();

    public KnownBuild? Find(string sha256) =>
        Builds.FirstOrDefault(b => b.Sha256.Equals(sha256, StringComparison.OrdinalIgnoreCase));

    public void Register(KnownBuild build)
    {
        Builds.RemoveAll(b => b.Sha256.Equals(build.Sha256, StringComparison.OrdinalIgnoreCase));
        build.Sha256 = build.Sha256.ToUpperInvariant();
        Builds.Add(build);
    }

    public static BuildCatalog Load(string path)
    {
        if (!File.Exists(path)) return new BuildCatalog();
        return JsonSerializer.Deserialize<BuildCatalog>(File.ReadAllText(path), JsonOptions) ?? new BuildCatalog();
    }

    public void Save(string path)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))!);
        File.WriteAllText(path, JsonSerializer.Serialize(this, JsonOptions));
    }
}

public sealed record TargetIdentity(
    TargetGeneration Generation,
    string Label,
    bool HashVerified,
    IReadOnlyList<string> Evidence);

public static class TargetIdentifier
{
    /// <summary>The Old Gen build FERS treats as its primary target.</summary>
    public static readonly Version OldGenVersion = new(1, 10, 163);

    /// <summary>The first Next Gen update (April 2024) was 1.10.980; anything at or above it is Next Gen.</summary>
    public static readonly Version FirstNextGenVersion = new(1, 10, 980);

    public static string ComputeSha256(string path)
    {
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20);
        return Convert.ToHexString(SHA256.HashData(stream));
    }

    public static TargetIdentity Identify(string fileName, string sha256, PeImage? pe, BuildCatalog catalog)
    {
        var evidence = new List<string>();

        var known = catalog.Find(sha256);
        if (known is not null)
        {
            evidence.Add($"SHA-256 matches registered build \"{known.Label}\".");
            return new TargetIdentity(known.Generation, known.Label, true, evidence);
        }
        evidence.Add("SHA-256 is not in the known-builds catalogue (register it once you have confirmed the build).");

        if (pe is null)
        {
            evidence.Add("File could not be parsed as a PE executable.");
            return new TargetIdentity(TargetGeneration.Unknown, "Unrecognised file", false, evidence);
        }

        evidence.Add($"PE {pe.MachineName}, image base 0x{pe.ImageBase:X}, linker timestamp {pe.TimestampUtc:yyyy-MM-dd HH:mm:ss} UTC.");
        if (pe.HasSteamStubSection)
            evidence.Add("A .bind section is present (SteamStub DRM wrapper). Code may be encrypted on disk; static analysis of this file may be unreliable.");

        var isFallout4Name = fileName.Equals("Fallout4.exe", StringComparison.OrdinalIgnoreCase);
        var version = pe.FileVersion;
        if (version is null)
        {
            evidence.Add("No version resource found.");
            return new TargetIdentity(TargetGeneration.Unknown,
                isFallout4Name ? "Fallout 4 · build unverified" : "Unknown executable", false, evidence);
        }

        evidence.Add($"Version resource reports file version {version}.");
        var mmb = new Version(version.Major, version.Minor, Math.Max(version.Build, 0));

        if (!isFallout4Name)
            return new TargetIdentity(TargetGeneration.Unknown, $"Unknown executable {version}", false, evidence);

        if (mmb == OldGenVersion)
            return new TargetIdentity(TargetGeneration.OldGen, $"Fallout 4 Old Gen {version} (version resource only)", false, evidence);

        if (mmb >= FirstNextGenVersion)
            return new TargetIdentity(TargetGeneration.NextGen, $"Fallout 4 Next Gen {version} (version resource only)", false, evidence);

        return new TargetIdentity(TargetGeneration.Unknown, $"Fallout 4 {version} (unsupported build)", false, evidence);
    }
}
