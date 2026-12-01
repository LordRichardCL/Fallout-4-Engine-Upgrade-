using System.Collections.Concurrent;
using System.Diagnostics;
using System.Globalization;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;
using FERS.Core.Analysis;
using FERS.Core.Data;
using FERS.Core.Ghidra;
using FERS.Core.Workspace;
using Microsoft.Win32;

namespace FERS.App.Views;

public partial class AnalysisView : UserControl
{
    private const int MaxVisibleLogLines = 3000;

    private readonly AppState _state;
    private readonly ConcurrentQueue<string> _pendingLog = new();
    private readonly StringBuilder _fullLog = new();
    private readonly List<string> _visibleLog = new();
    private readonly DispatcherTimer _logTimer;
    private InspectedTarget? _target;
    private AnalysisProfile? _lastProfile;
    private CancellationTokenSource? _cts;

    public AnalysisView(AppState state)
    {
        _state = state;
        InitializeComponent();

        _logTimer = new DispatcherTimer(TimeSpan.FromMilliseconds(200), DispatcherPriority.Background, (_, _) => FlushLog(), Dispatcher);
        _logTimer.Start();

        var s = _state.Settings;
        WorkspaceBox.Text = s.WorkspaceRoot;
        if (!string.IsNullOrEmpty(s.GhidraLauncher)) GhidraPathBox.Text = s.GhidraLauncher;
        DecompileCheck.IsChecked = s.Decompile;
        TimeoutBox.Text = s.DecompileTimeoutSeconds.ToString(CultureInfo.InvariantCulture);
        MemoryBox.Text = s.GhidraMaxMemoryGigabytes.ToString(CultureInfo.InvariantCulture);
        ReuseCheck.IsChecked = s.ReuseSavedAnalysis;
        LeanCheck.IsChecked = s.LeanAnalysis;
        FilesCheck.IsChecked = s.WritePerFunctionFiles;

        Log("FERS Phase 2 initialised.");
        Log(_state.ScriptDirectory is { } dir
            ? $"Ghidra scripts: {dir}"
            : "WARNING: GhidraScripts folder not found beside the application.");
        Log("Select Fallout4.exe and Ghidra's analyzeHeadless.bat to begin.");
    }

    // ------------------------------------------------------------------ inputs

    private async void BrowseExe_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFileDialog
        {
            Title = "Select Fallout 4 executable",
            Filter = "Fallout 4 executable (Fallout4.exe)|Fallout4.exe|Executable files (*.exe)|*.exe"
        };
        if (dialog.ShowDialog() != true) return;

