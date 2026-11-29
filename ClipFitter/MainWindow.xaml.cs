using System.IO;
using System.Windows;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Threading;
using ClipFitter.Media;
using ClipFitter.Ui;
using Microsoft.Win32;

namespace ClipFitter;

/// <summary>
/// The main window. Its code is split by topic:
/// <list type="bullet">
/// <item>MainWindow.xaml.cs: window frame, layout and sky, opening videos</item>
/// <item>MainWindow.Selection.cs: start/end frames, previews, timeline, arrow keys</item>
/// <item>MainWindow.Audio.cs: the audio track list</item>
/// <item>MainWindow.Output.cs: size limit, file name, encoding, the preview player</item>
/// </list>
/// </summary>
public partial class MainWindow : Window
{
    /// <summary>The open video, or null.</summary>
    public Video? Video { get; private set; }

    bool loading;
    double margin;
    readonly DispatcherTimer skyTimer;

    public MainWindow()
    {
        InitializeComponent();
        RoundedCorners.Apply(this, FrameBorder);
        BuildCards();
        BuildAudio();
        BuildSelection();
        BuildOutput();
        SetInfo(null);
        ShowMenuState();
        LayOut();
        SetReady();

        // Repaint the sky (and the glass behind the panels) whenever the layout changes size.
        skyTimer = new DispatcherTimer(DispatcherPriority.Render) { Interval = TimeSpan.FromMilliseconds(30) };
        skyTimer.Tick += (_, _) => { skyTimer.Stop(); PaintSky(); };
        Stage.SizeChanged += (_, _) => skyTimer.Start();
        DpiChanged += (_, _) => skyTimer.Start();

        Drop += (_, e) =>
        {
            if (e.Data.GetData(DataFormats.FileDrop) is string[] { Length: > 0 } paths)
                Dropped(paths[0]);
        };
        DragOver += (_, e) =>
        {
            e.Effects = e.Data.GetDataPresent(DataFormats.FileDrop) ? DragDropEffects.Copy : DragDropEffects.None;
            e.Handled = true;
        };
        PreviewKeyDown += KeyPressed;
        Closing += (_, e) => e.Cancel = !CanClose();
        Closed += (_, _) => ShutDown();
        ContentRendered += (_, _) => PlaceOnScreen();
        Screens.PlacementOverride?.Invoke(this);
    }

    // ---- frame and layout

    void MinimizeClicked(object sender, RoutedEventArgs e) => WindowState = WindowState.Minimized;

    void CloseClicked(object sender, RoutedEventArgs e) => Close();

    /// <summary>The title bar button that adds the app to Explorer's right-click menu.</summary>
    void ShowMenuState()
    {
        var added = ShellMenu.IsAdded();
        MenuButton.IsEnabled = !added;
        MenuButton.Content = added ? "IN RIGHT-CLICK MENU" : "ADD TO RIGHT-CLICK MENU";
        MenuButton.ToolTip = added
            ? "\"Open\" and \"Compress with Clip Fitter\" are already in the right-click menu of .mp4, .mkv and .mov files"
            : "Adds \"Open\" and \"Compress with Clip Fitter\" to the right-click menu of .mp4, .mkv and .mov files (this user only)";
    }

    void MenuClicked(object sender, RoutedEventArgs e)
    {
        try
        {
            ShellMenu.Add();
            Say("added Clip Fitter's entries to the right-click menu of video files", Palette.Start);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Security.SecurityException)
        {
            Dialog.ShowError(this, "Clip Fitter", "The right-click menu entry could not be added.\n\n" + error.Message);
        }
        ShowMenuState();
    }

    /// <summary>Sizes the panels, leaving sky around them on wide screens.</summary>
    void LayOut()
    {
        StartCard.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        var cardWidth = StartCard.DesiredSize.Width;
        var contentWidth = cardWidth * 2 + 12;
        var spare = (SystemParameters.WorkArea.Width - contentWidth - 40) / 2;
        margin = Math.Clamp(spare, 16, 200);
        Panels.Width = contentWidth;
        Panels.Margin = new Thickness(margin, 10, margin, 14);
    }

    void PlaceOnScreen()
    {
        if (Screens.PlacementOverride is { } place)
        {
            place(this);
            return;
        }
        var area = SystemParameters.WorkArea;
        Left = area.Left + Math.Max(0, (area.Width - ActualWidth) / 2);
        Top = area.Top;
    }

    /// <summary>The panels that sit on frosted glass.</summary>
    IEnumerable<FrameworkElement> GlassPanels =>
        [InfoPanel, StartCard, EndCard, TrimBox, AudioBox, OutputBox, ActionPanel];

