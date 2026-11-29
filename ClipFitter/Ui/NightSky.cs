using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;

namespace ClipFitter.Ui;

/// <summary>
/// Paints the window background: a night sky with a grid, stars, an ASCII-tile moon and
/// clouds, and a pane of frosted glass behind every panel.
///
/// The glass is the sky blurred, tinted dark and edged with a faint light line, with a soft
/// shadow that dims the sky around it. Since the panels never move once laid out, all of it
/// is painted once into a single bitmap, so it costs nothing while the window is in use.
/// </summary>
public static class NightSky
{
    static readonly string[] Moon =
    [
        "    ###    ",
        "  ###      ",
        " ###       ",
        " ###       ",
        "####       ",
        "####       ",
        "#####      ",
        "######     ",
        " ########  ",
        " ##########",
        "  #########",
        "   ####### ",
        "     ###   ",
    ];

    static readonly string[] BigCloud =
    [
        "         ####  ",
        "     ##########",
        "  #############",
        "###############",
        "  ############ ",
    ];

    static readonly string[] SmallCloud =
    [
        "    ####     ",
        " ##########  ",
        "#############",
        " ##########  ",
    ];

    const double Tile = 17;         // size of one moon or cloud tile
    const double GridStep = 22;
    const double GlassRadius = 6;

    /// <param name="size">Size of the area in device-independent pixels.</param>
    /// <param name="scale">Device pixels per DIP.</param>
    /// <param name="margin">Distance from the window edges to the panels.</param>
    /// <param name="header">Where the first row of panels starts.</param>
    /// <param name="panels">Rectangles to put frosted glass behind.</param>
    public static BitmapSource Paint(Size size, double scale, double margin, double header, IReadOnlyList<Rect> panels)
    {
        var sky = Rasterize(size, scale, dc => PaintSky(dc, size, margin, header));

        // The glass shows a blurred copy of the sky. Drawn a little oversized so the blur
        // has sky to pull from at the edges instead of fading to transparent.
        var blurred = Rasterize(size, scale, dc => dc.DrawImage(sky, new Rect(-40, -40, size.Width + 80, size.Height + 80)),
            new BlurEffect { Radius = 26, KernelType = KernelType.Gaussian, RenderingBias = RenderingBias.Quality });

        var shadow = new DrawingVisual { Effect = new BlurEffect { Radius = 34 }, Opacity = 0.6 };
        using (var dc = shadow.RenderOpen())
        {
            foreach (var panel in panels)
            {
                var around = panel;
                around.Inflate(8, 8);
                around.Offset(0, 6);
                dc.DrawRoundedRectangle(Brushes.Black, null, around, 14, 14);
            }
        }

        var glass = new DrawingVisual();
        using (var dc = glass.RenderOpen())
        {
            var tint = Frozen(new SolidColorBrush(Palette.GlassTint));
            var edge = new Pen(Frozen(new SolidColorBrush(Palette.GlassEdge)), 1);
            edge.Freeze();
            var sheen = Frozen(new LinearGradientBrush(Color.FromArgb(0x1c, 255, 255, 255), Color.FromArgb(0, 255, 255, 255), 90));
            foreach (var panel in panels)
            {
                var shape = new RectangleGeometry(panel, GlassRadius, GlassRadius);
                dc.PushClip(shape);
                dc.DrawImage(blurred, new Rect(size));
                dc.DrawRectangle(tint, null, panel);
                dc.DrawRectangle(sheen, null, new Rect(panel.X, panel.Y, panel.Width, Math.Min(60, panel.Height)));
                dc.Pop();
                var outline = panel;
                outline.Inflate(-0.5, -0.5);
                dc.DrawRoundedRectangle(null, edge, outline, GlassRadius, GlassRadius);
            }
        }

        var whole = new ContainerVisual();
        var background = new DrawingVisual();
        using (var dc = background.RenderOpen())
            dc.DrawImage(sky, new Rect(size));
        whole.Children.Add(background);
        whole.Children.Add(shadow);
        whole.Children.Add(glass);
        return Rasterize(size, scale, whole);
    }

    static BitmapSource Rasterize(Size size, double scale, Action<DrawingContext> paint, Effect? effect = null)
    {
        var visual = new DrawingVisual { Effect = effect };
        using (var dc = visual.RenderOpen())
            paint(dc);
        return Rasterize(size, scale, visual);
    }

    static BitmapSource Rasterize(Size size, double scale, Visual visual)
    {
        var bitmap = new RenderTargetBitmap(
            Math.Max(1, (int)Math.Ceiling(size.Width * scale)), Math.Max(1, (int)Math.Ceiling(size.Height * scale)),
            96 * scale, 96 * scale, PixelFormats.Pbgra32);
        bitmap.Render(visual);
        bitmap.Freeze();
        return bitmap;
    }

