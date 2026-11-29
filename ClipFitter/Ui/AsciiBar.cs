using System.Windows;
using System.Windows.Media;

namespace ClipFitter.Ui;

/// <summary>
/// A bar drawn as <c>[######.........]</c> that fills its width.
/// Used for encoding progress, with a percentage.
/// </summary>
public class AsciiBar : FrameworkElement
{
    double value;

    /// <summary>Show the percentage after the bar.</summary>
    public bool ShowPercent { get; set; }

    public AsciiBar() => IsEnabledChanged += (_, _) => InvalidateVisual();

    /// <summary>How full the bar is, from 0 to 1.</summary>
    public double Value
    {
        get => value;
        set
        {
            this.value = Math.Clamp(value, 0, 1);
            InvalidateVisual();
        }
    }

    static Size Cell => Palette.Cell(Palette.BodySize);

    int Cells => Math.Max(10, (int)(ActualWidth / Cell.Width) - 2 - (ShowPercent ? 5 : 0));

    protected override Size MeasureOverride(Size available) => new(Cell.Width * 20, Cell.Height);

    protected override void OnRender(DrawingContext dc)
    {
        dc.DrawRectangle(Brushes.Transparent, null, new Rect(RenderSize));
        var dip = VisualTreeHelper.GetDpi(this).PixelsPerDip;
        var cells = Cells;
        var done = (int)Math.Round(value * cells);
        var x = 0.0;
        void Put(string text, Brush brush)
        {
            var formatted = Palette.Format(text, Palette.BodySize, brush, null, dip);
            dc.DrawText(formatted, new Point(x, 0));
            x += formatted.WidthIncludingTrailingWhitespace;
        }
        Put("[", Palette.Label);
        Put(new string('#', done), IsEnabled ? Palette.Accent : Palette.Disabled);
        Put(new string('.', cells - done), Palette.Frame);
        Put("]", Palette.Label);
        if (ShowPercent)
            Put($" {value * 100,3:0}%", Palette.Text);
    }
}
