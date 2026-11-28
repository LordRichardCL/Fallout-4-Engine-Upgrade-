using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using FERS.Core.Graphs;

namespace FERS.App.Controls;

public sealed record GraphNodeVisual(long Id, FrameworkElement Content, int? Layer, Brush Border, double BorderThickness,
    Brush Background, string? ToolTip = null);

public sealed record GraphEdgeVisual(long From, long To, Brush Stroke, double Thickness = 1.3, string? ToolTip = null);

/// <summary>
/// Zoomable, pannable canvas that lays out and draws a directed graph with <see cref="LayeredLayout"/>.
/// Drag the background to pan, Ctrl+wheel to zoom, click a node to select it, double-click to open it.
/// </summary>
public sealed class GraphCanvas : UserControl
{
    private static readonly Brush SelectionBrush = Frozen(Color.FromRgb(0xE3, 0xB3, 0x5A));

    private readonly ScrollViewer _scroll;
    private readonly Canvas _canvas;
    private readonly ScaleTransform _scale = new(1, 1);
    private readonly Dictionary<long, (Border Border, GraphNodeVisual Visual)> _nodes = new();
    private Point? _panStart;
    private Point _panOrigin;
    private long? _selected;

    public GraphCanvas()
    {
        _canvas = new Canvas { Background = (Brush)Application.Current.FindResource("CodeBrush"), ClipToBounds = true };
        var zoomHost = new Border { Child = _canvas, LayoutTransform = _scale };
        _scroll = new ScrollViewer
        {
            Content = zoomHost,
            HorizontalScrollBarVisibility = ScrollBarVisibility.Auto,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
            Background = (Brush)Application.Current.FindResource("CodeBrush")
        };
        Content = _scroll;

        _scroll.PreviewMouseWheel += OnWheel;
        _canvas.MouseLeftButtonDown += OnBackgroundDown;
        _canvas.MouseMove += OnBackgroundMove;
        _canvas.MouseLeftButtonUp += (_, _) => { _panStart = null; _canvas.ReleaseMouseCapture(); };
    }

    public event Action<long>? NodeClicked;
    public event Action<long>? NodeDoubleClicked;

    public LayoutResult? Layout { get; private set; }

    public double Zoom
    {
        get => _scale.ScaleX;
        set
        {
            var z = Math.Clamp(value, 0.1, 3.0);
            _scale.ScaleX = _scale.ScaleY = z;
            ZoomChanged?.Invoke(z);
        }
    }

    public event Action<double>? ZoomChanged;

    public void Clear()
    {
        _canvas.Children.Clear();
        _nodes.Clear();
        Layout = null;
        _selected = null;
        _canvas.Width = _canvas.Height = 0;
    }

    private int _renderVersion;

    /// <summary>Measures the node visuals, computes the layout on a worker thread, then draws.</summary>
    public async Task RenderAsync(IReadOnlyList<GraphNodeVisual> nodes, IReadOnlyList<GraphEdgeVisual> edges, long? rootId,
        LayoutOptions? options = null)
    {
        Clear();
        var version = ++_renderVersion;
        var inputs = new List<LayoutNodeInput>();
        foreach (var n in nodes)
        {
            var border = new Border
            {
                Child = n.Content,
                Background = n.Background,
                BorderBrush = n.Border,
                BorderThickness = new Thickness(n.BorderThickness),
                CornerRadius = new CornerRadius(4),
                Padding = new Thickness(8, 5, 8, 5),
                Cursor = Cursors.Hand,
                ToolTip = n.ToolTip,
                Tag = n.Id
            };
            border.MouseLeftButtonDown += OnNodeDown;
            border.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
            inputs.Add(new LayoutNodeInput(n.Id, Math.Ceiling(border.DesiredSize.Width), Math.Ceiling(border.DesiredSize.Height), n.Layer));
            _nodes[n.Id] = (border, n);
        }

        var edgeStyles = edges.GroupBy(e => (e.From, e.To)).ToDictionary(g => g.Key, g => g.First());
        var layoutEdges = edgeStyles.Keys.Select(k => new LayoutEdgeInput(k.From, k.To)).ToList();
        var layout = await Task.Run(() => LayeredLayout.Compute(inputs, layoutEdges, options, rootId));
        if (version != _renderVersion) return; // superseded by a newer render
        Layout = layout;
        _canvas.Width = Layout.Width;
        _canvas.Height = Layout.Height;

        foreach (var e in Layout.Edges)
            DrawEdge(e, edgeStyles[(e.From, e.To)]);

        foreach (var (id, (border, _)) in _nodes)
        {
            var placed = Layout.Nodes[id];
            border.Width = placed.Width;
            border.Height = placed.Height;
            Canvas.SetLeft(border, placed.X);
            Canvas.SetTop(border, placed.Y);
            _canvas.Children.Add(border);
        }
    }

