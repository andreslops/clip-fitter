using System.Windows;
using System.Windows.Input;
using System.Windows.Media;

namespace ClipFitter.Ui;

/// <summary>
/// The trim bar: <c>----[########]------</c>. The [ and ] handles mark the selection;
/// press near one and drag to move it.
/// </summary>
public class Timeline : FrameworkElement
{
    const double TextSize = Palette.FieldSize;
    double first = 1, last;     // selection as fractions of the video; first > last = nothing to show
    bool hasVideo;

    /// <summary>The user pressed at a fraction of the video; the argument picks the handle.</summary>
    public event Action<double>? Pressed;

    /// <summary>The user dragged to a fraction of the video.</summary>
    public event Action<double>? Dragged;

    public Timeline()
    {
        Cursor = Cursors.Hand;
        Focusable = true;
        FocusVisualStyle = null;
    }

    public void Show(double firstFraction, double lastFraction)
    {
        (first, last, hasVideo) = (firstFraction, lastFraction, true);
        InvalidateVisual();
    }

    public void Clear()
    {
        (first, last, hasVideo) = (1, 0, false);
        InvalidateVisual();
    }

    static Size Cell => Palette.Cell(TextSize, FontWeights.Bold);

    int Count => Math.Max(1, (int)(ActualWidth / Cell.Width) - 2);

    /// <summary>The x position of a fraction of the video.</summary>
    public double XOf(double fraction) => Cell.Width + fraction * Count * Cell.Width;

    public double FractionAt(double x) => Math.Clamp((x - XOf(0)) / (XOf(1) - XOf(0)), 0, 1);

    protected override Size MeasureOverride(Size available) =>
        new(0, Cell.Height + 8);

    protected override void OnRender(DrawingContext dc)
    {
        dc.DrawRectangle(Brushes.Transparent, null, new Rect(RenderSize));
        var dip = VisualTreeHelper.GetDpi(this).PixelsPerDip;
        var cell = Cell;
        var top = (ActualHeight - cell.Height) / 2;
        var count = Count;

        for (var i = 0; i < count; i++)
        {
            var inside = first <= (i + 0.5) / count && (i + 0.5) / count <= last;
            var mark = Palette.Format(inside ? "#" : "-", TextSize, inside ? Palette.Text : Palette.Frame, FontWeights.Bold, dip);
            dc.DrawText(mark, new Point(cell.Width + i * cell.Width, top));
        }
        if (!hasVideo)
            return;

        // Handles: a coloured block with a dark bracket, [ to the left of the start, ] right of the end.
        foreach (var (x, text, brush, left) in new[] { (XOf(first), "[", Palette.Start, true), (XOf(last), "]", Palette.End, false) })
        {
            var box = new Rect(left ? x - cell.Width : x, 0, cell.Width, ActualHeight);
            dc.DrawRoundedRectangle(brush, null, box, 2, 2);
            dc.DrawText(Palette.Format(text, TextSize, Palette.Panel, FontWeights.Bold, dip), new Point(box.X, top));
        }
    }

    protected override void OnMouseLeftButtonDown(MouseButtonEventArgs e)
    {
        Focus();
        CaptureMouse();
        Pressed?.Invoke(FractionAt(e.GetPosition(this).X));
        e.Handled = true;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        if (IsMouseCaptured)
            Dragged?.Invoke(FractionAt(e.GetPosition(this).X));
    }

    protected override void OnMouseLeftButtonUp(MouseButtonEventArgs e) => ReleaseMouseCapture();
}
