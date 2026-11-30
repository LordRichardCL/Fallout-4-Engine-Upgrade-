using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;
using FERS.Core.Data;
using FERS.Core.Ghidra;
using FERS.Core.Workspace;
using ICSharpCode.AvalonEdit;
using ICSharpCode.AvalonEdit.Highlighting;
using ICSharpCode.AvalonEdit.Search;
using SearchMode = FERS.Core.Data.SearchMode;

namespace FERS.App.Views;

public partial class FunctionExplorerView : UserControl
{
    private readonly AppState _state;
    private readonly DispatcherTimer _searchDebounce;
    private readonly List<long> _history = new();
    private int _historyIndex = -1;
    private int _searchVersion;
    private bool _suppressSelection;
    private SortField _sort = SortField.Entry;
    private bool _descending;

    private AnalysisProfile? _profile => _state.CurrentProfile;
    private FersDatabase? _db => _state.CurrentDatabase;
    private FunctionDetail? _current;
    private CancellationTokenSource? _redecompileCts;

    public FunctionExplorerView(AppState state)
    {
        _state = state;
        InitializeComponent();

        _searchDebounce = new DispatcherTimer(TimeSpan.FromMilliseconds(300), DispatcherPriority.Background,
            (_, _) => { _searchDebounce!.Stop(); _ = RunSearchAsync(); }, Dispatcher);
        _searchDebounce.Stop();

        PseudocodeEditor.SyntaxHighlighting = HighlightingManager.Instance.GetDefinition("C++");
        AssemblyEditor.SyntaxHighlighting = HighlightingManager.Instance.GetDefinition("FERS-Asm");
        SearchPanel.Install(PseudocodeEditor);
        SearchPanel.Install(AssemblyEditor);
        foreach (var editor in new[] { PseudocodeEditor, AssemblyEditor })
        {
            editor.TextArea.SelectionBrush = (System.Windows.Media.Brush)FindResource("SelectionBrush");
            editor.TextArea.SelectionForeground = null;
        }

        NoteStatusCombo.ItemsSource = ResearchStatuses.All.Select(s => s.Length == 0 ? "Unreviewed" : s).ToList();
        RedecompileTimeoutBox.Text = _state.Settings.RedecompileTimeoutSeconds.ToString(CultureInfo.InvariantCulture);

        PreviewKeyDown += OnPreviewKeyDown;
        _state.ProfileChanged += () => Dispatcher.Invoke(() => _ = OnProfileChangedAsync());
        _ = OnProfileChangedAsync();
    }

    public Task ShowFunctionAsync(long functionId) => NavigateAsync(functionId, pushHistory: true);

    private void OpenCallGraph_Click(object sender, RoutedEventArgs e)
    {
        if (_current is not null) _state.RequestFunction(FunctionView.CallGraph, _current.Summary.Id);
    }

    private void OpenAssembly_Click(object sender, RoutedEventArgs e)
    {
        if (_current is not null) _state.RequestFunction(FunctionView.Assembly, _current.Summary.Id);
    }

    // ------------------------------------------------------------------ profile

    public void ShowPseudocodeTab() => DetailTabs.SelectedItem = PseudocodeTab;

    private async Task OnProfileChangedAsync()
    {
        _history.Clear();
        _historyIndex = -1;
        UpdateHistoryButtons();
        FunctionList.ItemsSource = null;
        var profile = _profile;
        var db = _db;
        if (profile is null || db is null)
        {
            ProfileText.Text = "";
            ResultCountText.Text = "";
            ShowEmpty("No analysed profile selected. Run an analysis from Executable Analysis, then pick the profile in the sidebar.");
            return;
        }
        ProfileText.Text = profile.Label;
        ShowEmpty("Select a function.");

        try
        {
            var summary = await Task.Run(() => db.GetSummary());
            StatusBar.Text = $"{profile.Label} · {summary.FunctionCount:N0} functions · {summary.CallCount:N0} call sites · " +
                             $"{summary.DecompiledCount:N0} decompiled · {summary.AnnotationCount:N0} annotations · " +
                             $"Ghidra {summary.GhidraVersion ?? "?"} · exported {summary.ExportedUtc ?? "?"}";
        }
        catch (Exception ex)
        {
            StatusBar.Text = "Could not read database: " + ex.Message;
        }
        await RunSearchAsync();
    }

    // ------------------------------------------------------------------ search

    private void SearchBox_TextChanged(object sender, TextChangedEventArgs e)
    {
        _searchDebounce.Stop();
        _searchDebounce.Start();
    }

