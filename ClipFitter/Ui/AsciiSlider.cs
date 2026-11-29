using System.Windows;
using System.Windows.Input;
using System.Windows.Media;

namespace ClipFitter.Ui;

/// <summary>
/// A volume slider drawn as <c>[=====|.........] 100%</c>, from 0 to 300 % in steps of 5.
/// Click or drag to set it; double-click to go back to 100 %.
/// </summary>
public class AsciiSlider : FrameworkElement
{
    const int Cells = 30;
    const int Top = 300;

    int percent = 100;

    /// <summary>Raised when the user changes the value; the argument is the volume (1 = 100 %).</summary>
    public event Action<double>? Changed;

    public AsciiSlider()
    {
        Cursor = Cursors.Hand;
        IsEnabledChanged += (_, _) => InvalidateVisual();
    }

    public int Percent
    {
        get => percent;
        set
        {
            percent = Math.Clamp(value, 0, Top);
            InvalidateVisual();
        }
    }

    /// <summary>The user moves the volume up or down by this many percent.</summary>
    public void Nudge(int change) => SetFromUser(percent + change);

    static Size Cell => Palette.Cell(Palette.BodySize);

    protected override Size MeasureOverride(Size available) =>
        new(Cell.Width * (Cells + 8), Cell.Height);

    protected override void OnRender(DrawingContext dc)
    {
        dc.DrawRectangle(Brushes.Transparent, null, new Rect(RenderSize));  // whole area takes clicks
        var dip = VisualTreeHelper.GetDpi(this).PixelsPerDip;
        var position = (int)Math.Round(percent / (double)Top * Cells);
        var on = IsEnabled;
        var x = 0.0;
        void Put(string text, Brush brush, FontWeight? weight = null)
        {
            var formatted = Palette.Format(text, Palette.BodySize, brush, weight, dip);
            dc.DrawText(formatted, new Point(x, 0));
            x += formatted.WidthIncludingTrailingWhitespace;
        }
        Put("[", on ? Palette.Label : Palette.Disabled);
        Put(new string('=', position), on ? Palette.Text : Palette.Disabled);
        Put("|", on ? Palette.Accent : Palette.Disabled, FontWeights.Bold);
        Put(new string('.', Cells - position), on ? Palette.Frame : Palette.Disabled);
        Put("] ", on ? Palette.Label : Palette.Disabled);
        Put($"{percent,3}%", on ? Palette.Text : Palette.Disabled, FontWeights.Bold);
    }

    void SetFromUser(int value)
    {
        value = Math.Clamp(value, 0, Top);
        if (!IsEnabled || value == percent)
            return;
        Percent = value;
        Changed?.Invoke(value / 100.0);
    }

    void SetFromPointer(MouseEventArgs e)
    {
        var cell = Cell.Width;
        var fraction = (e.GetPosition(this).X - cell * 1.5) / (cell * Cells);
        SetFromUser((int)Math.Round(fraction * Top / 5) * 5);
    }

    protected override void OnMouseLeftButtonDown(MouseButtonEventArgs e)
    {
        if (e.ClickCount == 2)
        {
            SetFromUser(100);
            return;
        }
        CaptureMouse();
        SetFromPointer(e);
        e.Handled = true;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        if (IsMouseCaptured)
            SetFromPointer(e);
    }

    protected override void OnMouseLeftButtonUp(MouseButtonEventArgs e) => ReleaseMouseCapture();
}
