using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using FERS.Core.Atlas;
using FERS.Core.Data;
using Microsoft.Win32;

namespace FERS.App.Views;

public partial class AtlasResearchView : UserControl
{
    private readonly AppState _state;
    private IReadOnlyList<AddressCheck> _checks = Array.Empty<AddressCheck>();
    private CancellationTokenSource? _scanCts;
    private FindingsResult? _findings;
    private CancellationTokenSource? _wCts;
    private WMeasurementResult? _wResult;

    public AtlasResearchView(AppState state)
    {
        _state = state;
        InitializeComponent();
        PatternLegend.ItemsSource = FormIdPatternFinder.Patterns;
        _state.ProfileChanged += () => Dispatcher.Invoke(OnProfileChanged);
        OnProfileChanged();
    }

    private FersDatabase? Db => _state.CurrentDatabase;

    private void OnProfileChanged()
    {
        var profile = _state.CurrentProfile;
        ProfileText.Text = profile?.Label ?? "";
        _checks = Array.Empty<AddressCheck>();
        CheckList.ItemsSource = null;
        CandidateList.ItemsSource = null;
        HitList.ItemsSource = null;
        ExportButton.IsEnabled = false;
        VerifySummary.Text = "";
        _findings = null;
        FindingsList.ItemsSource = null;
        // A search still running belongs to the previous profile: stop it so its result is never shown under this one.
        _scanCts?.Cancel();
        _wCts?.Cancel();
        _wResult = null;
        WTotalsList.ItemsSource = null;
        WCandidateList.ItemsSource = null;
        WExportButton.IsEnabled = false;
        WStatus.Text = "";
        ExportFindingsButton.IsEnabled = false;
        FindingsStatus.Text = "";
        SignatureResult.Text = "";
        ScanStatus.Text = Db is null ? "No analysed profile selected." : "Scan to rank functions that handle FormID plugin-index bits.";

        var runtime = AtlasAddressFile.NormalizeRuntime(profile?.FileVersion);
        RuntimeText.Text = profile is null
            ? "No profile selected."
            : runtime is null
                ? "This profile's executable has no version resource, so no Atlas entry can be matched to it."
                : $"Profile runtime {runtime} · SHA-256 {profile.Sha256}. Only entries for exactly this runtime are checked.";

        // Default to the repository's database for this runtime, if it can be found.
        if (runtime is not null && string.IsNullOrWhiteSpace(TsvPathBox.Text))
        {
            var dir = AtlasAddressFile.FindAddressDirectory(AppContext.BaseDirectory);
            var candidate = dir is null ? null : Path.Combine(dir, runtime + ".tsv");
            if (candidate is not null && File.Exists(candidate)) TsvPathBox.Text = candidate;
        }
    }

    // ------------------------------------------------------------------ address verification

