using System.Windows;
using System.Windows.Threading;
using System.Xml;
using FERS.Core.Data;
using FERS.Core.Ghidra;
using FERS.Core.Workspace;
using ICSharpCode.AvalonEdit.Highlighting;
using ICSharpCode.AvalonEdit.Highlighting.Xshd;

namespace FERS.App;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        DispatcherUnhandledException += OnUnhandledException;
        RegisterHighlighting();
        ListExport.Register();
        base.OnStartup(e);
    }

    private static void RegisterHighlighting()
    {
        using var stream = typeof(App).Assembly.GetManifestResourceStream("FERS.App.Highlighting.Assembly.xshd");
        if (stream is null) return;
        using var reader = XmlReader.Create(stream);
        var definition = HighlightingLoader.Load(reader, HighlightingManager.Instance);
        HighlightingManager.Instance.RegisterHighlighting("FERS-Asm", new[] { ".fersasm" }, definition);
    }

    private static void OnUnhandledException(object sender, DispatcherUnhandledExceptionEventArgs e)
    {
        MessageBox.Show(e.Exception.Message + "\n\n" + e.Exception.GetType().Name, "FERS – unexpected error",
            MessageBoxButton.OK, MessageBoxImage.Error);
        e.Handled = true;
    }
}

public enum FunctionView
{
    Explorer,
    Assembly,
    CallGraph,
    CrossReferences,
    HookSites
}

/// <summary>State shared between the views: settings, the selected profile and cross-view navigation.</summary>
public sealed class AppState
{
    public AppState()
    {
        Settings = AppSettings.Load();
        if (string.IsNullOrWhiteSpace(Settings.WorkspaceRoot)) Settings.WorkspaceRoot = AppSettings.DefaultWorkspace;
    }

    public AppSettings Settings { get; }

    public FersWorkspace Workspace => new(Settings.WorkspaceRoot ?? AppSettings.DefaultWorkspace);

    /// <summary>GhidraScripts beside the app, or found by walking up from it in development builds.</summary>
    public string? ScriptDirectory => ScriptLocator.Find(AppContext.BaseDirectory);

    /// <summary>The profile all research views work on (selected in the sidebar).</summary>
    public AnalysisProfile? CurrentProfile { get; private set; }

    public FersDatabase? CurrentDatabase { get; private set; }

    /// <summary>Raised after the current profile changes (also when it is cleared).</summary>
    public event Action? ProfileChanged;

    /// <summary>Raised after an analysis or re-import finishes; argument is the profile name.</summary>
    public event Action<string>? ProfileImported;

    /// <summary>Raised when a view asks to show a function in another (or the same) view.</summary>
    public event Action<FunctionView, long>? FunctionRequested;

    /// <summary>Raised when the analysis page asks to open a profile in the Function Explorer.</summary>
    public event Action<string>? OpenProfileRequested;

    public void SelectProfile(AnalysisProfile? profile)
    {
        if (profile?.Name == CurrentProfile?.Name && profile?.LastImportedUtc == CurrentProfile?.LastImportedUtc) return;
        CurrentProfile = profile;
        CurrentDatabase = profile is not null && File.Exists(profile.DatabasePath) ? new FersDatabase(profile.DatabasePath) : null;
        if (profile is not null) Settings.LastProfile = profile.Name;
        ProfileChanged?.Invoke();
    }

    public void NotifyProfileImported(string profileName) => ProfileImported?.Invoke(profileName);

    public void RequestOpenProfile(string profileName) => OpenProfileRequested?.Invoke(profileName);

    public void RequestFunction(FunctionView view, long functionId) => FunctionRequested?.Invoke(view, functionId);

    /// <summary>Raised when a view asks to list the references to an address (string, global, function).</summary>
    public event Action<long>? AddressReferencesRequested;

    public void RequestAddressReferences(long address) => AddressReferencesRequested?.Invoke(address);

    /// <summary>Raised when a view asks to open a function in the Assembly Explorer at a specific instruction.</summary>
    public event Action<long, long>? AssemblyAddressRequested;

    public void RequestAssemblyAt(long functionId, long address) => AssemblyAddressRequested?.Invoke(functionId, address);

    /// <summary>Raised after notes or rules change so classification-based views can refresh.</summary>
    public event Action? ClassificationChanged;

    public void NotifyClassificationChanged() => ClassificationChanged?.Invoke();

    // ------------------------------------------------------------------ running Ghidra processes

    private readonly List<(string Description, CancellationTokenSource Cts)> _ghidraRuns = new();

    /// <summary>Registers a running Ghidra job so closing FERS can warn about it and stop it.</summary>
    public IDisposable TrackGhidraRun(string description, CancellationTokenSource cts)
    {
        var entry = (description, cts);
        _ghidraRuns.Add(entry);
        return new Release(() => _ghidraRuns.Remove(entry));
    }

    public IReadOnlyList<string> RunningGhidraJobs => _ghidraRuns.Select(r => r.Description).ToList();

    /// <summary>Stops every running Ghidra process (the cancellation kills the process tree immediately).</summary>
    public void StopAllGhidraRuns()
    {
        foreach (var (_, cts) in _ghidraRuns.ToList())
            try { cts.Cancel(); } catch (ObjectDisposedException) { }
    }

    private sealed class Release : IDisposable
    {
        private Action? _action;
        public Release(Action action) => _action = action;
        public void Dispose() { _action?.Invoke(); _action = null; }
    }
}
