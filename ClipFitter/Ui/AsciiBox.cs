using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace ClipFitter.Ui;

/// <summary>
/// A panel framed with + - | characters:
/// <code>
/// +--[ TITLE  hint  marker ]-------+
/// |  content                        |
/// +---------------------------------+
/// </code>
/// The title is larger, bold and coloured so it stands out from the content.
/// </summary>
public class AsciiBox : Decorator
{
    public static readonly DependencyProperty TitleProperty = Register(nameof(Title), "");
    public static readonly DependencyProperty HintProperty = Register(nameof(Hint), "");
    public static readonly DependencyProperty MarkerProperty = Register(nameof(Marker), "");
    public static readonly DependencyProperty TitleBrushProperty = DependencyProperty.Register(
        nameof(TitleBrush), typeof(Brush), typeof(AsciiBox),
        new FrameworkPropertyMetadata(Palette.Heading, FrameworkPropertyMetadataOptions.AffectsRender));
    public static readonly DependencyProperty FillProperty = DependencyProperty.Register(
        nameof(Fill), typeof(Brush), typeof(AsciiBox),
        new FrameworkPropertyMetadata(null, FrameworkPropertyMetadataOptions.AffectsRender));

    static DependencyProperty Register(string name, string initial) => DependencyProperty.Register(
        name, typeof(string), typeof(AsciiBox),
        new FrameworkPropertyMetadata(initial, FrameworkPropertyMetadataOptions.AffectsRender));

    /// <summary>The panel's name, e.g. "AUDIO".</summary>
    public string Title { get => (string)GetValue(TitleProperty); set => SetValue(TitleProperty, value); }

    /// <summary>A short explanation shown after the title in a quieter colour.</summary>
    public string Hint { get => (string)GetValue(HintProperty); set => SetValue(HintProperty, value); }

    /// <summary>A highlighted note after the hint, e.g. "&lt;&lt; arrow keys".</summary>
    public string Marker { get => (string)GetValue(MarkerProperty); set => SetValue(MarkerProperty, value); }

    public Brush TitleBrush { get => (Brush)GetValue(TitleBrushProperty); set => SetValue(TitleBrushProperty, value); }

    /// <summary>Background inside the frame; leave empty where the frosted glass shows through.</summary>
    public Brush? Fill { get => (Brush?)GetValue(FillProperty); set => SetValue(FillProperty, value); }

    static Size FrameCell => Palette.Cell(Palette.BodySize);
    static double TopHeight => Palette.Cell(Palette.HeadingSize, FontWeights.Bold).Height + 2;

    /// <summary>Space between the frame and the content.</summary>
    Thickness Inner
    {
        get
        {
            var cell = FrameCell;
            return new Thickness(cell.Width * 2, TopHeight + 2, cell.Width * 2, cell.Height * 0.9);
        }
    }

    protected override Size MeasureOverride(Size available)
    {
        var inner = Inner;
        var room = new Size(
            Math.Max(0, available.Width - inner.Left - inner.Right),
            Math.Max(0, available.Height - inner.Top - inner.Bottom));
        var content = new Size();
        if (Child != null)
        {
            Child.Measure(room);
            content = Child.DesiredSize;
        }
        return new Size(content.Width + inner.Left + inner.Right, content.Height + inner.Top + inner.Bottom);
    }

    protected override Size ArrangeOverride(Size final)
    {
        var inner = Inner;
        Child?.Arrange(new Rect(inner.Left, inner.Top,
            Math.Max(0, final.Width - inner.Left - inner.Right),
            Math.Max(0, final.Height - inner.Top - inner.Bottom)));
        return final;
    }

    protected override void OnRender(DrawingContext dc)
    {
        var dip = VisualTreeHelper.GetDpi(this).PixelsPerDip;
        var cell = FrameCell;
        double width = ActualWidth, height = ActualHeight;
        if (Fill != null)
            dc.DrawRectangle(Fill, null, new Rect(0, 0, width, height));

        // Everything on the top line is centred on the same horizontal line.
        var middle = TopHeight / 2;
        var x = 0.0;
        void Put(string text, double size, Brush brush, FontWeight? weight = null)
        {
            var formatted = Palette.Format(text, size, brush, weight, dip);
            dc.DrawText(formatted, new Point(x, middle - formatted.Height / 2));
            x += formatted.WidthIncludingTrailingWhitespace;
        }
        string Dashes(double from, double to) => new('-', Math.Max(0, (int)((to - from) / cell.Width)));

        Put("+--[ ", Palette.BodySize, Palette.Frame);
        Put(Title, Palette.HeadingSize, TitleBrush, FontWeights.Bold);
        if (Hint.Length > 0)
            Put("  " + Hint, Palette.SmallSize, Palette.Hint);
        if (Marker.Length > 0)
            Put("  " + Marker, Palette.SmallSize, Palette.Warn, FontWeights.Bold);
        Put(" ]", Palette.BodySize, Palette.Frame);
        Put(Dashes(x, width - cell.Width), Palette.BodySize, Palette.Frame);
        x = width - cell.Width;
        Put("+", Palette.BodySize, Palette.Frame);

        // Sides, one | per text line, down to the bottom line.
        var bottom = height - cell.Height;
        for (var y = TopHeight; y < bottom - cell.Height * 0.3; y += cell.Height)
        {
            var bar = Palette.Format("|", Palette.BodySize, Palette.Frame, null, dip);
            dc.DrawText(bar, new Point(0, y));
            dc.DrawText(bar, new Point(width - cell.Width, y));
        }
        var corner = Palette.Format("+", Palette.BodySize, Palette.Frame, null, dip);
        dc.DrawText(corner, new Point(0, bottom));
        dc.DrawText(Palette.Format(Dashes(cell.Width, width - cell.Width), Palette.BodySize, Palette.Frame, null, dip),
            new Point(cell.Width, bottom));
        dc.DrawText(corner, new Point(width - cell.Width, bottom));
    }
}
