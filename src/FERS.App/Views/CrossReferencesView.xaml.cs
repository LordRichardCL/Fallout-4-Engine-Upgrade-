using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using FERS.Core.Data;

namespace FERS.App.Views;

/// <summary>Shows the human-readable meaning of a reference kind ("write" → "data write").</summary>
public sealed class XrefKindConverter : IValueConverter
{
    public static readonly XrefKindConverter Instance = new();
    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) => XrefEntry.Describe(value as string ?? "");
    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) => throw new NotSupportedException();
}

public partial class CrossReferencesView : UserControl
{
    private readonly AppState _state;
    private int _version;

    public CrossReferencesView(AppState state)
    {
        _state = state;
        InitializeComponent();
        _state.ProfileChanged += () => Dispatcher.Invoke(OnProfileChanged);
        OnProfileChanged();
        ApplyMode();
    }

    private FersDatabase? Db => _state.CurrentDatabase;

    private void OnProfileChanged()
    {
        ProfileText.Text = _state.CurrentProfile?.Label ?? "";
        StringList.ItemsSource = null;
        ImportList.ItemsSource = null;
        RefList.ItemsSource = null;
        RefsHeader.Text = "REFERENCES";
        ExportRefsButton.IsEnabled = false;
        TargetText.Text = "";
        if (Db is not null && Db.GetMeta("export_format_version") is { } v && int.TryParse(v, out var version) && version < 4)
            StatusBar.Text = "This database came from an older export: only call references are available. Re-run the analysis for data references, strings and vtables.";
    }

    // ------------------------------------------------------------------ entry points from other views

    public async Task ShowFunctionAsync(long functionId)
    {
        var db = Db;
        if (db is null) return;
        var f = await Task.Run(() => db.FindById(functionId));
        if (f is null) return;
        ModeAddress.IsChecked = true;
        QueryBox.Text = f.EntryHex;
        await ShowAddressAsync(f.Entry);
    }

    public async Task ShowAddressAsync(long address)
    {
        var db = Db;
        if (db is null) return;
        ModeAddress.IsChecked = true;
        QueryBox.Text = Hex.Va(address);
        var version = ++_version;
        var (target, refs) = await Task.Run(() => (db.FindContaining(address), db.ReferencesTo(address)));
        if (version != _version) return;
        var isEntry = target?.Entry == address;
        TargetText.Text = isEntry
            ? $"Function {target!.DisplayName}\n{target.EntryHex}  ·  RVA {target.RvaHex}"
            : target is not null
                ? $"{Hex.Va(address)}\ninside {target.DisplayName} ({target.EntryHex})"
                : $"{Hex.Va(address)}\n(data, or an address outside any function)";
        ShowRefs(refs, $"REFERENCES TO {Hex.Va(address)}");
    }

    // ------------------------------------------------------------------ query

    private void Mode_Checked(object sender, RoutedEventArgs e)
    {
        if (IsLoaded) ApplyMode();
    }

    private void ApplyMode()
    {
        StringList.Visibility = ModeString.IsChecked == true ? Visibility.Visible : Visibility.Collapsed;
        ImportList.Visibility = ModeImport.IsChecked == true ? Visibility.Visible : Visibility.Collapsed;
        TargetText.Visibility = ModeAddress.IsChecked == true ? Visibility.Visible : Visibility.Collapsed;
        TargetsHeader.Text = ModeString.IsChecked == true ? "MATCHING STRINGS"
            : ModeImport.IsChecked == true ? "IMPORTED FUNCTIONS" : "TARGET";
        if (ModeImport.IsChecked == true && ImportList.ItemsSource is null) Find_Click(this, new RoutedEventArgs());
    }

