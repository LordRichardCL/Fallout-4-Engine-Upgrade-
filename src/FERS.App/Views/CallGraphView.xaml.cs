using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using FERS.App.Controls;
using FERS.Core.Data;
using FERS.Core.Graphs;
using Microsoft.Win32;

namespace FERS.App.Views;

public partial class CallGraphView : UserControl
{
    private const int NameLimit = 42;

    private readonly AppState _state;
    private CallGraph? _graph;
    private long? _rootId;
    private long? _selectedId;
    private int _buildVersion;

    public CallGraphView(AppState state)
    {
        _state = state;
        InitializeComponent();
        Graph.NodeClicked += id => ShowSelection(id);
        Graph.NodeDoubleClicked += id => _ = BuildNeighbourhoodAsync(id);
        Graph.ZoomChanged += z => ZoomText.Text = $"{z * 100:0}%";
        _state.ProfileChanged += () => Dispatcher.Invoke(OnProfileChanged);
        OnProfileChanged();
    }

    private FersDatabase? Db => _state.CurrentDatabase;

    public Task ShowFunctionAsync(long functionId) => BuildNeighbourhoodAsync(functionId);

    private void OnProfileChanged()
    {
        _graph = null;
        _rootId = null;
        Graph.Clear();
        ShowSelection(null);
        PathList.ItemsSource = null;
        NoPathsText.Visibility = Visibility.Visible;
        ProfileText.Text = _state.CurrentProfile?.Label ?? "";
        EmptyText.Visibility = Visibility.Visible;
        EmptyText.Text = Db is null
            ? "No analysed profile selected."
            : "Choose a root function, or use the ⬡ Call graph button in the Function Explorer.";
    }

    // ------------------------------------------------------------------ building

    private async Task<FunctionSummary?> ResolveAsync(string text)
    {
        var db = Db;
        if (db is null || string.IsNullOrWhiteSpace(text)) return null;
        return await Task.Run(() => FunctionResolver.Resolve(db, text, FunctionResolver.ImageBase(db)));
    }

    private static int ReadInt(TextBox box, int min, int max, int fallback)
    {
        var value = int.TryParse(box.Text, NumberStyles.Integer, CultureInfo.InvariantCulture, out var v) ? Math.Clamp(v, min, max) : fallback;
        box.Text = value.ToString(CultureInfo.InvariantCulture);
        return value;
    }

    private async void Show_Click(object sender, RoutedEventArgs e)
    {
        var root = await ResolveAsync(RootBox.Text);
        if (root is null) { StatusBar.Text = $"\"{RootBox.Text}\" is not a function in this profile."; return; }
        await BuildNeighbourhoodAsync(root.Id);
    }

