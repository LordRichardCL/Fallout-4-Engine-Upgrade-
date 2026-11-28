using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using FERS.App.Controls;
using FERS.Core.Assembly;
using FERS.Core.Data;
using FERS.Core.Graphs;
using ICSharpCode.AvalonEdit.Highlighting;
using ICSharpCode.AvalonEdit.Search;
using Microsoft.Win32;

namespace FERS.App.Views;

public partial class AssemblyExplorerView : UserControl
{
    private const int MaxCfgBlocks = 500;
    private const int MaxLinesPerBlock = 28;

    private static readonly Brush TakenBrush = Frozen(0x69, 0xC5, 0x8A);
    private static readonly Brush FallthroughBrush = Frozen(0xE0, 0x6C, 0x75);
    private static readonly Brush JumpBrush = Frozen(0x8C, 0x99, 0xA8);
    private static readonly Brush SwitchBrush = Frozen(0xC7, 0x92, 0xEA);

    private readonly AppState _state;
    private readonly List<long> _history = new();
    private int _historyIndex = -1;
    private int _loadVersion;
    private CancellationTokenSource? _searchCts;

    private sealed record LoadedFunction(FunctionDetail Detail, IReadOnlyList<BasicBlock> Blocks,
        IReadOnlyDictionary<long, IReadOnlyList<Instruction>> ByBlock, AnnotatedListing Listing);

    private LoadedFunction? _current;

    public AssemblyExplorerView(AppState state)
    {
        _state = state;
        InitializeComponent();
        ListingEditor.SyntaxHighlighting = HighlightingManager.Instance.GetDefinition("FERS-Asm");
        ListingEditor.TextArea.SelectionBrush = (Brush)FindResource("SelectionBrush");
        SearchPanel.Install(ListingEditor);
        Cfg.ZoomChanged += z => ZoomText.Text = $"{z * 100:0}%";
        Cfg.NodeDoubleClicked += block => ScrollListingTo(block, isBlock: true);
        PreviewKeyDown += OnPreviewKeyDown;
        _state.ProfileChanged += () => Dispatcher.Invoke(OnProfileChanged);
        OnProfileChanged();
    }

    private FersDatabase? Db => _state.CurrentDatabase;

    public Task ShowFunctionAsync(long functionId, long? focusAddress = null) => LoadAsync(functionId, pushHistory: true, focusAddress: focusAddress);

    private void OnProfileChanged()
    {
        _current = null;
        _history.Clear();
        _historyIndex = -1;
        UpdateHistoryButtons();
        Cfg.Clear();
        ListingEditor.Text = "";
        SearchResults.ItemsSource = null;
        SearchStatus.Text = "";
        ProfileText.Text = _state.CurrentProfile?.Label ?? "";
        FunctionTitle.Text = Db is null ? "No analysed profile selected" : "No function selected";
        FunctionSubtitle.Text = "";
        ExplorerButton.IsEnabled = CallGraphButton.IsEnabled = false;
        CfgEmptyText.Visibility = Visibility.Visible;
        CfgEmptyText.Text = "Select a function to see its control flow.";
    }

    // ------------------------------------------------------------------ loading

