using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using FERS.Core.Data;
using FERS.Core.Export;
using FERS.Core.Systems;
using Microsoft.Win32;

namespace FERS.App.Views;

public partial class EngineSystemsView : UserControl
{
    public sealed record SubsystemRow(string Id, string Name, string Description, int Total, string Breakdown);

    private readonly AppState _state;
    private SubsystemRuleSet _rules = SubsystemRuleSet.Default();
    private int _version;
    private bool _running;

    public EngineSystemsView(AppState state)
    {
        _state = state;
        InitializeComponent();
        _state.ProfileChanged += () => Dispatcher.Invoke(() => _ = ReloadAsync());
        _state.ClassificationChanged += () => Dispatcher.Invoke(() => _ = ReloadAsync());
        _ = ReloadAsync();
    }

    private FersDatabase? Db => _state.CurrentDatabase;

    private void LoadRules()
    {
        try
        {
            _rules = SubsystemRuleSet.LoadOrDefault(_state.Workspace.SubsystemRulesPath);
        }
        catch (Exception ex) when (ex is InvalidDataException or System.Text.Json.JsonException or IOException)
        {
            _rules = SubsystemRuleSet.Default();
            StatusBar.Text = "subsystem-rules.json could not be used, so the built-in rules are shown: " + ex.Message;
        }
    }

    private async Task ReloadAsync()
    {
        LoadRules();
        ProfileText.Text = _state.CurrentProfile?.Label ?? "";
        MemberList.ItemsSource = null;
        EvidenceList.ItemsSource = null;
        var db = Db;
        if (db is null)
        {
            SubsystemList.ItemsSource = null;
            ClassifiedText.Text = "No analysed profile selected.";
            return;
        }

        var version = ++_version;
        var (counts, classified) = await Task.Run(() => (db.GetSubsystemCounts(), db.GetMeta("classified_utc")));
        if (version != _version) return;
        ClassifiedText.Text = classified is null
            ? "Not classified yet. Click “Re-run classification”."
            : $"Classified {DateTime.Parse(classified, null, System.Globalization.DateTimeStyles.RoundtripKind).ToLocalTime():g}";

        var byId = counts.ToDictionary(c => c.SubsystemId);
        var selected = (SubsystemList.SelectedItem as SubsystemRow)?.Id;
        var rows = _rules.Subsystems.Select(r =>
        {
            var c = byId.GetValueOrDefault(r.Id);
            return new SubsystemRow(r.Id, r.Name, r.Description, c?.PrimaryTotal ?? 0,
                c is null ? "no functions" : $"{c.Strong} strong · {c.Moderate} moderate · {c.Inferred} inferred · {c.AnyMembership} any");
        }).ToList();
        // Subsystems that exist in the database but were removed from the rules are still shown.
        rows.AddRange(counts.Where(c => _rules.Subsystems.All(r => r.Id != c.SubsystemId))
            .Select(c => new SubsystemRow(c.SubsystemId, c.SubsystemId, "(not in the current rules; re-run classification)", c.PrimaryTotal,
                $"{c.Strong} strong · {c.Moderate} moderate · {c.Inferred} inferred")));
        SubsystemList.ItemsSource = rows;
        SubsystemList.SelectedItem = rows.FirstOrDefault(r => r.Id == selected) ?? rows.FirstOrDefault();
    }

    private void Filter_Changed(object sender, RoutedEventArgs e)
    {
        if (IsLoaded) _ = LoadMembersAsync();
    }

    private void SubsystemList_SelectionChanged(object sender, SelectionChangedEventArgs e) => _ = LoadMembersAsync();

    private async Task LoadMembersAsync()
    {
        var db = Db;
        if (db is null || SubsystemList.SelectedItem is not SubsystemRow row) return;
        var primaryOnly = PrimaryOnlyCheck.IsChecked == true;
        var inferred = InferredCheck.IsChecked == true;
        var version = ++_version;
        var members = await Task.Run(() => db.GetSubsystemMembers(row.Id, primaryOnly, inferred));
        if (version != _version) return;
        MemberList.ItemsSource = members;
        MembersHeader.Text = $"{row.Name.ToUpperInvariant()} · {members.Count:N0} FUNCTION(S)" + (members.Count >= 5000 ? " (first 5,000 by score)" : "");
        EvidenceList.ItemsSource = null;
        EvidenceHeader.Text = "EVIDENCE";
        ExplorerButton.IsEnabled = GraphButton.IsEnabled = XrefButton.IsEnabled = false;
    }