    void PaintSky()
    {
        if (Stage.ActualWidth < 1)
            return;
        var rects = GlassPanels.Select(p => p.TransformToAncestor(Stage).TransformBounds(new Rect(p.RenderSize))).ToList();
        var header = Cards.TransformToAncestor(Stage).Transform(new Point()).Y;
        var scale = VisualTreeHelper.GetDpi(this).DpiScaleX;
        SkyImage.Source = NightSky.Paint(new Size(Stage.ActualWidth, Stage.ActualHeight), scale, margin, header, rects);
    }

    /// <summary>Shows the file name and its properties in the line under the banner.</summary>
    void SetInfo(Video? video)
    {
        InfoText.Inlines.Clear();
        if (video == null)
        {
            InfoText.Inlines.Add(new Run("> no video loaded:  drop one anywhere on this window, or open one") { Foreground = Palette.Label });
            return;
        }
        InfoText.Inlines.Add(new Run("> ") { Foreground = Palette.Label });
        InfoText.Inlines.Add(new Run(Path.GetFileName(video.Path)) { Foreground = Palette.Text, FontWeight = FontWeights.Bold });
        InfoText.Inlines.Add(new Run(
            $"   {video.Width}x{video.Height}  |  {video.Fps:0.##} fps  |  {video.Count} frames  |  " +
            $"{video.Duration:0.000} s  |  {video.Size / (double)Tools.MB:0.0} MB") { Foreground = Palette.Label });
    }

    /// <summary>Writes a line in the status area at the bottom.</summary>
    public void Say(string text, Brush? colour = null)
    {
        StatusText.Text = "> " + text;
        StatusText.Foreground = colour ?? Palette.Label;
    }

    /// <summary>Enables what can be used right now.</summary>
    void SetReady()
    {
        var busy = encoding != null || loading;
        var ready = Video != null && !busy;
        OpenButton.IsEnabled = !busy;
        CreateButton.IsEnabled = ready;
        BrowseButton.IsEnabled = ready;
        CancelButton.IsEnabled = encoding != null;
        PlayButton.IsEnabled = Video != null && !loading;
        foreach (var card in cards)
        {
            foreach (var button in card.StepButtons)
                button.IsEnabled = ready;
            card.FrameBox.IsEnabled = card.TimeBox.IsEnabled = ready;
        }
        SizeBox.IsEnabled = !busy;
        OutputPathBox.IsEnabled = ready;
        SetAudioReady(ready);
    }

    // ---- opening

    void OpenClicked(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFileDialog
        {
            Title = "Open video",
            Filter = "Videos|*.mp4;*.mkv;*.mov;*.webm;*.avi;*.m4v;*.ts|All files|*.*",
        };
        if (dialog.ShowDialog(this) == true)
            Load(dialog.FileName);
    }

    void Dropped(string path)
    {
        if (encoding != null || loading)
        {
            Say("busy: drop the video again when this finishes", Palette.Warn);
            return;
        }
        Activate();
        Load(path);
    }

    public async void Load(string path)
    {
        loading = true;
        SetReady();
        Say("reading video...");
        try
        {
            var video = await Task.Run(() => new Video(path));
            ShowVideo(video);
        }
        catch (Exception error) when (error is ToolException or IOException or System.Text.Json.JsonException)
        {
            loading = false;
            SetReady();
            Say("could not open that file", Palette.End);
            Dialog.ShowError(this, "Could not open video", error.Message.Length > 900 ? error.Message[^900..] : error.Message);
        }
    }

    void ShowVideo(Video video)
    {
        ClosePlayer();
        PreviewFiles.Cleanup();
        Video = video;
        loading = false;
        StartFrameCache(video);
        frames = [0, video.Count - 1];
        outputChosen = false;
        ProgressBar.Value = 0;
        ShowTracks();
        SetReady();
        SetInfo(video);
        OutputPathBox.Text = DefaultOutput();
        Refresh(0);
        Refresh(1);
        Say(video.Hdr ? "HDR source: the H.264 copy may look washed out" : "ready", video.Hdr ? Palette.Warn : null);
    }

    // ---- closing

    bool CanClose()
    {
        if (encoding == null)
            return true;
        if (!Dialog.Ask(this, "Clip Fitter", "Stop encoding and quit?"))
            return false;
        encodeCancel?.Cancel();
        encoding.Wait(TimeSpan.FromSeconds(10));
        return true;
    }

    void ShutDown()
    {
        ClosePlayer();
        PreviewFiles.Cleanup();
        frameCache?.Dispose();
    }
}
