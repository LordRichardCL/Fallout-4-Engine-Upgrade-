using System.Windows;
using System.Windows.Controls;
using FERS.App.Views;

namespace FERS.App;

public partial class MainWindow : Window
{
    private readonly AppState _state = new();
    private AnalysisView? _analysis;
    private FunctionExplorerView? _explorer;

    public MainWindow()
    {
        InitializeComponent();
        _state.OpenProfileRequested += profile =>
        {
            NavFunctions.IsChecked = true;
            Explorer.OpenProfile(profile);
        };
        ShowAnalysis();
        Closing += (_, _) => _state.Settings.Save();
    }

    private AnalysisView Analysis => _analysis ??= new AnalysisView(_state);
    private FunctionExplorerView Explorer => _explorer ??= new FunctionExplorerView(_state);

    private void ShowAnalysis()
    {
        if (ContentHost is not null) ContentHost.Content = Analysis;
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
        }
    }
}