    private async Task LoadAsync(long functionId, bool pushHistory, long? focusAddress)
    {
        var db = Db;
        if (db is null) return;
        var version = ++_loadVersion;
        StatusBar.Text = "Loading…";

        LoadedFunction? loaded;
        try
        {
            loaded = await Task.Run(() =>
            {
                var detail = db.GetDetail(functionId);
                if (detail is null) return null;
                var blocks = db.GetBlocks(functionId);
                var instructions = AssemblyListing.Parse(detail.Assembly);
                var names = db.GetOutgoingCalls(functionId)
                    .Where(c => c.OtherEntry is not null && c.OtherName is not null)
                    .GroupBy(c => c.OtherEntry!.Value)
                    .ToDictionary(g => g.Key, g => g.First().OtherName!);
                var listing = AnnotatedListing.Build(instructions, blocks, names, detail.Summary.DisplayName);
                return new LoadedFunction(detail, blocks, BasicBlock.Assign(blocks, instructions), listing);
            });
        }
        catch (Exception ex)
        {
            StatusBar.Text = "Could not load function: " + ex.Message;
            return;
        }
        if (version != _loadVersion) return;
        if (loaded is null) { StatusBar.Text = $"Function id {functionId} not found."; return; }

        if (pushHistory && (_historyIndex < 0 || _history[_historyIndex] != functionId))
        {
            if (_historyIndex < _history.Count - 1) _history.RemoveRange(_historyIndex + 1, _history.Count - _historyIndex - 1);
            _history.Add(functionId);
            _historyIndex = _history.Count - 1;
        }
        UpdateHistoryButtons();

        _current = loaded;
        var s = loaded.Detail.Summary;
        FunctionTitle.Text = s.DisplayName;
        FunctionSubtitle.Text = $"{s.EntryHex}  ·  RVA {s.RvaHex}  ·  {s.Size:N0} bytes  ·  {loaded.ByBlock.Values.Sum(v => v.Count):N0} instructions  ·  " +
                                $"{loaded.Blocks.Count:N0} basic blocks  ·  {loaded.Detail.Signature}";
        ExplorerButton.IsEnabled = CallGraphButton.IsEnabled = true;
        ListingEditor.Text = loaded.Listing.Text;
        await RenderCfgAsync(loaded);
        StatusBar.Text = loaded.Blocks.Count == 0
            ? "No basic blocks in this database. Re-run the analysis with the Phase 3 export script to get control-flow graphs."
            : "Basic blocks come from Ghidra's BasicBlockModel. Double-click addresses or names in the listing to follow them.";

        if (focusAddress is { } address)
        {
            Tabs.SelectedItem = ListingTab;
            ScrollListingTo(address, isBlock: false);
        }
        else if (!ReferenceEquals(Tabs.SelectedItem, ListingTab))
        {
            Tabs.SelectedItem = CfgTab;
        }
    }

    private async Task RenderCfgAsync(LoadedFunction loaded)
    {
        Cfg.Clear();
        if (loaded.Blocks.Count == 0)
        {
            CfgEmptyText.Visibility = Visibility.Visible;
            CfgEmptyText.Text = "This database has no basic blocks (Phase 2 export). Re-analyse the executable to get control-flow graphs; the Listing tab still works.";
            return;
        }
        if (loaded.Blocks.Count > MaxCfgBlocks)
        {
            CfgEmptyText.Visibility = Visibility.Visible;
            CfgEmptyText.Text = $"This function has {loaded.Blocks.Count:N0} basic blocks. The graph view is limited to {MaxCfgBlocks}; use the Listing tab or export DOT for Graphviz.";
            return;
        }
        CfgEmptyText.Visibility = Visibility.Collapsed;

        var codeFont = (FontFamily)FindResource("CodeFont");
        var accent = (Brush)FindResource("AccentBrush");
        var danger = (Brush)FindResource("DangerBrush");
        var border = (Brush)FindResource("BorderBrush");
        var muted = (Brush)FindResource("MutedBrush");
        var background = (Brush)FindResource("PanelBrush");
        var entry = loaded.Detail.Summary.Entry;

        var nodes = loaded.Blocks.Select(b =>
        {
            var instructions = loaded.ByBlock.TryGetValue(b.Start, out var list) ? list : Array.Empty<Instruction>();
            var lines = instructions.Take(MaxLinesPerBlock).Select(i => $"{i.Address & 0xFFFF:X4}  {i.Text}").ToList();
            if (instructions.Count > MaxLinesPerBlock) lines.Add($"… {instructions.Count - MaxLinesPerBlock} more instructions");
            var stack = new StackPanel();
            stack.Children.Add(new TextBlock { Text = Hex.Va(b.Start), Foreground = muted, FontFamily = codeFont, FontSize = 10, Margin = new Thickness(0, 0, 0, 3) });
            stack.Children.Add(new TextBlock { Text = string.Join("\n", lines), FontFamily = codeFont, FontSize = 11 });
            var returns = instructions.Count > 0 && instructions[^1].IsReturn;
            var isEntry = b.Start == entry;
            return new GraphNodeVisual(b.Start, stack, null,
                isEntry ? accent : returns ? danger : border, isEntry || returns ? 2 : 1, background,
                $"Block {Hex.Va(b.Start)} – {Hex.Va(b.End)} · {instructions.Count} instructions");
        }).ToList();

        var edges = loaded.Blocks.SelectMany(b => b.Successors.Select(s => new GraphEdgeVisual(b.Start, s.To, s.Kind switch
        {
            "taken" => TakenBrush,
            "fallthrough" => FallthroughBrush,
            "switch" => SwitchBrush,
            _ => JumpBrush
        }, 1.5, s.Kind))).ToList();

        await Cfg.RenderAsync(nodes, edges, entry, new LayoutOptions { LayerSpacing = 46, NodeSpacing = 34 });
        if (!ReferenceEquals(_current, loaded)) return;
        Cfg.FitToView();
        if (Cfg.Zoom < 0.6) Cfg.Zoom = 0.6; // keep instructions readable; scroll for the rest
        Cfg.Select(entry, scrollIntoView: true);
    }