        ExePathBox.Text = dialog.FileName;
        StatusText.Text = "Identifying…";
        try
        {
            var pipeline = new AnalysisPipeline(_state.Workspace);
            var path = dialog.FileName;
            _target = await Task.Run(() => pipeline.Inspect(path));
            ShowTarget(_target);
            StatusText.Text = "Ready";
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            _target = null;
            StatusText.Text = "Error";
            Log("ERROR: " + ex.Message);
        }
    }

    private void ShowTarget(InspectedTarget target)
    {
        Log($"Selected target: {target.Path}");
        Log($"SHA-256: {target.Sha256}");
        HashText.Text = target.Sha256;
        ProfileText.Text = target.Identity.Label;
        VerifiedText.Text = target.Identity.HashVerified
            ? "Hash verified against your known-builds catalogue."
            : "Hash not verified. Identification is based on file metadata only.";
        VerifiedText.Foreground = (System.Windows.Media.Brush)FindResource(target.Identity.HashVerified ? "AccentBrush" : "WarningBrush");
        RegisterButton.IsEnabled = !target.Identity.HashVerified && target.Pe is not null;

        if (target.Pe is { } pe)
        {
            PeText.Text = $"{pe.MachineName} · base 0x{pe.ImageBase:X} · entry +0x{pe.EntryPointRva:X}\n" +
                          $"version {pe.FileVersion?.ToString() ?? "n/a"} · {pe.Sections.Count} sections\n" +
                          string.Join(" ", pe.Sections.Select(s => $"{s.Name}[{s.Flags}]"));
        }
        else
        {
            PeText.Text = target.PeError ?? "Not a PE file";
        }

        EvidenceList.ItemsSource = target.Identity.Evidence;
        foreach (var line in target.Identity.Evidence) Log("  " + line);
        if (target.Pe?.HasSteamStubSection == true)
            Log("WARNING: SteamStub (.bind) detected. Ghidra will analyse whatever is on disk; encrypted code produces meaningless results.");

        var existing = _state.Workspace.LoadProfile(FersWorkspace.ProfileNameFor(target.Path, target.Sha256));
        _lastProfile = existing;
        OpenExplorerButton.IsEnabled = existing?.LastImportedUtc is not null;
        if (existing?.LastImportedUtc is { } imported)
            Log($"This build already has a database (imported {imported.ToLocalTime():g}).");
    }

    private void BrowseGhidra_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFileDialog
        {
            Title = "Select Ghidra analyzeHeadless.bat",
            Filter = "Ghidra headless launcher (analyzeHeadless.bat)|analyzeHeadless.bat|Batch files (*.bat)|*.bat|All files|*.*"
        };
        if (dialog.ShowDialog() != true) return;
        _state.Settings.GhidraLauncher = dialog.FileName;
        _state.Settings.Save();
        GhidraPathBox.Text = dialog.FileName;
        Log($"Ghidra launcher: {dialog.FileName}");
    }

    private void BrowseWorkspace_Click(object sender, RoutedEventArgs e)
    {
        using var dialog = new System.Windows.Forms.FolderBrowserDialog
        {
            Description = "Choose the FERS workspace directory",
            UseDescriptionForTitle = true,
            SelectedPath = WorkspaceBox.Text
        };
        if (dialog.ShowDialog() != System.Windows.Forms.DialogResult.OK) return;
        WorkspaceBox.Text = dialog.SelectedPath;
        ApplyWorkspace();
    }

    private void WorkspaceBox_LostFocus(object sender, RoutedEventArgs e) => ApplyWorkspace();

    private void ApplyWorkspace()
    {
        var path = WorkspaceBox.Text.Trim();
        if (string.IsNullOrEmpty(path) || path == _state.Settings.WorkspaceRoot) return;
        _state.Settings.WorkspaceRoot = path;
        _state.Settings.Save();
        Log($"Workspace: {path}");
    }

    private bool TryReadOptions(out ExportOptions options)
    {
        options = new ExportOptions
        {
            Decompile = DecompileCheck.IsChecked == true,
            WritePerFunctionFiles = FilesCheck.IsChecked == true
        };
        if (!int.TryParse(TimeoutBox.Text, NumberStyles.Integer, CultureInfo.InvariantCulture, out var timeout) || timeout < 1 || timeout > 3600)
        {
            MessageBox.Show("Decompiler timeout must be between 1 and 3600 seconds.", "FERS", MessageBoxButton.OK, MessageBoxImage.Warning);
            return false;
        }
        options.DecompileTimeoutSeconds = timeout;
        if (!int.TryParse(MemoryBox.Text, NumberStyles.Integer, CultureInfo.InvariantCulture, out var memory) || memory < 0 || memory > 1024)
        {
            MessageBox.Show("Java memory must be a whole number of GB (0 = auto).", "FERS", MessageBoxButton.OK, MessageBoxImage.Warning);
            return false;
        }
        options.MaxMemoryGigabytes = memory;
        options.ReuseSavedAnalysis = ReuseCheck.IsChecked == true;
        options.AnalysisMode = LeanCheck.IsChecked == true ? AnalysisMode.Lean : AnalysisMode.Full;
        options.Heartbeat = TimeSpan.FromMinutes(Math.Clamp(_state.Settings.HeartbeatMinutes, 1, 120));

        var s = _state.Settings;
        s.Decompile = options.Decompile;
        s.DecompileTimeoutSeconds = timeout;
        s.WritePerFunctionFiles = options.WritePerFunctionFiles;
        s.GhidraMaxMemoryGigabytes = memory;
        s.ReuseSavedAnalysis = options.ReuseSavedAnalysis;
        s.LeanAnalysis = options.AnalysisMode == AnalysisMode.Lean;
        s.Save();
        return true;
    }

    // ------------------------------------------------------------------ actions

    private async void Analyze_Click(object sender, RoutedEventArgs e)
    {
        ApplyWorkspace();
        if (_target is null || !File.Exists(_target.Path))
        {
            MessageBox.Show("Select a valid Fallout4.exe first.", "FERS", MessageBoxButton.OK, MessageBoxImage.Warning);
            return;
        }
        var launcher = _state.Settings.GhidraLauncher;
        if (string.IsNullOrWhiteSpace(launcher) || !File.Exists(launcher))
        {
            MessageBox.Show("Select Ghidra's support\\analyzeHeadless.bat first.", "FERS", MessageBoxButton.OK, MessageBoxImage.Warning);
            return;
        }
        var scripts = _state.ScriptDirectory;
        if (scripts is null)
        {
            MessageBox.Show("The GhidraScripts folder was not found. Keep it beside FERS.exe.", "FERS", MessageBoxButton.OK, MessageBoxImage.Error);
            return;
        }
        if (!TryReadOptions(out var options)) return;

        if (_target.Pe?.HasSteamStubSection == true &&
            MessageBox.Show("This executable contains a SteamStub (.bind) section. Its code may be encrypted on disk, " +
                            "in which case Ghidra's results will be meaningless.\n\nContinue anyway?",
                "FERS", MessageBoxButton.YesNo, MessageBoxImage.Warning) != MessageBoxResult.Yes)
            return;

        SetBusy(true, "Analysing…");
        _cts = new CancellationTokenSource();
        using var tracked = _state.TrackGhidraRun("analysis of " + Path.GetFileName(_target.Path), _cts);
        var reportDir = "";
        try
        {
            var pipeline = new AnalysisPipeline(_state.Workspace);
            var progress = new Progress<ImportProgress>(ShowImportProgress);
            BusyBar.IsIndeterminate = true;
            var result = await pipeline.RunAsync(_target, launcher, scripts, options, Log, progress, _cts.Token);
            _lastProfile = result.Profile;
            reportDir = result.Profile.ReportDir;

            if (result.Import is not null)
            {
                StatusText.Text = result.Problem is null ? "Complete" : "Complete (warnings)";
                OpenExplorerButton.IsEnabled = true;
                _state.NotifyProfileImported(result.Profile.Name);
                if (result.Problem is not null) Log("WARNING: " + result.Problem);
            }
            else
            {
                StatusText.Text = "Needs attention";
                Log(result.Problem ?? "Export failed.");
                MessageBox.Show(result.Problem, "FERS", MessageBoxButton.OK, MessageBoxImage.Warning);
            }
        }
        catch (OperationCanceledException)
        {
            StatusText.Text = "Cancelled";
            Log("Analysis cancelled; the Ghidra process was stopped.");
        }
        catch (Exception ex)
        {
            StatusText.Text = "Error";
            Log("ERROR: " + ex);
            MessageBox.Show(ex.Message, "FERS error", MessageBoxButton.OK, MessageBoxImage.Error);
        }
        finally
        {
            SetBusy(false, null);
            SaveLog(reportDir);
        }
    }

    private async void Reimport_Click(object sender, RoutedEventArgs e)
    {
        ApplyWorkspace();
        if (_target is null)
        {
            MessageBox.Show("Select the executable whose report you want to re-import.", "FERS", MessageBoxButton.OK, MessageBoxImage.Information);
            return;
        }
        var workspace = _state.Workspace;
        var profile = workspace.LoadProfile(FersWorkspace.ProfileNameFor(_target.Path, _target.Sha256));
        if (profile is null || !ExportImporter.IsCompleteExport(profile.ReportDir))
        {
            MessageBox.Show("No completed export exists for this executable in the current workspace. Run the analysis first.",
                "FERS", MessageBoxButton.OK, MessageBoxImage.Information);
            return;
        }

        SetBusy(true, "Importing…");
        _cts = new CancellationTokenSource();
        try
        {
            var pipeline = new AnalysisPipeline(workspace);
            var progress = new Progress<ImportProgress>(ShowImportProgress);
            var token = _cts.Token;
            var result = await Task.Run(() => pipeline.ImportReport(profile, progress, token), token);
            Log($"Re-imported {result.Functions:N0} functions in {result.Duration.TotalSeconds:N1}s; {result.PreservedAnnotations:N0} annotations matched.");
            StatusText.Text = "Complete";
            _lastProfile = profile;
            OpenExplorerButton.IsEnabled = true;
            _state.NotifyProfileImported(profile.Name);
        }
        catch (OperationCanceledException)
        {
            StatusText.Text = "Cancelled";
            Log("Import cancelled; the previous database is unchanged.");
        }
        catch (Exception ex)
        {
            StatusText.Text = "Error";
            Log("ERROR: " + ex.Message);
            MessageBox.Show(ex.Message, "FERS error", MessageBoxButton.OK, MessageBoxImage.Error);
        }
        finally
        {
            SetBusy(false, null);
        }
    }

    private void Register_Click(object sender, RoutedEventArgs e)
    {
        if (_target is null) return;
        var generation = _target.Identity.Generation;
        var label = _target.Identity.Label.Replace(" (version resource only)", "");
        var answer = MessageBox.Show(
            $"Register this SHA-256 as a verified build?\n\n{label}\nGeneration: {generation}\n{_target.Sha256}\n\n" +
            "Only do this once you have confirmed the build yourself (for example from the game's version string or your Steam depot). " +
            "Registered hashes are stored in known-builds.json in the workspace.",
            "FERS – register build", MessageBoxButton.YesNo, MessageBoxImage.Question);
        if (answer != MessageBoxResult.Yes) return;

        var workspace = _state.Workspace;
        workspace.EnsureCreated();
        var catalog = BuildCatalog.Load(workspace.BuildCatalogPath);
        catalog.Register(new KnownBuild
        {
            Sha256 = _target.Sha256,
            Label = label,
            Generation = generation,
            Version = _target.Pe?.FileVersion?.ToString(),
            Notes = $"Registered from {_target.Path}"
        });
        catalog.Save(workspace.BuildCatalogPath);
        Log($"Registered {_target.Sha256} as \"{label}\".");

        _target = new AnalysisPipeline(workspace).Inspect(_target.Path);
        ShowTarget(_target);
    }

    private void Cancel_Click(object sender, RoutedEventArgs e)
    {
        _cts?.Cancel();
        CancelButton.IsEnabled = false;
        Log("Cancelling…");
    }

    private void OpenExplorer_Click(object sender, RoutedEventArgs e)
    {
        if (_lastProfile is not null) _state.RequestOpenProfile(_lastProfile.Name);
    }

    private void OpenWorkspace_Click(object sender, RoutedEventArgs e)
    {
        ApplyWorkspace();
        var path = _state.Workspace.Root;
        Directory.CreateDirectory(path);
        Process.Start(new ProcessStartInfo { FileName = path, UseShellExecute = true });
    }

    // ------------------------------------------------------------------ helpers

    private void ShowImportProgress(ImportProgress p)
    {
        BusyBar.IsIndeterminate = p.Total <= 0;
        BusyBar.Maximum = Math.Max(1, p.Total);
        BusyBar.Value = Math.Min(p.Processed, BusyBar.Maximum);
        ProgressText.Text = p.Total > 0 ? $"{p.Stage}: {p.Processed:N0} / {p.Total:N0}" : $"{p.Stage}: {p.Processed:N0}";
    }

    private void SetBusy(bool busy, string? status)
    {
        AnalyzeButton.IsEnabled = !busy;
        ReimportButton.IsEnabled = !busy;
        CancelButton.IsEnabled = busy;
        BusyBar.Visibility = busy ? Visibility.Visible : Visibility.Collapsed;
        BusyBar.IsIndeterminate = busy;
        if (!busy) ProgressText.Text = "";
        if (status is not null) StatusText.Text = status;
    }

    /// <summary>Thread-safe: queues a line, flushed to the UI in batches.</summary>
    private void Log(string line) => _pendingLog.Enqueue($"[{DateTime.Now:HH:mm:ss}] {line}");

    private void FlushLog()
    {
        if (_pendingLog.IsEmpty) return;
        while (_pendingLog.TryDequeue(out var line))
        {
            _fullLog.AppendLine(line);
            _visibleLog.Add(line);
        }
        if (_visibleLog.Count > MaxVisibleLogLines)
            _visibleLog.RemoveRange(0, _visibleLog.Count - MaxVisibleLogLines);
        LogBox.Text = string.Join(Environment.NewLine, _visibleLog);
        LogBox.ScrollToEnd();
    }

    private void SaveLog(string reportDir)
    {
        FlushLog();
        if (string.IsNullOrEmpty(reportDir)) return;
        try
        {
            Directory.CreateDirectory(reportDir);
            File.WriteAllText(Path.Combine(reportDir, "analysis.log"), _fullLog.ToString(), Encoding.UTF8);
        }
        catch (IOException ex)
        {
            Log("Could not save analysis.log: " + ex.Message);
        }
    }
}
