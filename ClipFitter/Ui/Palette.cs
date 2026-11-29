using System.Windows;
using System.Windows.Media;

namespace ClipFitter.Ui;

/// <summary>
/// Colours and fonts of the night-sky ASCII look, in one place.
/// XAML uses them through {x:Static ui:Palette.Name}.
/// </summary>
public static class Palette
{
    // Text, from most to least important.
    public static readonly SolidColorBrush Heading = Brush("#f4e7b4");     // panel titles: moonlight
    public static readonly SolidColorBrush Text = Brush("#e8edff");        // values and main text
    public static readonly SolidColorBrush Label = Brush("#aab7f0");       // names of fields
    public static readonly SolidColorBrush Hint = Brush("#8391cf");        // explanations after titles
    public static readonly SolidColorBrush Disabled = Brush("#4b578f");

    // Meaning.
    public static readonly SolidColorBrush Start = Brush("#7ee8b0");
    public static readonly SolidColorBrush End = Brush("#ff93a3");
    public static readonly SolidColorBrush Warn = Brush("#ffcc66");
    public static readonly SolidColorBrush Accent = Brush("#e8dcae");

    // Surfaces.
    public static readonly SolidColorBrush Frame = Brush("#5466b8");       // + - | panel frames
    public static readonly SolidColorBrush Field = Brush("#141c4c");       // text boxes
    public static readonly SolidColorBrush FieldBorder = Brush("#3f4c8c");
    public static readonly SolidColorBrush Panel = Brush("#0b1131");       // solid panel colour
    public static readonly SolidColorBrush TitleBar = Brush("#070b24");
    public static readonly SolidColorBrush Black = Brush("#000000");

    /// <summary>Tint laid over the blurred sky to make the frosted glass of a panel.</summary>
    public static readonly Color GlassTint = Color.FromArgb(0xb8, 0x0a, 0x10, 0x30);
    public static readonly Color GlassEdge = Color.FromArgb(0x55, 0xb4, 0xc4, 0xff);

    // The sky gradient, top to bottom.
    public static readonly Color SkyTop = Color.FromRgb(15, 20, 56);
    public static readonly Color SkyBottom = Color.FromRgb(34, 48, 112);
    public static readonly Color SkyGrid = Color.FromRgb(0x1d, 0x27, 0x63);

    public static readonly FontFamily Mono = new("Cascadia Mono, Consolas, Courier New");

    // Font sizes in device-independent pixels.
    public const double SmallSize = 12;
    public const double BodySize = 13.5;
    public const double FieldSize = 14.5;
    public const double HeadingSize = 16;

    static SolidColorBrush Brush(string hex)
    {
        var brush = new SolidColorBrush((Color)ColorConverter.ConvertFromString(hex));
        brush.Freeze();
        return brush;
    }

    /// <summary>Width and height of one character of the mono font at a size.</summary>
    public static Size Cell(double size, FontWeight? weight = null)
    {
        var text = Format("M", size, Text, weight);
        return new Size(text.WidthIncludingTrailingWhitespace, text.Height);
    }

    /// <summary>Text for drawing in OnRender. Pass the visual's pixels per DIP for crisp glyphs.</summary>
    public static FormattedText Format(string text, double size, Brush brush, FontWeight? weight = null,
        double pixelsPerDip = 1.0) =>
        new(text, System.Globalization.CultureInfo.InvariantCulture, FlowDirection.LeftToRight,
            new Typeface(Mono, FontStyles.Normal, weight ?? FontWeights.Normal, FontStretches.Normal),
            size, brush, pixelsPerDip);
}
