using System.Windows;
using System.Windows.Input;
using System.Windows.Media;

namespace ClipFitter.Ui;

/// <summary>
/// The trim bar, drawn like the player's seek bar: the selection is filled in, with a handle at
/// each end. Press near one and drag to move it.
/// </summary>
public class Timeline : FrameworkElement
{
    const double BarHeight = 25, Radius = ScrubBar.HandleRadius;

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

    /// <summary>
    /// The x position of a fraction of the video. Each end leaves room for a handle, because the
    /// handles sit outside the selection: they stay apart however short it is.
    /// </summary>
    public double XOf(double fraction) => 2 * Radius + fraction * Math.Max(1, ActualWidth - 4 * Radius);

    public double FractionAt(double x) => Math.Clamp((x - XOf(0)) / (XOf(1) - XOf(0)), 0, 1);

    protected override Size MeasureOverride(Size available) => new(0, BarHeight);

    protected override void OnRender(DrawingContext dc)
    {
        dc.DrawRectangle(Brushes.Transparent, null, new Rect(RenderSize));
        var middle = ActualHeight / 2;
        ScrubBar.DrawLine(dc, Palette.Frame, 0, ActualWidth, middle);
        if (!hasVideo)
            return;

        var (left, right) = (XOf(first) - Radius, XOf(last) + Radius);     // the handles' centres
        ScrubBar.DrawLine(dc, Palette.Accent, left, right, middle);
        ScrubBar.DrawHandle(dc, Palette.Start, left, middle);
        ScrubBar.DrawHandle(dc, Palette.End, right, middle);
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