    private void ScrollListingTo(long address, bool isBlock)
    {
        if (_current is null) return;
        var map = isBlock ? _current.Listing.LineOfBlock : _current.Listing.LineOfAddress;
        if (!map.TryGetValue(address, out var line))
        {
            var containing = _current.Listing.LineOfAddress.Keys.Where(a => a <= address).DefaultIfEmpty(-1).Max();
            if (containing < 0 || !_current.Listing.LineOfAddress.TryGetValue(containing, out line)) return;
        }
        Tabs.SelectedItem = ListingTab;
        Dispatcher.BeginInvoke(() =>
        {
            var docLine = ListingEditor.Document.GetLineByNumber(Math.Min(line, ListingEditor.Document.LineCount));
            ListingEditor.ScrollToLine(docLine.LineNumber);
            ListingEditor.Select(docLine.Offset, docLine.Length);
            ListingEditor.TextArea.Caret.Offset = docLine.Offset;
        }, System.Windows.Threading.DispatcherPriority.Background);
    }

    // ------------------------------------------------------------------ navigation

    private async void Listing_MouseDoubleClick(object sender, MouseButtonEventArgs e)
    {
        var db = Db;
        if (db is null || _current is null) return;
        var position = ListingEditor.GetPositionFromPoint(e.GetPosition(ListingEditor));
        if (position is null) return;
        var token = FunctionResolver.TokenAt(ListingEditor.Document.Text, ListingEditor.Document.GetOffset(position.Value.Location));
        if (string.IsNullOrEmpty(token)) return;

        // A jump target inside this function: scroll to its block.
        if (Hex.TryParse(token, out var address) && _current.Blocks.Any(b => b.Start == address))
        {
            ScrollListingTo(address, isBlock: true);
            return;
        }
        if (!FunctionResolver.LooksLikeReference(token) && db.FindByName(token) is null) return;
        var target = await Task.Run(() => FunctionResolver.Resolve(db, token, 0));
        if (target is null) { StatusBar.Text = $"\"{token}\" is not a known function in this profile."; return; }
        if (target.Id != _current.Detail.Summary.Id) await LoadAsync(target.Id, pushHistory: true, focusAddress: null);
    }

