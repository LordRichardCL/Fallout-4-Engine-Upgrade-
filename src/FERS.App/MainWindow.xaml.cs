using System.Windows;
using System.Windows.Controls;
using FERS.App.Views;
using FERS.Core.Workspace;

namespace FERS.App;

public partial class MainWindow : Window
{
    private readonly AppState _state = new();
    private AnalysisView? _analysis;
    private FunctionExplorerView? _explorer;
    private AssemblyExplorerView? _assembly;
    private CallGraphView? _callGraph;
    private CrossReferencesView? _xrefs;
    private EngineSystemsView? _systems;
    private AtlasResearchView? _atlas;

    public MainWindow()
    {
        InitializeComponent();

        _state.ProfileImported += name => Dispatcher.Invoke(() => ReloadProfiles(name));
        _state.OpenProfileRequested += name =>
        {
            ReloadProfiles(name);
            NavFunctions.IsChecked = true;
        };
        _state.FunctionRequested += (view, id) =>
        {
            switch (view)
            {
                case FunctionView.Explorer:
                    NavFunctions.IsChecked = true;
                    _ = Explorer.ShowFunctionAsync(id);
                    break;
                case FunctionView.Assembly:
                    NavAssembly.IsChecked = true;
                    _ = Assembly.ShowFunctionAsync(id);
                    break;
                case FunctionView.CallGraph:
                    NavCallGraph.IsChecked = true;
                    _ = CallGraph.ShowFunctionAsync(id);
                    break;
                case FunctionView.HookSites:
                    if (_state.CurrentDatabase?.FindById(id) is { } f)
                    {
                        NavAtlas.IsChecked = true;
                        Atlas.ShowHookSites(f.EntryHex);
                    }
                    break;
                case FunctionView.CrossReferences:
                    NavXrefs.IsChecked = true;
                    _ = Xrefs.ShowFunctionAsync(id);
                    break;
            }
        };
        _state.AssemblyAddressRequested += (id, address) =>
        {
            NavAssembly.IsChecked = true;
            _ = Assembly.ShowFunctionAsync(id, address);
        };
        _state.AddressReferencesRequested += address =>
        {
            NavXrefs.IsChecked = true;
            _ = Xrefs.ShowAddressAsync(address);
        };

        ContentHost.Content = Analysis;
        ReloadProfiles(_state.Settings.LastProfile);
        Closing += (_, e) =>
        {
            var jobs = _state.RunningGhidraJobs;
            if (jobs.Count > 0)
            {
                var answer = MessageBox.Show(
                    $"Ghidra is still running: {string.Join(", ", jobs)}.\n\n" +
                    "Closing FERS stops it. If Ghidra's analysis step had already finished and been saved, the next run only " +
                    "repeats the export; otherwise the analysis starts again from the beginning.\n\nClose FERS and stop Ghidra?",
                    "FERS", MessageBoxButton.YesNo, MessageBoxImage.Warning, MessageBoxResult.No);
                if (answer != MessageBoxResult.Yes) { e.Cancel = true; return; }
                _state.StopAllGhidraRuns();
            }
            _state.Settings.Save();
        };
    }

    private AnalysisView Analysis => _analysis ??= new AnalysisView(_state);
    private FunctionExplorerView Explorer => _explorer ??= new FunctionExplorerView(_state);
    private AssemblyExplorerView Assembly => _assembly ??= new AssemblyExplorerView(_state);
    private CallGraphView CallGraph => _callGraph ??= new CallGraphView(_state);
    private CrossReferencesView Xrefs => _xrefs ??= new CrossReferencesView(_state);
    private EngineSystemsView Systems => _systems ??= new EngineSystemsView(_state);
    private AtlasResearchView Atlas => _atlas ??= new AtlasResearchView(_state);

    private void ReloadProfiles(string? select)
    {
        var profiles = _state.Workspace.ListProfiles().Where(p => File.Exists(p.DatabasePath)).ToList();
        ProfileCombo.ItemsSource = profiles;
        var target = profiles.FirstOrDefault(p => p.Name == select)
                     ?? profiles.FirstOrDefault(p => p.Name == _state.CurrentProfile?.Name)
                     ?? profiles.FirstOrDefault();
        ProfileCombo.SelectedItem = target;
        if (target is null) _state.SelectProfile(null);
    }

    private void ReloadProfiles_Click(object sender, RoutedEventArgs e) => ReloadProfiles(_state.CurrentProfile?.Name);

    private void ProfileCombo_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (ProfileCombo.SelectedItem is AnalysisProfile profile) _state.SelectProfile(profile);
    }

    private void Nav_Checked(object sender, RoutedEventArgs e)
    {
        if (ContentHost is null || sender is not RadioButton { Tag: string tag }) return;
        switch (tag)
        {
            case "analysis":
                ContentHost.Content = Analysis;
                break;
            case "functions":
                ContentHost.Content = Explorer;
                break;
            case "decompiler":
                ContentHost.Content = Explorer;
                Explorer.ShowPseudocodeTab();
                break;
            case "assembly":
                ContentHost.Content = Assembly;
                break;
            case "callgraph":
                ContentHost.Content = CallGraph;
                break;
            case "xrefs":
                ContentHost.Content = Xrefs;
                break;
            case "systems":
                ContentHost.Content = Systems;
                break;
            case "atlas":
                ContentHost.Content = Atlas;
                break;
        }
    }
}