    private void MemberList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (MemberList.SelectedItem is not SubsystemMember m) return;
        EvidenceList.ItemsSource = m.Evidence;
        EvidenceHeader.Text = $"EVIDENCE · {m.Function.DisplayName} · {m.Level}, score {m.Score}" + (m.IsPrimary ? "" : " (secondary)");
        ExplorerButton.IsEnabled = GraphButton.IsEnabled = XrefButton.IsEnabled = true;
    }

    private void MemberList_MouseDoubleClick(object sender, MouseButtonEventArgs e) => OpenExplorer_Click(sender, e);

    private void OpenExplorer_Click(object sender, RoutedEventArgs e)
    {
        if (MemberList.SelectedItem is SubsystemMember m) _state.RequestFunction(FunctionView.Explorer, m.Function.Id);
    }

    private void OpenGraph_Click(object sender, RoutedEventArgs e)
    {
        if (MemberList.SelectedItem is SubsystemMember m) _state.RequestFunction(FunctionView.CallGraph, m.Function.Id);
    }

    private void OpenXrefs_Click(object sender, RoutedEventArgs e)
    {
        if (MemberList.SelectedItem is SubsystemMember m) _state.RequestFunction(FunctionView.CrossReferences, m.Function.Id);
    }

    private async void Run_Click(object sender, RoutedEventArgs e)
    {
        var db = Db;
        if (db is null || _running) return;
        SubsystemRuleSet rules;
        try
        {
            rules = SubsystemRuleSet.LoadOrDefault(_state.Workspace.SubsystemRulesPath);
        }
        catch (Exception ex) when (ex is InvalidDataException or System.Text.Json.JsonException or IOException)
        {
            MessageBox.Show("The rules file could not be used:\n\n" + ex.Message, "FERS", MessageBoxButton.OK, MessageBoxImage.Warning);
            return;
        }

        _running = true;
        RunButton.IsEnabled = false;
        var progress = new Progress<string>(stage => StatusBar.Text = "Classifying: " + stage + "…");
        try
        {
            var summary = await Task.Run(() => SubsystemClassifier.Run(db, rules, progress));
            StatusBar.Text = $"Classified in {summary.Duration.TotalSeconds:N1}s: {summary.FunctionsWithEvidence:N0} function(s) with direct evidence, " +
                             $"{summary.InferredFunctions:N0} inferred.";
            _state.NotifyClassificationChanged();
        }
        catch (Exception ex)
        {
            StatusBar.Text = "Classification failed: " + ex.Message;
        }
        finally
        {
            _running = false;
            RunButton.IsEnabled = true;
        }
    }

    private async void Export_Click(object sender, RoutedEventArgs e)
    {
        var db = Db;
        var profile = _state.CurrentProfile;
        if (db is null || profile is null || SubsystemList.ItemsSource is not IEnumerable<SubsystemRow> rows) return;
        var dialog = new SaveFileDialog { Filter = "Markdown (*.md)|*.md", FileName = $"engine-systems_{profile.Name}.md" };
        if (dialog.ShowDialog() != true) return;

        var primaryOnly = PrimaryOnlyCheck.IsChecked == true;
        var inferred = InferredCheck.IsChecked == true;
        var list = rows.ToList();
        var path = dialog.FileName;
        StatusBar.Text = "Exporting engine systems…";
        try
        {
            await Task.Run(() =>
            {
                var counts = db.GetSubsystemCounts().ToDictionary(c => c.SubsystemId);
                var sections = list.Select(r => new SubsystemSection(r.Id, r.Name, r.Description, counts.GetValueOrDefault(r.Id),
                    db.GetSubsystemMembers(r.Id, primaryOnly, inferred, EngineSystemsReport.DefaultMembersPerSubsystem))).ToList();
                File.WriteAllText(path, EngineSystemsReport.ToMarkdown(profile.Label, sections, primaryOnly, inferred,
                    EngineSystemsReport.DefaultMembersPerSubsystem, db.GetMeta("classified_utc")));
            });
            StatusBar.Text = $"Saved {path}.";
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            StatusBar.Text = "Export failed: " + ex.Message;
        }
    }

    private void EditRules_Click(object sender, RoutedEventArgs e)
    {
        var workspace = _state.Workspace;
        var path = workspace.SubsystemRulesPath;
        if (!File.Exists(path))
        {
            workspace.EnsureCreated();
            File.WriteAllText(path, SubsystemRuleSet.DefaultJson());
        }
        try
        {
            Process.Start(new ProcessStartInfo { FileName = path, UseShellExecute = true });
        }
        catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or InvalidOperationException)
        {
            Process.Start(new ProcessStartInfo { FileName = "notepad.exe", Arguments = "\"" + path + "\"", UseShellExecute = true });
        }
        StatusBar.Text = $"Editing {path}. Save it, then click “Re-run classification”.";
    }
}