    private void RootBox_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter) Show_Click(sender, e);
    }

    private async Task BuildNeighbourhoodAsync(long rootId)
    {
        var db = Db;
        if (db is null) return;
        var version = ++_buildVersion;
        var options = new CallGraphOptions
        {
            CallerDepth = ReadInt(CallerDepthBox, 0, 6, 1),
            CalleeDepth = ReadInt(CalleeDepthBox, 0, 6, 2),
            MaxNodes = ReadInt(MaxNodesBox, 10, 600, 120)
        };
        StatusBar.Text = "Building call graph…";
        try
        {
            var graph = await Task.Run(() => CallGraphBuilder.Neighborhood(db, rootId, options));
            if (version != _buildVersion) return;
            _rootId = rootId;
            RootBox.Text = graph.Nodes.FirstOrDefault(n => n.IsRoot)?.Name ?? RootBox.Text;
            PathList.ItemsSource = null;
            NoPathsText.Visibility = Visibility.Visible;
            await ShowAsync(graph, highlightPaths: false);
            StatusBar.Text = $"{graph.Nodes.Count} functions, {graph.Edges.Count} call relationships" +
                             (graph.Truncated ? $" · stopped at {options.MaxNodes} nodes (raise Max nodes or reduce depth)" : "") +
                             " · edges are resolved direct calls only.";
        }
        catch (Exception ex)
        {
            StatusBar.Text = "Could not build the call graph: " + ex.Message;
        }
    }

    private void PathTargetBox_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter) FindPaths_Click(sender, e);
    }

    private async void FindPaths_Click(object sender, RoutedEventArgs e)
    {
        var db = Db;
        if (db is null) return;
        var from = await ResolveAsync(RootBox.Text);
        var to = await ResolveAsync(PathTargetBox.Text);
        if (from is null || to is null)
        {
            StatusBar.Text = from is null ? "Set a valid root first." : $"\"{PathTargetBox.Text}\" is not a function in this profile.";
            return;
        }

        const int maxDepth = 10;
        StatusBar.Text = $"Searching call paths from {from.DisplayName} to {to.DisplayName}…";
        var version = ++_buildVersion;
        var paths = await Task.Run(() => CallGraphBuilder.FindPaths(db, from.Id, to.Id, maxDepth));
        if (version != _buildVersion) return;
        if (paths.Count == 0)
        {
            StatusBar.Text = $"No call path from {from.DisplayName} to {to.DisplayName} within {maxDepth} calls along resolved direct calls. " +
                             "Paths through indirect calls (virtual dispatch, callbacks) cannot be traced statically here.";
            return;
        }

        var graph = await Task.Run(() => CallGraphBuilder.FromPaths(db, from.Id, paths));
        _rootId = from.Id;
        await ShowAsync(graph, highlightPaths: true);
        var names = graph.Nodes.ToDictionary(n => n.Id, n => n.Name);
        PathList.ItemsSource = paths.Select((p, i) => $"{i + 1}. " + string.Join(" → ", p.Select(id => names.GetValueOrDefault(id, "?")))).ToList();
        NoPathsText.Visibility = Visibility.Collapsed;
        StatusBar.Text = $"{paths.Count} shortest path(s) of {paths[0].Count - 1} call(s)" + (paths.Count >= 25 ? " (first 25 shown)" : "") + ".";
    }

    // ------------------------------------------------------------------ rendering

    private async Task ShowAsync(CallGraph graph, bool highlightPaths)
    {
        _graph = graph;
        EmptyText.Visibility = Visibility.Collapsed;
        var accent = (Brush)FindResource("AccentBrush");
        var warning = (Brush)FindResource("WarningBrush");
        var border = (Brush)FindResource("BorderBrush");
        var muted = (Brush)FindResource("MutedBrush");
        var panel = (Brush)FindResource("PanelAltBrush");
        var edgeBrush = new SolidColorBrush(Color.FromRgb(0x6E, 0x7C, 0x8C));
        var codeFont = (FontFamily)FindResource("CodeFont");

        var nodes = graph.Nodes.Select(n =>
        {
            var stack = new StackPanel();
            var name = n.Name.Length > NameLimit ? n.Name[..(NameLimit - 1)] + "…" : n.Name;
            stack.Children.Add(new TextBlock
            {
                Text = (n.IsAnnotated ? "✎ " : "") + name,
                FontWeight = n.IsRoot ? FontWeights.Bold : FontWeights.SemiBold,
                FontFamily = codeFont,
                FontSize = 12
            });
            stack.Children.Add(new TextBlock { Text = n.EntryHex + (n.IsThunk ? "  · thunk" : ""), Foreground = muted, FontFamily = codeFont, FontSize = 10 });
            var flags = new List<string>();
            if (n.HasMoreCallers) flags.Add("▲ more callers");
            if (n.HasMoreCallees) flags.Add("▼ more callees");
            if (n.UnresolvedCalls > 0) flags.Add($"+{n.UnresolvedCalls} indirect");
            if (flags.Count > 0)
                stack.Children.Add(new TextBlock { Text = string.Join("   ", flags), Foreground = warning, FontSize = 10, Margin = new Thickness(0, 2, 0, 0) });
            return new GraphNodeVisual(n.Id, stack, n.Depth,
                n.IsRoot ? accent : n.IsAnnotated ? warning : border,
                n.IsRoot ? 2 : 1, panel, $"{n.Name}\n{n.EntryHex}\nDouble-click to make this the root");
        }).ToList();

        var edges = graph.Edges.Select(e => new GraphEdgeVisual(e.From, e.To,
            highlightPaths ? accent : edgeBrush, highlightPaths ? 1.8 : 1.3,
            e.CallSites == 1 ? "1 call site" : $"{e.CallSites} call sites")).ToList();

        await Graph.RenderAsync(nodes, edges, graph.RootId);
        Graph.FitToView();
        Graph.Select(graph.RootId, scrollIntoView: Graph.Zoom >= 0.99);
        ShowSelection(graph.RootId);
    }

    private void ShowSelection(long? id)
    {
        _selectedId = id;
        var node = id is { } v ? _graph?.Nodes.FirstOrDefault(n => n.Id == v) : null;
        MakeRootButton.IsEnabled = OpenExplorerButton.IsEnabled = OpenAssemblyButton.IsEnabled = node is not null;
        if (node is null)
        {
            SelName.Text = "—";
            SelDetails.Text = "";
            return;
        }
        var position = node.Depth switch
        {
            0 => "root",
            < 0 => $"caller, {-node.Depth} level(s) up",
            _ => $"callee, {node.Depth} level(s) down"
        };
        var incoming = _graph!.Edges.Where(e => e.To == node.Id).Sum(e => e.CallSites);
        var outgoing = _graph.Edges.Where(e => e.From == node.Id).Sum(e => e.CallSites);
        SelName.Text = node.Name;
        SelDetails.Text = $"{node.EntryHex}\n{position}\n" +
                          $"{incoming} incoming / {outgoing} outgoing call sites shown\n" +
                          (node.UnresolvedCalls > 0 ? $"{node.UnresolvedCalls} indirect call site(s), targets unresolved\n" : "") +
                          (node.IsThunk ? "thunk\n" : "") +
                          (node.HasMoreCallers ? "has callers outside this view\n" : "") +
                          (node.HasMoreCallees ? "has callees outside this view\n" : "");
    }

    // ------------------------------------------------------------------ actions

    private void MakeRoot_Click(object sender, RoutedEventArgs e)
    {
        if (_selectedId is { } id) _ = BuildNeighbourhoodAsync(id);
    }

    private void OpenExplorer_Click(object sender, RoutedEventArgs e)
    {
        if (_selectedId is { } id) _state.RequestFunction(FunctionView.Explorer, id);
    }

    private void OpenAssembly_Click(object sender, RoutedEventArgs e)
    {
        if (_selectedId is { } id) _state.RequestFunction(FunctionView.Assembly, id);
    }

    private void ZoomIn_Click(object sender, RoutedEventArgs e) => Graph.Zoom *= 1.2;
    private void ZoomOut_Click(object sender, RoutedEventArgs e) => Graph.Zoom /= 1.2;
    private void Fit_Click(object sender, RoutedEventArgs e) => Graph.FitToView();

    private void ExportPng_Click(object sender, RoutedEventArgs e)
    {
        if (_graph is null) return;
        var dialog = new SaveFileDialog { Filter = "PNG image (*.png)|*.png", FileName = FileStem() + ".png" };
        if (dialog.ShowDialog() != true) return;
        Graph.ExportPng(dialog.FileName);
        StatusBar.Text = "Saved " + dialog.FileName;
    }

    private void ExportDot_Click(object sender, RoutedEventArgs e)
    {
        if (_graph is null) return;
        var dialog = new SaveFileDialog { Filter = "Graphviz DOT (*.dot)|*.dot", FileName = FileStem() + ".dot" };
        if (dialog.ShowDialog() != true) return;
        File.WriteAllText(dialog.FileName, DotWriter.CallGraph(_graph, $"{_state.CurrentProfile?.Name} call graph"));
        StatusBar.Text = "Saved " + dialog.FileName + "  (render with: dot -Tsvg file.dot -o file.svg)";
    }

    private string FileStem()
    {
        var root = _graph?.Nodes.FirstOrDefault(n => n.IsRoot);
        return $"callgraph_{_state.CurrentProfile?.Name}_{root?.Entry:X}";
    }
}
