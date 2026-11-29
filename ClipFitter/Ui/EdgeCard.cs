using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace ClipFitter.Ui;

/// <summary>A step button's amount: a number of frames, or whole seconds (+1 / -1).</summary>
public readonly record struct Step(int Frames, int Seconds);

/// <summary>
/// The START or END panel: a preview of the frame, fields for its number and time,
/// and buttons that step it back and forth.
/// </summary>
public sealed class EdgeCard : AsciiBox
{
    public int Side { get; }

    /// <summary>The black area showing the frame. Clicking it makes this card the one the arrow keys move.</summary>
    public Border PreviewArea { get; }

    public TextBox FrameBox { get; }
    public TextBox TimeBox { get; }
    public IReadOnlyList<Button> StepButtons { get; }

    public event Action<EdgeCard>? Picked;
    public event Action<EdgeCard, Step>? Stepped;

    readonly Image picture = new() { Stretch = Stretch.None };
    readonly TextBlock placeholder;
    readonly Border labelBack;
    readonly TextBlock label;

    public EdgeCard(int side, double previewWidth, double previewHeight)
    {
        Side = side;
        Title = side == 0 ? "START" : "END";
        Hint = side == 0 ? "first frame kept" : "last frame kept";
        TitleBrush = side == 0 ? Palette.Start : Palette.End;

        // ---- preview
        placeholder = new TextBlock
        {
            Text = "[ DROP A VIDEO HERE ]", Style = TextStyle("HintText"), FontSize = Palette.FieldSize,
            HorizontalAlignment = HorizontalAlignment.Center,
        };
        label = new TextBlock { Style = TextStyle("BaseText"), FontWeight = FontWeights.Bold, Foreground = Brushes.White };
        labelBack = new Border
        {
            Background = new SolidColorBrush(Color.FromArgb(0xcc, 0, 0, 0)), Padding = new Thickness(6, 2, 6, 2),
            HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Top,
            Margin = new Thickness(6), Child = label, Visibility = Visibility.Collapsed,
            BorderBrush = TitleBrush, BorderThickness = new Thickness(side == 0 ? 3 : 0, 0, side == 1 ? 3 : 0, 0),
        };
        RenderOptions.SetBitmapScalingMode(picture, BitmapScalingMode.HighQuality);
        var layers = new Grid();
        layers.Children.Add(picture);
        layers.Children.Add(placeholder);
        layers.Children.Add(labelBack);
        PreviewArea = new Border
        {
            Width = previewWidth, Height = previewHeight, Background = Palette.Black, Child = layers,
            Focusable = true, FocusVisualStyle = null, Cursor = Cursors.Hand,
            ToolTip = "Click, then use the Left and Right arrow keys to move this end frame by frame",
        };
        PreviewArea.MouseLeftButtonDown += (_, _) => Picked?.Invoke(this);

        // ---- fields
        FrameBox = Field(80);
        TimeBox = Field(104);
        var fields = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Center, Margin = new Thickness(0, 10, 0, 0) };
        fields.Children.Add(Text("frame", "LabelText"));
        fields.Children.Add(Spaced(FrameBox, 8, 18));
        fields.Children.Add(Text(side == 0 ? "starts at" : "ends at", "LabelText"));
        fields.Children.Add(Spaced(TimeBox, 8, 6));
        fields.Children.Add(Text("s", "LabelText"));

        // ---- step buttons
        var steps = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Center, Margin = new Thickness(0, 6, 0, 0) };
        var buttons = new List<Button>();
        foreach (var (text, step) in new[] { ("-1s", new Step(0, -1)), ("-10", new Step(-10, 0)), ("-1", new Step(-1, 0)),
                     ("+1", new Step(1, 0)), ("+10", new Step(10, 0)), ("+1s", new Step(0, 1)) })
        {
            var button = new Button { Content = text, Style = (Style)Application.Current.FindResource("AsciiButton"), Margin = new Thickness(1, 0, 1, 0) };
            button.Click += (_, _) => Stepped?.Invoke(this, step);
            steps.Children.Add(button);
            buttons.Add(button);
        }
        StepButtons = buttons;

        var body = new StackPanel();
        body.Children.Add(PreviewArea);
        body.Children.Add(fields);
        body.Children.Add(steps);
        Child = body;
    }

    /// <summary>Marks this card as the one the arrow keys move.</summary>
    public bool Active
    {
        set => Marker = value ? "<< arrow keys" : "";
    }

    /// <summary>Shows a decoded frame. Its pixels are shown 1:1 for a sharp picture.</summary>
    public void ShowPicture(BitmapSource bitmap, string caption)
    {
        SetPicture(bitmap);
        picture.Opacity = 1;
        ShowCaption(caption, waiting: false);
    }

    /// <summary>Shows a nearby frame, dimmed, while the one asked for is decoded.</summary>
    public void ShowStandIn(BitmapSource bitmap, string caption, int nearFrameNumber)
    {
        SetPicture(bitmap);
        picture.Opacity = 0.45;
        ShowCaption($"{caption}  ... (showing {nearFrameNumber})", waiting: true);
    }

    /// <summary>Shows which frame is coming while it is still being decoded.</summary>
    public void ShowWaiting(string caption)
    {
        picture.Opacity = 0.45;
        ShowCaption(caption + "  ...", waiting: true);
    }

    void SetPicture(BitmapSource bitmap)
    {
        var scale = VisualTreeHelper.GetDpi(this).DpiScaleX;
        picture.Source = bitmap;
        picture.Width = bitmap.PixelWidth / scale;
        picture.Height = bitmap.PixelHeight / scale;
        placeholder.Visibility = Visibility.Collapsed;
    }

    public void ShowMessage(string message)
    {
        picture.Source = null;
        placeholder.Text = message;
        placeholder.Visibility = Visibility.Visible;
        labelBack.Visibility = Visibility.Collapsed;
    }

    void ShowCaption(string caption, bool waiting)
    {
        label.Text = caption;
        label.Foreground = waiting ? Palette.Label : Brushes.White;
        labelBack.Visibility = Visibility.Visible;
    }

    static Style TextStyle(string key) => (Style)Application.Current.FindResource(key);

    static TextBlock Text(string text, string style) => new() { Text = text, Style = TextStyle(style) };

    static TextBox Field(double width) => new() { Width = width, Style = (Style)Application.Current.FindResource("AsciiTextBox") };

    static FrameworkElement Spaced(FrameworkElement element, double left, double right)
    {
        element.Margin = new Thickness(left, 0, right, 0);
        return element;
    }
}