    private void BrowseTsv_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFileDialog { Title = "Select an Atlas address database", Filter = "Atlas address database (*.tsv)|*.tsv|All files|*.*" };
        if (dialog.ShowDialog() == true) TsvPathBox.Text = dialog.FileName;
    }

    private async void Verify_Click(object sender, RoutedEventArgs e)
    {
        var db = Db;
        var profile = _state.CurrentProfile;
        if (db is null || profile is null) { VerifySummary.Text = "Select an analysed profile in the sidebar."; return; }
        var path = TsvPathBox.Text.Trim();
        if (!File.Exists(path)) { VerifySummary.Text = "Choose an Atlas address database (.tsv) first."; return; }

        VerifyButton.IsEnabled = false;
        VerifySummary.Text = "Checking…";
        try
        {
            var text = await File.ReadAllTextAsync(path);
            var (entries, errors) = AtlasAddressFile.Parse(text, Path.GetFileName(path));
            _checks = await Task.Run(() => AddressVerifier.Verify(db, entries, profile.FileVersion, profile.Sha256, profile.Name));
            CheckList.ItemsSource = _checks;
            var counts = _checks.GroupBy(c => c.Outcome).OrderBy(g => g.Key).Select(g => $"{g.Count()} {g.Key.ToString().ToLowerInvariant()}");
            var suggested = _checks.Count(c => c.SuggestedRow is not null);
            VerifySummary.Text = $"{_checks.Count} entr{(_checks.Count == 1 ? "y" : "ies")}: {string.Join(", ", counts)}. " +
                                 $"{suggested} documented entr{(suggested == 1 ? "y" : "ies")} can be suggested as located." +
                                 (errors.Count > 0 ? $"  {errors.Count} malformed line(s) ignored: {errors[0]}" : "");
            ExportButton.IsEnabled = suggested > 0;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            VerifySummary.Text = "Could not read the file: " + ex.Message;
        }
        finally
        {
            VerifyButton.IsEnabled = true;
        }
    }

    private void CheckList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (CheckList.SelectedItem is not AddressCheck c)
        {
            CheckDetail.Text = "";
            CheckExplorerButton.IsEnabled = CheckAssemblyButton.IsEnabled = false;
            return;
        }
        CheckDetail.Text = $"{c.Entry.Id} ({c.Entry.Kind} {c.Entry.RvaHex}, {c.DocumentedStatus}, confidence {c.Entry.Confidence})\n" +
                           $"Source: {c.Entry.Source}\nFERS: {c.Summary}" + (c.Cues.Count > 0 ? "\nCues: " + c.CuesText : "") +
                           (c.SuggestedRow is not null ? "\nSuggested: status 'located'" : "");
        CheckExplorerButton.IsEnabled = CheckAssemblyButton.IsEnabled = c.FunctionId is not null;
    }

    private void CheckList_MouseDoubleClick(object sender, MouseButtonEventArgs e) => CheckExplorer_Click(sender, e);

    private void CheckExplorer_Click(object sender, RoutedEventArgs e)
    {
        if (CheckList.SelectedItem is AddressCheck { FunctionId: { } id }) _state.RequestFunction(FunctionView.Explorer, id);
    }

    private void CheckAssembly_Click(object sender, RoutedEventArgs e)
    {
        if (CheckList.SelectedItem is AddressCheck { FunctionId: { } id }) _state.RequestFunction(FunctionView.Assembly, id);
    }

    private void Export_Click(object sender, RoutedEventArgs e)
    {
        var profile = _state.CurrentProfile;
        if (profile is null || _checks.Count == 0) return;
        var dialog = new SaveFileDialog
        {
            Filter = "Atlas address rows (*.tsv)|*.tsv",
            FileName = $"suggested-located_{profile.Name}.tsv"
        };
        if (dialog.ShowDialog() != true) return;
        File.WriteAllText(dialog.FileName, AddressVerifier.ToSuggestionFile(_checks, profile.Name));
        VerifySummary.Text = $"Saved {dialog.FileName}. Review it, then replace the matching 'documented' rows in the Atlas database.";
    }

    // ------------------------------------------------------------------ FormID patterns

    private async void Scan_Click(object sender, RoutedEventArgs e)
    {
        if (_scanCts is not null) { _scanCts.Cancel(); return; }
        var db = Db;
        if (db is null) return;
        var minimum = int.TryParse(MinScoreBox.Text, NumberStyles.Integer, CultureInfo.InvariantCulture, out var m) ? Math.Clamp(m, 1, 30) : 3;
        MinScoreBox.Text = minimum.ToString(CultureInfo.InvariantCulture);

        _scanCts = new CancellationTokenSource();
        ScanButton.Content = "Cancel";
        var token = _scanCts.Token;
        var progress = new Progress<int>(n => ScanStatus.Text = $"Scanning… {n:N0} functions");
        try
        {
            var result = await Task.Run(() => FormIdPatternFinder.Scan(db, minimum, 500, progress, token), token);
            CandidateList.ItemsSource = result.Candidates;
            HitList.ItemsSource = null;
            ScanStatus.Text = $"{result.Candidates.Count:N0} candidate function(s) with score ≥ {minimum} among {result.FunctionsScanned:N0} scanned" +
                              (result.Candidates.Count >= 500 ? " (top 500 shown)" : "") + ". Double-click to open.";
        }
        catch (OperationCanceledException)
        {
            ScanStatus.Text = "Scan cancelled.";
        }
        finally
        {
            _scanCts.Dispose();
            _scanCts = null;
            ScanButton.Content = "Scan all functions";
        }
    }

    private void CandidateList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (CandidateList.SelectedItem is not FormIdCandidate c) return;
        HitList.ItemsSource = c.Hits;
        HitsHeader.Text = $"MATCHING INSTRUCTIONS · {c.Name} · score {c.Score}";
    }

    private void CandidateList_MouseDoubleClick(object sender, MouseButtonEventArgs e)
    {
        if (CandidateList.SelectedItem is FormIdCandidate c) _state.RequestFunction(FunctionView.Explorer, c.FunctionId);
    }

    // ------------------------------------------------------------------ W measurement

    private async void WRun_Click(object sender, RoutedEventArgs e)
    {
        if (_wCts is not null) { _wCts.Cancel(); return; }
        var db = Db;
        if (db is null) return;
        _wCts = new CancellationTokenSource();
        WRunButton.Content = "Cancel";
        var token = _wCts.Token;
        var progress = new Progress<int>(n => WStatus.Text = $"Searching… {n:N0} functions");
        try
        {
            var result = await Task.Run(() => WMeasurement.Run(db, progress, token), token);
            _wResult = result;
            WTotalsList.ItemsSource = result.Totals;
            var candidates = result.IdHandlerCandidates();
            WCandidateList.ItemsSource = candidates;
            WCandidatesHeader.Text = $"ID-HANDLER CANDIDATES (2 OR MORE DISTINCT ID PATTERNS) · {candidates.Count:N0}";
            WExportButton.IsEnabled = true;
            WStatus.Text = $"{result.Functions.Count:N0} function(s) with a hit among {result.FunctionsScanned:N0} scanned. " +
                           "Export the report and send it for the W estimate.";
        }
        catch (OperationCanceledException)
        {
            WStatus.Text = "Cancelled.";
        }
        catch (Exception ex)
        {
            WStatus.Text = "The search failed: " + ex.Message;
        }
        finally
        {
            _wCts.Dispose();
            _wCts = null;
            WRunButton.Content = "Run all W searches";
        }
    }

    private void WExport_Click(object sender, RoutedEventArgs e)
    {
        var profile = _state.CurrentProfile;
        if (profile is null || _wResult is null) return;
        var dialog = new SaveFileDialog
        {
            Filter = "Text report (*.txt)|*.txt",
            FileName = $"w-measurement_{profile.Name}.txt"
        };
        if (dialog.ShowDialog() != true) return;
        try
        {
            File.WriteAllText(dialog.FileName, WMeasurement.Report(_wResult, profile.Name));
            WStatus.Text = $"Saved {dialog.FileName}.";
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            WStatus.Text = "Could not save the report: " + ex.Message;
        }
    }

    private void WCandidateList_MouseDoubleClick(object sender, MouseButtonEventArgs e)
    {
        if (WCandidateList.SelectedItem is WFunction f) _state.RequestFunction(FunctionView.Explorer, f.FunctionId);
    }

    // ------------------------------------------------------------------ findings export

    private async void PreviewFindings_Click(object sender, RoutedEventArgs e)
    {
        var db = Db;
        var profile = _state.CurrentProfile;
        if (db is null || profile is null) { FindingsStatus.Text = "Select an analysed profile in the sidebar."; return; }
        var options = new FindingsOptions
        {
            IncludeHypotheses = IncludeHypothesesCheck.IsChecked == true,
            IncludeSignatures = IncludeSignaturesCheck.IsChecked == true
        };
        PreviewButton.IsEnabled = false;
        var progress = new Progress<string>(stage => FindingsStatus.Text = stage + "…");
        try
        {
            _findings = await Task.Run(() => FindingsExporter.Collect(db, profile.FileVersion, profile.Sha256, profile.Name, options, progress));
            FindingsList.ItemsSource = _findings.Records;
            var located = _findings.Records.Count(r => r.AddressStatus == "located");
            var signed = _findings.Records.Count(r => r.BytePattern is not null);
            FindingsStatus.Text = $"{_findings.Records.Count} record(s): {located} address row(s) as 'located', {signed} unique signature(s)." +
                                  (_findings.Warnings.Count > 0 ? "  " + string.Join("  ", _findings.Warnings) : "");
            ExportFindingsButton.IsEnabled = _findings.Records.Count > 0;
        }
        catch (Exception ex)
        {
            FindingsStatus.Text = "Export preview failed: " + ex.Message;
        }
        finally
        {
            PreviewButton.IsEnabled = true;
        }
    }

    private void ExportFindings_Click(object sender, RoutedEventArgs e)
    {
        if (_findings is null) return;
        using var dialog = new System.Windows.Forms.FolderBrowserDialog
        {
            Description = "Choose a folder for the Atlas findings files",
            UseDescriptionForTitle = true
        };
        if (dialog.ShowDialog() != System.Windows.Forms.DialogResult.OK) return;
        var dir = dialog.SelectedPath;
        File.WriteAllText(Path.Combine(dir, "atlas-findings.md"), FindingsExporter.ToMarkdown(_findings));
        File.WriteAllText(Path.Combine(dir, "atlas-findings.json"), FindingsExporter.ToJson(_findings));
        File.WriteAllText(Path.Combine(dir, "addresses-located.tsv"), FindingsExporter.ToAddressRows(_findings));
        File.WriteAllText(Path.Combine(dir, "signatures.tsv"), FindingsExporter.ToSignatureRows(_findings));
        if (Db is { } db)
            File.WriteAllText(Path.Combine(dir, "hook-sites.md"),
                HookSiteAnalyzer.ToMarkdown(_findings.Records.Select(r => HookSiteAnalyzer.Analyze(db, r.FunctionId))));
        FindingsStatus.Text = $"Wrote atlas-findings.md, atlas-findings.json, addresses-located.tsv, signatures.tsv and hook-sites.md to {dir}. " +
                              "Review them before merging into docs/atlas and atlas/data.";
    }

    // ------------------------------------------------------------------ hook sites

    private void HookTargetBox_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter) HookSites_Click(sender, e);
    }

    private async void HookSites_Click(object sender, RoutedEventArgs e)
    {
        var db = Db;
        var text = HookTargetBox.Text.Trim();
        if (db is null || text.Length == 0) return;
        HookReportBox.Text = "Analysing…";
        try
        {
            var report = await Task.Run(() =>
            {
                var f = FunctionResolver.Resolve(db, text, FunctionResolver.ImageBase(db));
                return f is null ? null : HookSiteAnalyzer.Analyze(db, f.Id);
            });
            HookReportBox.Text = report is null ? $"\"{text}\" is not a function in this profile." : HookSiteAnalyzer.ToText(report);
        }
        catch (Exception ex)
        {
            HookReportBox.Text = "Analysis failed: " + ex.Message;
        }
    }

    private void CopyHookReport_Click(object sender, RoutedEventArgs e)
    {
        if (!string.IsNullOrEmpty(HookReportBox.Text)) Clipboard.SetText(HookReportBox.Text);
    }

    /// <summary>Lets other views open a function's hook-site report.</summary>
    public void ShowHookSites(string target)
    {
        HookTargetBox.Text = target;
        HookSites_Click(this, new RoutedEventArgs());
    }

    private void FindingsList_MouseDoubleClick(object sender, MouseButtonEventArgs e)
    {
        if (FindingsList.SelectedItem is FunctionRecord r) _state.RequestFunction(FunctionView.Explorer, r.FunctionId);
    }

    private async void Signature_Click(object sender, RoutedEventArgs e)
    {
        var db = Db;
        var text = SignatureTargetBox.Text.Trim();
        if (db is null || text.Length == 0) return;
        SignatureResult.Text = "Indexing code and searching…";
        try
        {
            var result = await Task.Run<(FunctionSummary? Function, ByteSignature? Signature)>(() =>
            {
                var f = FunctionResolver.Resolve(db, text, FunctionResolver.ImageBase(db));
                return f is null ? (null, null) : (f, SignatureGenerator.ForFunction(db, CodeIndex.Build(db), f.Id));
            });
            if (result.Function is null) { SignatureResult.Text = $"\"{text}\" is not a function in this profile."; return; }
            var sig = result.Signature!;
            SignatureResult.Text = $"{result.Function.DisplayName} {sig.EntryHex} (RVA {result.Function.RvaHex}): " +
                                   (sig.Unique ? $"unique, {sig.Length} bytes, {sig.Wildcards} wildcard(s)\n{sig.Pattern}"
                                               : $"{sig.Problem}\n{sig.Pattern}");
        }
        catch (Exception ex)
        {
            SignatureResult.Text = "Signature failed: " + ex.Message;
        }
    }

    private void HitList_MouseDoubleClick(object sender, MouseButtonEventArgs e)
    {
        if (CandidateList.SelectedItem is FormIdCandidate c && HitList.SelectedItem is PatternHit h)
            _state.RequestAssemblyAt(c.FunctionId, h.Address);
    }
}
