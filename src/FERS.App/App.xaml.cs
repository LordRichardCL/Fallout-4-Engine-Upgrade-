using System.Windows;
using System.Windows.Threading;
using System.Xml;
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

/// <summary>State shared between the views.</summary>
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

    /// <summary>Raised after an analysis or re-import finishes; argument is the profile name.</summary>
    public event Action<string>? ProfileImported;

    /// <summary>Raised when another view asks to open a profile in the Function Explorer.</summary>
    public event Action<string>? OpenProfileRequested;

    public void NotifyProfileImported(string profileName) => ProfileImported?.Invoke(profileName);

    public void RequestOpenProfile(string profileName) => OpenProfileRequested?.Invoke(profileName);
}
