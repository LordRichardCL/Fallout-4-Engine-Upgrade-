using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using FERS.Core.Export;
using Microsoft.Win32;

namespace FERS.App;

/// <summary>
/// Adds a right-click menu to every list and table in FERS: copy all or selected rows (Markdown, or TSV for spreadsheets)
/// and export all rows to a .md, .tsv or .csv file. The rows are exported in the order shown, with the text shown.
/// </summary>
public static class ListExport
{
    private const int LargeTable = 20000;

    public static void Register()
    {
        EventManager.RegisterClassHandler(typeof(ListBox), FrameworkElement.LoadedEvent, new RoutedEventHandler(OnLoaded));
        // Fallback: attach the menu at the first right-click too, in case the list was never reported as loaded.
        EventManager.RegisterClassHandler(typeof(ListBox), UIElement.PreviewMouseRightButtonDownEvent, new MouseButtonEventHandler((s, _) => OnLoaded(s, null)));
    }

    private static void OnLoaded(object sender, RoutedEventArgs? e)
    {
        if (sender is not ListBox list || list.ContextMenu is not null) return;
        var menu = new ContextMenu();
        menu.Items.Add(Item("Copy all rows (Markdown)", () => Copy(list, false, TableFormat.Markdown)));
        menu.Items.Add(Item("Copy all rows (TSV, for spreadsheets)", () => Copy(list, false, TableFormat.Tsv)));
        menu.Items.Add(Item("Copy selected rows (Markdown)", () => Copy(list, true, TableFormat.Markdown)));
        menu.Items.Add(new Separator());
        menu.Items.Add(Item("Export all rows…", () => Export(list)));
        list.ContextMenu = menu;
    }

