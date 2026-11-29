using System.Windows;
using System.Windows.Input;
using System.Windows.Media;

namespace ClipFitter.Ui;

/// <summary>The preview player's seek bar: a rounded track with a round handle, clicked or dragged.</summary>
public class ScrubBar : FrameworkElement
{
    const double BarHeight = 16, TrackHeight = 6;

    /// <summary>Size of the round handles, here and on the trim bar.</summary>
    public const double HandleRadius = 7;

    double value;

    /// <summary>Fraction under the pointer, while pressed (Done = false) and on release (Done = true).</summary>
    public event Action<double, bool>? Scrub;

    /// <summary>The position, from 0 to 1.</summary>
    public double Value
    {
        get => value;
        set
        {
            this.value = Math.Clamp(value, 0, 1);
            InvalidateVisual();
        }
    }

    /// <summary>How far the handle's centre can travel; it stays inside the bar at both ends.</summary>
    double Travel => Math.Max(1, ActualWidth - 2 * HandleRadius);

    protected override Size MeasureOverride(Size available) => new(100, BarHeight);

    protected override void OnRender(DrawingContext dc)
    {
        dc.DrawRectangle(Brushes.Transparent, null, new Rect(RenderSize));     // clickable over its whole height
        var middle = BarHeight / 2;
        var handle = HandleRadius + value * Travel;
        DrawLine(dc, Palette.Frame, 0, ActualWidth, middle);
        DrawLine(dc, Palette.Accent, 0, handle, middle);
        DrawHandle(dc, Palette.Accent, handle, middle);
    }

    /// <summary>A stretch of the track, with rounded ends.</summary>
    public static void DrawLine(DrawingContext dc, Brush brush, double from, double to, double middle) =>
        dc.DrawRoundedRectangle(brush, null, new Rect(from, middle - TrackHeight / 2, Math.Max(0, to - from), TrackHeight),
            TrackHeight / 2, TrackHeight / 2);

    public static void DrawHandle(DrawingContext dc, Brush brush, double x, double middle) =>
        dc.DrawEllipse(brush, null, new Point(x, middle), HandleRadius, HandleRadius);

    double FractionAt(MouseEventArgs e) => Math.Clamp((e.GetPosition(this).X - HandleRadius) / Travel, 0, 1);

    protected override void OnMouseLeftButtonDown(MouseButtonEventArgs e)
    {
        CaptureMouse();
        Scrub?.Invoke(FractionAt(e), false);
        e.Handled = true;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        if (IsMouseCaptured)
            Scrub?.Invoke(FractionAt(e), false);
    }

    protected override void OnMouseLeftButtonUp(MouseButtonEventArgs e)
    {
        if (!IsMouseCaptured)
            return;
        ReleaseMouseCapture();
        Scrub?.Invoke(FractionAt(e), true);
    }
}
