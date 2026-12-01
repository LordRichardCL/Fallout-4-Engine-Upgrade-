using System.Text.Json;

namespace FERS.App;

/// <summary>Per-user settings stored in %APPDATA%\FERS\settings.json.</summary>
public sealed class AppSettings
{
    private static readonly JsonSerializerOptions JsonOptions = new() { WriteIndented = true };

    public string? GhidraLauncher { get; set; }
    public string? WorkspaceRoot { get; set; }
    public bool Decompile { get; set; } = true;
    public int DecompileTimeoutSeconds { get; set; } = 60;
    public int RedecompileTimeoutSeconds { get; set; } = 300;
    public bool WritePerFunctionFiles { get; set; }
    /// <summary>Ghidra Java heap in GB; 0 = auto (60% of RAM, 4–32 GB).</summary>
    public int GhidraMaxMemoryGigabytes { get; set; }
    /// <summary>Reuse a saved Ghidra analysis of the same executable and only repeat the export.</summary>
    public bool ReuseSavedAnalysis { get; set; } = true;
    /// <summary>Lighter Ghidra analysis (see FERS.Core.Ghidra.GhidraCommands.LeanAnalysisOptions). Off = full analysis.</summary>
    public bool LeanAnalysis { get; set; }
    /// <summary>Minutes between "Ghidra still running" log lines.</summary>
    public int HeartbeatMinutes { get; set; } = 5;
    public string? LastProfile { get; set; }

    public static string SettingsPath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "FERS", "settings.json");

    public static string DefaultWorkspace => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "FERS_Workspace");

    public static AppSettings Load()
    {
        try
        {
            if (File.Exists(SettingsPath))
                return JsonSerializer.Deserialize<AppSettings>(File.ReadAllText(SettingsPath), JsonOptions) ?? new AppSettings();
        }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException)
        {
            // Fall back to defaults; a corrupt settings file must not prevent the app from starting.
        }
        return new AppSettings();
    }

    public void Save()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(SettingsPath)!);
            File.WriteAllText(SettingsPath, JsonSerializer.Serialize(this, JsonOptions));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
        }
    }
}