    private void GotoBox_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter) Goto_Click(sender, e);
    }

    private async void Goto_Click(object sender, RoutedEventArgs e)
    {
        var db = Db;
        var text = GotoBox.Text.Trim();
        if (db is null || text.Length == 0) return;
        var target = await Task.Run(() => FunctionResolver.Resolve(db, text, FunctionResolver.ImageBase(db)));
        if (target is null) { StatusBar.Text = $"Nothing found for \"{text}\" in this profile."; return; }
        long? focus = Hex.TryParse(text.TrimStart('+'), out var a) && a != target.Entry && !text.StartsWith('+') ? a : null;
        await LoadAsync(target.Id, pushHistory: true, focusAddress: focus);
    }

    private void UpdateHistoryButtons()
    {
        BackButton.IsEnabled = _historyIndex > 0;
        ForwardButton.IsEnabled = _historyIndex >= 0 && _historyIndex < _history.Count - 1;
    }

    private void Back_Click(object sender, RoutedEventArgs e)
    {
        if (_historyIndex <= 0) return;
        _historyIndex--;
        _ = LoadAsync(_history[_historyIndex], pushHistory: false, focusAddress: null);
    }

    private void Forward_Click(object sender, RoutedEventArgs e)
    {
        if (_historyIndex >= _history.Count - 1) return;
        _historyIndex++;
        _ = LoadAsync(_history[_historyIndex], pushHistory: false, focusAddress: null);
    }

    private void OnPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (Keyboard.Modifiers != ModifierKeys.Alt) return;
        var key = e.Key == Key.System ? e.SystemKey : e.Key;
        if (key == Key.Left) { Back_Click(this, e); e.Handled = true; }
        else if (key == Key.Right) { Forward_Click(this, e); e.Handled = true; }
    }

    private void OpenExplorer_Click(object sender, RoutedEventArgs e)
    {
        if (_current is not null) _state.RequestFunction(FunctionView.Explorer, _current.Detail.Summary.Id);
    }

    private void OpenCallGraph_Click(object sender, RoutedEventArgs e)
    {
        if (_current is not null) _state.RequestFunction(FunctionView.CallGraph, _current.Detail.Summary.Id);
    }

    // ------------------------------------------------------------------ instruction search

    private void PatternBox_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter && _searchCts is null) Search_Click(sender, e);
    }

    private async void Search_Click(object sender, RoutedEventArgs e)
    {
        if (_searchCts is not null) { _searchCts.Cancel(); return; }
        var db = Db;
        if (db is null) return;
        var pattern = PatternBox.Text;
        var mode = ModeRegex.IsChecked == true ? InstructionSearchMode.Regex
            : ModeBytes.IsChecked == true ? InstructionSearchMode.Bytes
            : InstructionSearchMode.Text;
        var limit = int.TryParse(SearchLimitBox.Text, NumberStyles.Integer, CultureInfo.InvariantCulture, out var l) ? Math.Clamp(l, 1, 100_000) : 2000;

        _searchCts = new CancellationTokenSource();
        SearchButton.Content = "Cancel";
        SearchStatus.Text = "Searching…";
        var token = _searchCts.Token;
        var progress = new Progress<int>(n => SearchStatus.Text = $"Searching… {n:N0} functions scanned");
        try
        {
            var result = await Task.Run(() => InstructionSearch.Run(db, pattern, mode, limit, progress, token), token);
            SearchResults.ItemsSource = result.Matches;
            SearchStatus.Text = $"{result.Matches.Count:N0} match(es) in {result.Matches.Select(m => m.FunctionId).Distinct().Count():N0} function(s); " +
                                $"{result.FunctionsScanned:N0} functions scanned" +
                                (result.LimitReached ? $" · stopped at the limit of {limit:N0}" : "") + ". Double-click a match to open it.";
        }
        catch (OperationCanceledException)
        {
            SearchStatus.Text = "Search cancelled.";
        }
        catch (Exception ex) when (ex is FormatException or ArgumentException or System.Text.RegularExpressions.RegexMatchTimeoutException)
        {
            SearchStatus.Text = ex.Message;
        }
        finally
        {
            _searchCts.Dispose();
            _searchCts = null;
            SearchButton.Content = "Search all functions";
        }
    }

    private void SearchResults_MouseDoubleClick(object sender, MouseButtonEventArgs e)
    {
        if (SearchResults.SelectedItem is InstructionMatch m) _ = LoadAsync(m.FunctionId, pushHistory: true, focusAddress: m.Address);
    }

    // ------------------------------------------------------------------ graph toolbar

    private void ZoomIn_Click(object sender, RoutedEventArgs e) => Cfg.Zoom *= 1.2;
    private void ZoomOut_Click(object sender, RoutedEventArgs e) => Cfg.Zoom /= 1.2;
    private void Fit_Click(object sender, RoutedEventArgs e) => Cfg.FitToView();

    private void ExportPng_Click(object sender, RoutedEventArgs e)
    {
        if (_current is null || Cfg.Layout is null) return;
        var dialog = new SaveFileDialog { Filter = "PNG image (*.png)|*.png", FileName = $"cfg_{_current.Detail.Summary.Entry:X}.png" };
        if (dialog.ShowDialog() != true) return;
        Cfg.ExportPng(dialog.FileName);
        StatusBar.Text = "Saved " + dialog.FileName;
    }

    private void ExportDot_Click(object sender, RoutedEventArgs e)
    {
        if (_current is null || _current.Blocks.Count == 0) return;
        var dialog = new SaveFileDialog { Filter = "Graphviz DOT (*.dot)|*.dot", FileName = $"cfg_{_current.Detail.Summary.Entry:X}.dot" };
        if (dialog.ShowDialog() != true) return;
        File.WriteAllText(dialog.FileName, DotWriter.ControlFlow(_current.Blocks, _current.ByBlock, _current.Detail.Summary.DisplayName));
        StatusBar.Text = "Saved " + dialog.FileName + "  (render with: dot -Tsvg file.dot -o file.svg)";
    }

    private static Brush Frozen(byte r, byte g, byte b)
    {
        var brush = new SolidColorBrush(Color.FromRgb(r, g, b));
        brush.Freeze();
        return brush;
    }
}