    static T Frozen<T>(T brush) where T : Freezable
    {
        brush.Freeze();
        return brush;
    }

    static void PaintSky(DrawingContext dc, Size size, double margin, double header)
    {
        double width = size.Width, height = size.Height;
        var random = new Random(7);         // the same sky every time

        // Gradient, darker for longer at the top.
        var gradient = new LinearGradientBrush { StartPoint = new Point(0, 0), EndPoint = new Point(0, 1) };
        for (var i = 0; i <= 8; i++)
        {
            var t = i / 8.0;
            gradient.GradientStops.Add(new GradientStop(Blend(Palette.SkyTop, Palette.SkyBottom, Math.Pow(t, 1.5)), t));
        }
        dc.DrawRectangle(Frozen(gradient), null, new Rect(size));

        var gridPen = new Pen(Frozen(new SolidColorBrush(Palette.SkyGrid)), 1);
        gridPen.Freeze();
        for (var x = 0.5; x < width; x += GridStep)
            dc.DrawLine(gridPen, new Point(x, 0), new Point(x, height));
        for (var y = 0.5; y < height; y += GridStep)
            dc.DrawLine(gridPen, new Point(0, y), new Point(width, y));

        // Stars: mostly dots, a few + signs.
        Brush[] starColours = [Brush(0xdb, 0xe3, 0xff), Brush(0x8e, 0x9e, 0xde), Brush(0x5f, 0x6f, 0xb8)];
        var plus = Palette.Format("+", 12, Brush(0x8e, 0x9e, 0xde));
        for (var i = 0; i < (int)(width * height / 9000); i++)
        {
            double x = random.NextDouble() * width, y = random.NextDouble() * height;
            var kind = random.NextDouble();
            if (kind < 0.07)
                dc.DrawText(plus, new Point(x - plus.Width / 2, y - plus.Height / 2));
            else
            {
                var dot = kind < 0.5 ? 2 : 1;
                dc.DrawRectangle(starColours[random.Next(starColours.Length)], null, new Rect(x, y, dot, dot));
            }
        }

        Brush[] cloudBlues = [Brush(0x2b, 0x3b, 0x88), Brush(0x31, 0x44, 0x9a), Brush(0x3a, 0x4e, 0xa6)];
        Brush[] moonCreams = [Brush(0x8d, 0x88, 0x6f), Brush(0xaa, 0xa2, 0x85), Brush(0xd6, 0xcc, 0xa4)];
        void Cloud(string[] shape, double x, double y) =>
            Tiles(dc, shape, x, y, cloudBlues, Brush(0xbc, 0xc9, 0xff), "tSSSX%", random);

        Tiles(dc, Moon, width - margin * 0.5 - 5.5 * Tile, 14, moonCreams, Brush(0x2c, 0x2a, 0x3c), ":t%%", random);
        Cloud(BigCloud, -5 * Tile, 22);
        Cloud(SmallCloud, width * 0.52, header * 0.18);
        Cloud(BigCloud, width - margin + Tile, 14 + 15 * Tile);
        Cloud(SmallCloud, -6 * Tile, height * 0.47);
        Cloud(SmallCloud, width - 7 * Tile, height * 0.66);
        Cloud(BigCloud, -7 * Tile, height - 9 * Tile);
        Cloud(SmallCloud, width - margin + 2 * Tile, height - 6 * Tile);
    }

    /// <summary>Draws a shape as a grid of small square tiles with a letter on each.</summary>
    static void Tiles(DrawingContext dc, string[] shape, double left, double top, Brush[] fills, Brush ink,
        string letters, Random random)
    {
        for (var row = 0; row < shape.Length; row++)
        {
            for (var column = 0; column < shape[row].Length; column++)
            {
                if (shape[row][column] != '#')
                    continue;
                var x = left + column * Tile;
                var y = top + row * Tile;
                dc.DrawRectangle(fills[random.Next(fills.Length)], null, new Rect(x, y, Tile - 2, Tile - 2));
                var letter = Palette.Format(letters[random.Next(letters.Length)].ToString(), Tile * 0.7, ink, FontWeights.Bold);
                dc.DrawText(letter, new Point(x + (Tile - 2 - letter.Width) / 2, y + (Tile - 2 - letter.Height) / 2));
            }
        }
    }

    static Color Blend(Color a, Color b, double amount) => Color.FromRgb(
        (byte)(a.R + (b.R - a.R) * amount), (byte)(a.G + (b.G - a.G) * amount), (byte)(a.B + (b.B - a.B) * amount));

    static Brush Brush(byte r, byte g, byte b) => Frozen(new SolidColorBrush(Color.FromRgb(r, g, b)));
}