    private static MenuItem Item(string header, Action action)
    {
        var item = new MenuItem { Header = header };
        item.Click += (_, _) =>
        {
            try { action(); }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.Runtime.InteropServices.ExternalException)
            {
                MessageBox.Show("The export failed:\n\n" + ex.Message, "FERS", MessageBoxButton.OK, MessageBoxImage.Warning);
            }
        };
        return item;
    }

    private static void Copy(ListBox list, bool selectedOnly, TableFormat format)
    {
        var table = Extract(list, selectedOnly);
        if (table is null) return;
        Clipboard.SetText(TableExport.Format(Title(list), table.Value.Headers, table.Value.Rows, format));
    }

    private static void Export(ListBox list) => ExportToFile(list, null, null);

    /// <summary>
    /// Saves every row of <paramref name="list"/> to a file the user picks: .txt (tab-separated text, the default),
    /// .md, .tsv or .csv. Used by the right-click menu and by the views' Export buttons. Returns the path, or null.
    /// </summary>
    public static string? ExportToFile(ListBox list, string? title, string? fileName)
    {
        var dialog = new SaveFileDialog
        {
            Filter = "Text, tab-separated (*.txt)|*.txt|Markdown (*.md)|*.md|Tab-separated (*.tsv)|*.tsv|CSV (*.csv)|*.csv",
            FileName = SafeFileName(fileName ?? (string.IsNullOrEmpty(list.Name) ? "fers-table" : list.Name)) + ".txt"
        };
        if (dialog.ShowDialog() != true) return null;
        var table = Extract(list, false);
        if (table is null) return null;
        try
        {
            File.WriteAllText(dialog.FileName,
                TableExport.Format(title ?? Title(list), table.Value.Headers, table.Value.Rows, TableExport.FromExtension(dialog.FileName)));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            MessageBox.Show("The export failed:\n\n" + ex.Message, "FERS", MessageBoxButton.OK, MessageBoxImage.Warning);
            return null;
        }
        return dialog.FileName;
    }

    private static string SafeFileName(string name)
    {
        foreach (var c in Path.GetInvalidFileNameChars()) name = name.Replace(c, '_');
        return name;
    }

    private static string Title(ListBox list)
    {
        var view = FindAncestor<UserControl>(list)?.GetType().Name.Replace("View", "");
        return string.Join(" · ", new[] { view, list.Name }.Where(s => !string.IsNullOrEmpty(s)));
    }

    private static (IReadOnlyList<string> Headers, List<IReadOnlyList<string>> Rows)? Extract(ListBox list, bool selectedOnly)
    {
        var items = (selectedOnly ? list.SelectedItems.Cast<object>() : list.Items.Cast<object>()).ToList();
        if (items.Count == 0)
        {
            MessageBox.Show(selectedOnly ? "No rows are selected." : "The list is empty.", "FERS");
            return null;
        }
        if (items.Count > LargeTable &&
            MessageBox.Show($"This list has {items.Count:N0} rows, which can take a while to export. Continue?", "FERS",
                MessageBoxButton.YesNo, MessageBoxImage.Question) != MessageBoxResult.Yes)
            return null;

        if (list is ListView { View: GridView grid })
        {
            var columns = grid.Columns.ToList();
            var headers = columns.Select(HeaderText).ToList();
            var rows = items.Select(item => (IReadOnlyList<string>)columns.Select(c => CellText(c, item)).ToList()).ToList();
            return (headers, rows);
        }
        // A plain list: one column with the text its item template shows.
        return (new[] { "Item" }, items.Select(item => (IReadOnlyList<string>)new[] { TemplateText(list.ItemTemplate, item) }).ToList());
    }

    private static string HeaderText(GridViewColumn column) => column.Header switch
    {
        string s => s,
        GridViewColumnHeader h => h.Content?.ToString() ?? "",
        null => "",
        var other => other.ToString() ?? ""
    };

    private static string CellText(GridViewColumn column, object item)
    {
        if (column.DisplayMemberBinding is BindingBase binding) return Evaluate(binding, item);
        return TemplateText(column.CellTemplate, item);
    }

    private static string Evaluate(BindingBase binding, object item)
    {
        var probe = new TextBlock { DataContext = item };
        BindingOperations.SetBinding(probe, TextBlock.TextProperty, binding);
        var text = probe.Text ?? "";
        BindingOperations.ClearBinding(probe, TextBlock.TextProperty);
        return text;
    }

    /// <summary>
    /// The text a data template shows for an item: its text blocks, in order, joined by spaces. Loading can fail on
    /// resources that only resolve inside the view; such cells fall back to the item's own text.
    /// </summary>
    private static string TemplateText(DataTemplate? template, object item)
    {
        if (template is null) return item?.ToString() ?? "";
        try
        {
            if (template.LoadContent() is not FrameworkElement root) return "";
            var parts = new List<string>();
            Collect(root, item, parts);
            return string.Join(" ", parts);
        }
        catch (Exception ex) when (ex is InvalidOperationException or System.Windows.Markup.XamlParseException or ResourceReferenceKeyNotFoundException)
        {
            return "";
        }
    }

    /// <summary>
    /// The text of each text block in a template, in order. A bound Text is evaluated directly against the item
    /// (template content outside a live list does not always bind by itself); a fixed Text is used as written.
    /// </summary>
    private static void Collect(DependencyObject node, object item, List<string> parts)
    {
        if (node is TextBlock block)
        {
            var text = BindingOperations.GetBindingBase(block, TextBlock.TextProperty) is { } binding ? Evaluate(binding, item) : block.Text;
            if (!string.IsNullOrWhiteSpace(text)) parts.Add(text.Trim());
        }
        foreach (var child in LogicalTreeHelper.GetChildren(node).OfType<DependencyObject>()) Collect(child, item, parts);
    }

    private static T? FindAncestor<T>(DependencyObject? node) where T : DependencyObject
    {
        while (node is not null and not T) node = System.Windows.Media.VisualTreeHelper.GetParent(node) ?? LogicalTreeHelper.GetParent(node);
        return node as T;
    }
}