    private void DrawEdge(LayoutEdge edge, GraphEdgeVisual style)
    {
        var points = edge.Points.Select(p => new Point(p.X, p.Y)).ToList();
        if (points.Count < 2) return;

        // Shorten the last segment so the arrowhead tip lands on the node border.
        var tip = points[^1];
        var before = points[^2];
        var dir = tip - before;
        if (dir.Length < 0.01) return;
        dir.Normalize();
        const double arrow = 8;
        points[^1] = tip - dir * (arrow * 0.8);

        var figure = new PathFigure { StartPoint = points[0], IsFilled = false };
        figure.Segments.Add(new PolyLineSegment(points.Skip(1), true));
        var path = new System.Windows.Shapes.Path
        {
            Data = new PathGeometry(new[] { figure }),
            Stroke = style.Stroke,
            StrokeThickness = style.Thickness,
            StrokeLineJoin = PenLineJoin.Round,
            ToolTip = style.ToolTip,
            SnapsToDevicePixels = true
        };
        if (edge.IsBackEdge) path.StrokeDashArray = new DoubleCollection { 4, 3 };
        _canvas.Children.Add(path);

        var normal = new Vector(-dir.Y, dir.X);
        var head = new Polygon
        {
            Points = new PointCollection { tip, tip - dir * arrow + normal * (arrow / 2), tip - dir * arrow - normal * (arrow / 2) },
            Fill = style.Stroke
        };
        _canvas.Children.Add(head);
    }

    public void Select(long id, bool scrollIntoView)
    {
        if (_selected is { } old && _nodes.TryGetValue(old, out var prev))
        {
            prev.Border.BorderBrush = prev.Visual.Border;
            prev.Border.BorderThickness = new Thickness(prev.Visual.BorderThickness);
        }
        _selected = id;
        if (!_nodes.TryGetValue(id, out var node)) return;
        node.Border.BorderBrush = SelectionBrush;
        node.Border.BorderThickness = new Thickness(2.5);
        if (scrollIntoView) CenterOn(id);
    }

    public void CenterOn(long id)
    {
        if (Layout is null || !Layout.Nodes.TryGetValue(id, out var n)) return;
        _scroll.UpdateLayout();
        _scroll.ScrollToHorizontalOffset(n.CenterX * Zoom - _scroll.ViewportWidth / 2);
        _scroll.ScrollToVerticalOffset(n.CenterY * Zoom - _scroll.ViewportHeight / 2);
    }

    public void FitToView()
    {
        if (Layout is null || Layout.Width <= 0 || Layout.Height <= 0) return;
        _scroll.UpdateLayout();
        var w = Math.Max(100, _scroll.ViewportWidth > 0 ? _scroll.ViewportWidth : ActualWidth);
        var h = Math.Max(100, _scroll.ViewportHeight > 0 ? _scroll.ViewportHeight : ActualHeight);
        Zoom = Math.Min(1.0, Math.Min(w / Layout.Width, h / Layout.Height) * 0.97);
    }

    /// <summary>Saves the whole graph at 100% (reduced if it would exceed ~80 megapixels).</summary>
    public void ExportPng(string path)
    {
        if (Layout is null) return;
        var scale = Math.Min(1.0, Math.Sqrt(80_000_000 / Math.Max(1, Layout.Width * Layout.Height)));
        var width = (int)Math.Ceiling(Layout.Width * scale);
        var height = (int)Math.Ceiling(Layout.Height * scale);
        var bitmap = new RenderTargetBitmap(width, height, 96 * scale, 96 * scale, PixelFormats.Pbgra32);
        bitmap.Render(_canvas);
        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(bitmap));
        using var stream = File.Create(path);
        encoder.Save(stream);
    }

    private void OnNodeDown(object sender, MouseButtonEventArgs e)
    {
        if (sender is not Border { Tag: long id }) return;
        e.Handled = true;
        if (e.ClickCount >= 2) NodeDoubleClicked?.Invoke(id);
        else
        {
            Select(id, scrollIntoView: false);
            NodeClicked?.Invoke(id);
        }
    }

    private void OnWheel(object sender, MouseWheelEventArgs e)
    {
        if (Keyboard.Modifiers != ModifierKeys.Control) return;
        Zoom *= e.Delta > 0 ? 1.15 : 1 / 1.15;
        e.Handled = true;
    }

    private void OnBackgroundDown(object sender, MouseButtonEventArgs e)
    {
        if (!ReferenceEquals(e.OriginalSource, _canvas)) return;
        _panStart = e.GetPosition(_scroll);
        _panOrigin = new Point(_scroll.HorizontalOffset, _scroll.VerticalOffset);
        _canvas.CaptureMouse();
        Cursor = Cursors.SizeAll;
        e.Handled = true;
    }

    private void OnBackgroundMove(object sender, MouseEventArgs e)
    {
        if (_panStart is not { } start || e.LeftButton != MouseButtonState.Pressed)
        {
            if (_panStart is not null) { _panStart = null; _canvas.ReleaseMouseCapture(); }
            Cursor = null;
            return;
        }
        var now = e.GetPosition(_scroll);
        _scroll.ScrollToHorizontalOffset(_panOrigin.X - (now.X - start.X));
        _scroll.ScrollToVerticalOffset(_panOrigin.Y - (now.Y - start.Y));
    }

    private static Brush Frozen(Color c)
    {
        var b = new SolidColorBrush(c);
        b.Freeze();
        return b;
    }
}