    private void SearchBox_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key != Key.Enter) return;
        _searchDebounce.Stop();
        _ = RunSearchAsync();
    }

    private void Filter_Changed(object sender, RoutedEventArgs e)
    {
        if (IsLoaded) _ = RunSearchAsync();
    }

    private void FunctionListHeader_Click(object sender, RoutedEventArgs e)
    {
        if (e.OriginalSource is not GridViewColumnHeader { Tag: string tag } ||
            !Enum.TryParse<SortField>(tag, out var field)) return;
        _descending = field == _sort ? !_descending : field is SortField.Size or SortField.Callers or SortField.Calls or SortField.RefsTo;
        _sort = field;
        _ = RunSearchAsync();
    }

    private async Task RunSearchAsync()
    {
        if (_db is null) return;
        var version = ++_searchVersion;
        var query = new FunctionQuery
        {
            Text = SearchBox.Text,
            Mode = ModeCode.IsChecked == true ? SearchMode.Pseudocode : SearchMode.NameOrAddress,
            HideThunks = HideThunksCheck.IsChecked == true,
            OnlyAnnotated = AnnotatedCheck.IsChecked == true,
            OnlyDecompileProblems = ProblemsCheck.IsChecked == true,
            Sort = _sort,
            Descending = _descending,
            Limit = 5000
        };

        ResultCountText.Text = "Searching…";
        try
        {
            var db = _db;
            var result = await Task.Run(() => db.Search(query));
            if (version != _searchVersion) return; // a newer search superseded this one

            _suppressSelection = true;
            FunctionList.ItemsSource = result.Rows;
            if (_current is not null)
                FunctionList.SelectedItem = result.Rows.FirstOrDefault(r => r.Id == _current.Summary.Id);
            _suppressSelection = false;

            ResultCountText.Text = result.TotalMatches > result.Rows.Count
                ? $"showing {result.Rows.Count:N0} of {result.TotalMatches:N0}"
                : $"{result.TotalMatches:N0} functions";
        }
        catch (Microsoft.Data.Sqlite.SqliteException ex)
        {
            if (version == _searchVersion) ResultCountText.Text = "Search error: " + ex.Message;
        }
    }

    private void FunctionList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_suppressSelection || FunctionList.SelectedItem is not FunctionSummary row) return;
        _ = NavigateAsync(row.Id, pushHistory: true);
    }

    // ------------------------------------------------------------------ navigation

    private async Task NavigateAsync(long functionId, bool pushHistory)
    {
        if (_db is null) return;
        var db = _db;
        var loaded = await Task.Run(() =>
        {
            var detail = db.GetDetail(functionId);
            if (detail is null) return null;
            return new
            {
                Detail = detail,
                Callers = db.GetIncomingCalls(functionId),
                Callees = db.GetOutgoingCalls(functionId),
                Annotation = db.GetAnnotation(detail.Summary.Entry),
                Classification = db.GetClassification(functionId),
                Vtables = db.GetVtableMemberships(functionId),
                DataRefs = db.GetDataReferencesFrom(functionId)
            };
        });
        if (loaded is null)
        {
            StatusBar.Text = $"Function id {functionId} no longer exists in this database.";
            return;
        }

        if (pushHistory && (_historyIndex < 0 || _history[_historyIndex] != functionId))
        {
            if (_historyIndex < _history.Count - 1) _history.RemoveRange(_historyIndex + 1, _history.Count - _historyIndex - 1);
            _history.Add(functionId);
            _historyIndex = _history.Count - 1;
        }
        UpdateHistoryButtons();
        ShowDetail(loaded.Detail, loaded.Callers, loaded.Callees, loaded.Annotation);
        ShowReferences(loaded.Classification, loaded.Vtables, loaded.DataRefs);
    }

    private void ShowReferences(IReadOnlyList<FERS.Core.Systems.SubsystemAssignment> classification,
        IReadOnlyList<VtableMembership> vtables, IReadOnlyList<DataRefFrom> dataRefs)
    {
        var primary = classification.FirstOrDefault(a => a.IsPrimary);
        SubsystemText.Text = primary is null
            ? (_db?.HasClassification == true
                ? "No subsystem evidence for this function."
                : "Not classified yet: run the classification on the Engine Systems page.")
            : $"{primary.SubsystemId} · {primary.Level} · score {primary.Score}" +
              (classification.Count > 1 ? "   (also: " + string.Join(", ", classification.Where(a => !a.IsPrimary).Select(a => $"{a.SubsystemId} {a.Score}")) + ")" : "");
        SubsystemEvidenceList.ItemsSource = classification
            .SelectMany(a => a.Evidence.Select(e => new { Subsystem = a.SubsystemId, e.Type, e.Detail }))
            .ToList();
        VtableList.ItemsSource = vtables;
        NoVtablesText.Visibility = vtables.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        VtableList.Visibility = vtables.Count == 0 ? Visibility.Collapsed : Visibility.Visible;
        DataRefList.ItemsSource = dataRefs;
    }

    private void OpenHookSites_Click(object sender, RoutedEventArgs e)
    {
        if (_current is not null) _state.RequestFunction(FunctionView.HookSites, _current.Summary.Id);
    }

    private void OpenXrefs_Click(object sender, RoutedEventArgs e)
    {
        if (_current is not null) _state.RequestFunction(FunctionView.CrossReferences, _current.Summary.Id);
    }

    private void DataRefList_MouseDoubleClick(object sender, MouseButtonEventArgs e)
    {
        if (DataRefList.SelectedItem is DataRefFrom r) _state.RequestAddressReferences(r.Target);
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
        _ = NavigateAsync(_history[_historyIndex], pushHistory: false);
    }

    private void Forward_Click(object sender, RoutedEventArgs e)
    {
        if (_historyIndex >= _history.Count - 1) return;
        _historyIndex++;
        _ = NavigateAsync(_history[_historyIndex], pushHistory: false);
    }

    private void OnPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (Keyboard.Modifiers != ModifierKeys.Alt) return;
        var key = e.Key == Key.System ? e.SystemKey : e.Key;
        if (key == Key.Left) { Back_Click(this, e); e.Handled = true; }
        else if (key == Key.Right) { Forward_Click(this, e); e.Handled = true; }
    }

    private void GotoBox_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter) Goto_Click(sender, e);
    }

    private async void Goto_Click(object sender, RoutedEventArgs e)
    {
        var text = GotoBox.Text.Trim();
        if (text.Length == 0 || _db is null) return;
        var db = _db;
        var target = await Task.Run(() => FunctionResolver.Resolve(db, text, FunctionResolver.ImageBase(db)));
        if (target is null)
        {
            StatusBar.Text = $"Nothing found for \"{text}\". Addresses are build-specific: check you are in the right profile.";
            return;
        }
        await NavigateAsync(target.Id, pushHistory: true);
    }

    private async void Editor_MouseDoubleClick(object sender, MouseButtonEventArgs e)
    {
        if (sender is not TextEditor editor || _db is null) return;
        var position = editor.GetPositionFromPoint(e.GetPosition(editor));
        if (position is null) return;
        var offset = editor.Document.GetOffset(position.Value.Location);
        var token = FunctionResolver.TokenAt(editor.Document.Text, offset);
        if (string.IsNullOrEmpty(token)) return;

        // Only follow things that look like code references, not every word.
        var looksLikeAddress = FunctionResolver.LooksLikeReference(token);
        var db = _db;
        var target = await Task.Run(() => looksLikeAddress ? FunctionResolver.Resolve(db, token, 0) : db.FindByName(token));
        if (target is null)
        {
            StatusBar.Text = $"\"{token}\" is not a known function in this profile.";
            return;
        }
        if (target.Id == _current?.Summary.Id) return;
        e.Handled = true;
        await NavigateAsync(target.Id, pushHistory: true);
    }

    private void CallList_MouseDoubleClick(object sender, MouseButtonEventArgs e)
    {
        if (sender is ListView { SelectedItem: CallEdge { OtherId: { } id } }) _ = NavigateAsync(id, pushHistory: true);
    }

    // ------------------------------------------------------------------ detail display

    private void ShowEmpty(string message)
    {
        _current = null;
        EmptyText.Text = message;
        EmptyText.Visibility = Visibility.Visible;
        DetailPanel.Visibility = Visibility.Collapsed;
    }

    private void ShowDetail(FunctionDetail d, IReadOnlyList<CallEdge> callers, IReadOnlyList<CallEdge> callees, Annotation? note)
    {
        _current = d;
        var s = d.Summary;
        EmptyText.Visibility = Visibility.Collapsed;
        DetailPanel.Visibility = Visibility.Visible;

        TitleText.Text = s.DisplayName;
        SubtitleText.Text = $"{s.EntryHex}  ·  RVA {s.RvaHex}  ·  {s.Size:N0} bytes  ·  {s.Section ?? "?"}  ·  " +
                            $"{s.Confidence} confidence" + (s.UserName is not null ? $"  ·  Ghidra name {s.Name}" : "");
        SignatureText.Text = d.Signature ?? "";

        PseudocodeEditor.Text = d.Pseudocode ?? $"// No pseudocode.\n// Decompiler status: {s.DecompileStatus}\n" +
                                                 (d.DecompileError is { } err ? $"// {err.Replace("\n", "\n// ")}\n" : "") +
                                                 "// Use \"Re-decompile in Ghidra\" with a longer timeout.";
        PseudocodeEditor.ScrollToHome();
        DecompileStatusText.Text = s.DecompileStatus switch
        {
            "complete" => "Ghidra pseudocode: a reconstruction, not original source.",
            "skipped" => "Not decompiled during export.",
            _ => $"Decompiler {s.DecompileStatus}." + (d.DecompileError is { } e2 ? " " + FirstLine(e2) : "")
        };

        AssemblyEditor.Text = d.Assembly ?? "; No instructions recorded.";
        AssemblyEditor.ScrollToHome();

        CallersHeader.Text = $"CALLED BY ({callers.Count})";
        CalleesHeader.Text = $"CALLS ({callees.Count})";
        CallersList.ItemsSource = callers;
        CalleesList.ItemsSource = callees;

        ParameterList.ItemsSource = d.Parameters;
        ConfidenceList.ItemsSource = d.ConfidenceReasons;
        FillInspector(d);
        ShowNote(note, s.Entry);

        if (!ReferenceEquals(FunctionList.SelectedItem, s))
        {
            _suppressSelection = true;
            var row = (FunctionList.ItemsSource as IEnumerable<FunctionSummary>)?.FirstOrDefault(r => r.Id == s.Id);
            FunctionList.SelectedItem = row;
            if (row is not null) FunctionList.ScrollIntoView(row);
            _suppressSelection = false;
        }
    }

    private void FillInspector(FunctionDetail d)
    {
        var s = d.Summary;
        var rows = new List<(string, string)>
        {
            ("Entry (VA)", s.EntryHex),
            ("RVA", s.RvaHex),
            ("Address range", $"{Hex.Va(d.MinAddress)} – {Hex.Va(d.MaxAddress)}"),
            ("Size", $"{s.Size:N0} bytes"),
            ("Section", s.Section ?? "—"),
            ("Ghidra name", s.Name),
            ("Full name", d.FullName ?? "—"),
            ("Name source", d.NameSource ?? "—"),
            ("Signature source", d.SignatureSource ?? "—"),
            ("Calling convention", s.CallingConvention ?? "—"),
            ("Return type", d.ReturnType ?? "—"),
            ("Parameters", d.Parameters.Count.ToString(CultureInfo.InvariantCulture) + (d.VarArgs ? " + varargs" : "")),
            ("Stack frame", $"{d.StackFrameSize} bytes"),
            ("No return", d.NoReturn ? "yes" : "no"),
            ("Thunk", s.IsThunk ? (d.ThunkTarget is { } t ? $"yes → {Hex.Va(t)}" : "yes (external target)") : "no"),
            ("References to entry", s.RefsTo.ToString(CultureInfo.InvariantCulture)),
            ("Distinct callers", s.CallerCount.ToString(CultureInfo.InvariantCulture)),
            ("Call sites", s.CallCount.ToString(CultureInfo.InvariantCulture)),
            ("Decompiler", s.DecompileStatus + (d.DecompileError is { } e ? " · " + FirstLine(e) : "")),
            ("Confidence", s.Confidence),
            ("Profile", _profile?.Name ?? "—")
        };

        InspectorGrid.Children.Clear();
        InspectorGrid.RowDefinitions.Clear();
        for (var i = 0; i < rows.Count; i++)
        {
            InspectorGrid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            var label = new TextBlock { Text = rows[i].Item1, Style = (Style)FindResource("FieldLabel") };
            var value = new TextBox { Text = rows[i].Item2, Style = (Style)FindResource("FieldValue") };
            Grid.SetRow(label, i);
            Grid.SetRow(value, i);
            Grid.SetColumn(value, 1);
            InspectorGrid.Children.Add(label);
            InspectorGrid.Children.Add(value);
        }
    }

    private static string FirstLine(string text) => text.Split('\n')[0].Trim();

    // ------------------------------------------------------------------ notes

    private void ShowNote(Annotation? note, long entry)
    {
        NoteNameBox.Text = note?.UserName ?? "";
        NoteStatusCombo.SelectedItem = string.IsNullOrEmpty(note?.Status) ? "Unreviewed" : note!.Status;
        NoteTagsBox.Text = note?.Tags ?? "";
        NoteCommentBox.Text = note?.Comment ?? "";
        NoteNotesBox.Text = note?.Notes ?? "";
        NoteSavedText.Text = note?.UpdatedUtc is { } t ? $"Last saved {t.ToLocalTime():g}" : $"No notes for {Hex.Va(entry)} yet.";
    }

    private async void SaveNotes_Click(object sender, RoutedEventArgs e)
    {
        if (_db is null || _current is null) return;
        var status = NoteStatusCombo.SelectedItem as string;
        var annotation = new Annotation
        {
            Entry = _current.Summary.Entry,
            UserName = NoteNameBox.Text,
            Status = status == "Unreviewed" ? null : status,
            Tags = NoteTagsBox.Text,
            Comment = NoteCommentBox.Text,
            Notes = NoteNotesBox.Text
        };
        var db = _db;
        var id = _current.Summary.Id;
        await Task.Run(() => db.SaveAnnotation(annotation));
        NoteSavedText.Text = (annotation.IsEmpty ? "Notes cleared." : $"Saved {DateTime.Now:t}.") +
                             (string.IsNullOrWhiteSpace(annotation.Tags) ? "" : " Re-run the classification on Engine Systems to apply new tags.");
        await NavigateAsync(id, pushHistory: false);
        await RunSearchAsync();
    }

    private void RevertNotes_Click(object sender, RoutedEventArgs e)
    {
        if (_db is null || _current is null) return;
        ShowNote(_db.GetAnnotation(_current.Summary.Entry), _current.Summary.Entry);
    }

    // ------------------------------------------------------------------ re-decompile

    private async void Redecompile_Click(object sender, RoutedEventArgs e)
    {
        if (_redecompileCts is not null)
        {
            _redecompileCts.Cancel();
            return;
        }
        if (_db is null || _current is null || _profile is null) return;

        var launcher = _state.Settings.GhidraLauncher;
        var scripts = _state.ScriptDirectory;
        if (string.IsNullOrEmpty(launcher) || !File.Exists(launcher) || scripts is null)
        {
            MessageBox.Show("Configure Ghidra's analyzeHeadless.bat on the Executable Analysis page first.", "FERS",
                MessageBoxButton.OK, MessageBoxImage.Information);
            return;
        }
        if (!int.TryParse(RedecompileTimeoutBox.Text, NumberStyles.Integer, CultureInfo.InvariantCulture, out var timeout) || timeout is < 1 or > 7200)
        {
            MessageBox.Show("Timeout must be between 1 and 7200 seconds.", "FERS", MessageBoxButton.OK, MessageBoxImage.Warning);
            return;
        }
        _state.Settings.RedecompileTimeoutSeconds = timeout;

        var function = _current.Summary;
        var profile = _profile;
        var db = _db;
        _redecompileCts = new CancellationTokenSource();
        using var tracked = _state.TrackGhidraRun($"re-decompiling {function.EntryHex}", _redecompileCts);
        RedecompileButton.Content = "Cancel";
        DecompileStatusText.Text = $"Running Ghidra on {function.EntryHex} (startup takes a while; close this project in the Ghidra GUI if it is open)…";
        try
        {
            var result = await SingleFunctionDecompiler.RunAsync(launcher, profile.GhidraProjectDir, profile.GhidraProjectName,
                profile.ProgramName, scripts, function.Entry, timeout, _state.Workspace.TempDir, _ => { }, _redecompileCts.Token,
                _state.Settings.GhidraMaxMemoryGigabytes);

            if (result.Status == "complete" || function.DecompileStatus != "complete")
                await Task.Run(() => db.UpdatePseudocode(function.Id, result.Status, result.Pseudocode, result.Error));
            await NavigateAsync(function.Id, pushHistory: false);
            DecompileStatusText.Text = result.Status == "complete"
                ? "Re-decompiled successfully."
                : $"Re-decompile {result.Status}: {result.Error}";
        }
        catch (OperationCanceledException)
        {
            DecompileStatusText.Text = "Re-decompile cancelled.";
        }
        catch (Exception ex)
        {
            DecompileStatusText.Text = "Re-decompile failed: " + ex.Message;
        }
        finally
        {
            _redecompileCts.Dispose();
            _redecompileCts = null;
            RedecompileButton.Content = "Re-decompile in Ghidra";
        }
    }
}