    private void QueryBox_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter) Find_Click(sender, e);
    }

    private async void Find_Click(object sender, RoutedEventArgs e)
    {
        var db = Db;
        if (db is null) { StatusBar.Text = "Select an analysed profile in the sidebar."; return; }
        var text = QueryBox.Text.Trim();
        var version = ++_version;
        try
        {
            if (ModeString.IsChecked == true)
            {
                if (text.Length == 0) return;
                var hits = await Task.Run(() => db.SearchStrings(text));
                if (version != _version) return;
                StringList.ItemsSource = hits;
                StatusBar.Text = $"{hits.Count:N0} referenced string(s) contain \"{text}\"" + (hits.Count >= 2000 ? " (first 2,000)" : "") + ".";
                if (hits.Count == 1) StringList.SelectedIndex = 0;
            }
            else if (ModeImport.IsChecked == true)
            {
                var imports = await Task.Run(() => db.ListImports(text));
                if (version != _version) return;
                ImportList.ItemsSource = imports;
                StatusBar.Text = $"{imports.Count:N0} imported function(s)" + (text.Length > 0 ? $" matching \"{text}\"" : "") + ".";
                if (imports.Count == 1) ImportList.SelectedIndex = 0;
            }
            else
            {
                if (text.Length == 0) return;
                var address = await Task.Run(() => ResolveAddress(db, text));
                if (address is null) { StatusBar.Text = $"\"{text}\" is not an address or a known function."; return; }
                await ShowAddressAsync(address.Value);
            }
        }
        catch (Exception ex)
        {
            StatusBar.Text = "Search failed: " + ex.Message;
        }
    }

    /// <summary>
    /// Address-mode input, in order: an exact function/research name; an RVA ("+0x…", "rva:…"); a literal
    /// address (which may be data or the middle of a function, so it is kept as typed); a generated name (FUN_…).
    /// </summary>
    private static long? ResolveAddress(FersDatabase db, string text)
    {
        if (db.FindByName(text) is { } named) return named.Entry;
        if (text.StartsWith('+') || text.StartsWith("rva:", StringComparison.OrdinalIgnoreCase))
            return Hex.TryParse(text.StartsWith('+') ? text[1..] : text[4..], out var rva) ? FunctionResolver.ImageBase(db) + rva : null;
        if (!FunctionResolver.LooksLikeReference(text) || text.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
            if (Hex.TryParse(text, out var literal)) return literal;
        return FunctionResolver.Resolve(db, text, FunctionResolver.ImageBase(db))?.Entry;
    }

    private async void StringList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        var db = Db;
        if (db is null || StringList.SelectedItem is not StringHit hit) return;
        var refs = await Task.Run(() => db.ReferencesTo(hit.Address));
        ShowRefs(refs, $"REFERENCES TO \"{Trim(hit.Value)}\"");
    }

    private async void ImportList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        var db = Db;
        if (db is null || ImportList.SelectedItem is not ImportHit hit) return;
        var refs = await Task.Run(() => db.ReferencesToImport(hit.Name));
        ShowRefs(refs, $"CALLS TO {hit.Name}");
    }

    private void ShowRefs(IReadOnlyList<XrefEntry> refs, string header)
    {
        RefList.ItemsSource = refs;
        var functions = refs.Where(r => r.FromFunctionId is not null).Select(r => r.FromFunctionId).Distinct().Count();
        RefsHeader.Text = $"{header}  ({refs.Count:N0} reference(s), {functions:N0} function(s))";
        ExportRefsButton.IsEnabled = refs.Count > 0;
        OpenExplorerButton.IsEnabled = OpenAssemblyButton.IsEnabled = false;
        if (refs.Count == 0) StatusBar.Text = "No references recorded. Indirect accesses (computed addresses, pointers loaded at runtime) are not visible to static analysis.";
    }

    private static string Trim(string s) => s.Length > 48 ? s[..47] + "…" : s.Replace("\n", "\\n");

    // ------------------------------------------------------------------ navigation

    private void RefList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        var canNavigate = RefList.SelectedItem is XrefEntry { CanNavigate: true };
        OpenExplorerButton.IsEnabled = OpenAssemblyButton.IsEnabled = canNavigate;
    }

    private void ExportRefs_Click(object sender, RoutedEventArgs e)
    {
        var target = (QueryBox.Text ?? "").Trim();
        var path = ListExport.ExportToFile(RefList, RefsHeader.Text, "xrefs_" + (target.Length > 0 ? target : "list"));
        if (path is not null) StatusBar.Text = $"Exported {RefList.Items.Count:N0} reference(s) to {path}";
    }

    private void RefList_MouseDoubleClick(object sender, MouseButtonEventArgs e) => OpenExplorer_Click(sender, e);

    private void OpenExplorer_Click(object sender, RoutedEventArgs e)
    {
        if (RefList.SelectedItem is XrefEntry { FromFunctionId: { } id }) _state.RequestFunction(FunctionView.Explorer, id);
    }

    private void OpenAssembly_Click(object sender, RoutedEventArgs e)
    {
        if (RefList.SelectedItem is XrefEntry { FromFunctionId: { } id }) _state.RequestFunction(FunctionView.Assembly, id);
    }
}
