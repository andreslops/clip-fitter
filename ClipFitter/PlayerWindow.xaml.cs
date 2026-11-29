using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Windows;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Shell;
using System.Windows.Threading;
using ClipFitter.Media;
using ClipFitter.Ui;

namespace ClipFitter;

/// <summary>
/// Renders the copy exactly as CREATE COPY would, into a temporary folder, and plays that
/// file, so compression artifacts and audio changes can be judged before saving.
///
/// The sound plays through Windows MCI and its position is the clock; pictures come from an
/// ffmpeg pipe a few frames ahead and are shown when the clock reaches them.
/// </summary>
public partial class PlayerWindow : Window
{
    enum Mode
    {
        Stopped,    // nothing happening
        Rendering,  // encoding the copy or its sound
        Buffering,  // waiting for the first picture before playing
        Playing,
        Still,      // decoding one picture to show while paused
    }

    readonly MainWindow app;
    readonly PreviewFiles files;

    Mode mode = Mode.Stopped;
    bool resumeAfterRender = true;
    int renderJob;
    CancellationTokenSource renderCancel = new();

    /// <summary>Keys of the render being shown; null when the settings changed since.</summary>
    string? stateShown;

    FrameStream? stream;
    Picture? pending;
    Picture? onScreen;          // the picture on screen; its buffer is still in use
    (int Width, int Height) area;   // where pictures are centred, in device pixels
    Sound? sound;

    int offset;                 // frame within the rendered copy
    double clockBase;           // clip time at the moment clockStart was taken
    readonly Stopwatch clockStart = new();
    Thread? metronome;          // wakes the player every millisecond while pictures are coming
    int tickQueued;
    TimeSpan lastSync;
    static readonly TimeSpan SyncInterval = TimeSpan.FromMilliseconds(250);

    bool fullscreen, scrubbing, scrubResume, closed;
    Rect windowedBounds;
    Point lastPointer;

    readonly DispatcherTimer idleTimer, hideTimer, volumeTimer, resizeTimer;

    /// <summary>Counters for testing smoothness.</summary>
    public int Drawn { get; set; }
    public int Dropped { get; set; }
    public List<double> TickTimes { get; } = [];

    public PlayerWindow(MainWindow app)
    {
        InitializeComponent();
        this.app = app;
        files = app.PreviewFiles;

        idleTimer = Timer(100, CheckSettings);
        hideTimer = Timer(2500, HideControls);
        volumeTimer = Timer(350, ApplyVolume);
        resizeTimer = Timer(150, ApplySize);
        idleTimer.Start();

        VolumeSlider.Percent = (int)Math.Round(app.Audio.Master * 100);
        VolumeSlider.IsEnabled = app.Audio.TrackCount > 0;
        VolumeSlider.Changed += VolumeChanged;
        app.MasterChanged += FollowMainVolume;
        SeekBar.Scrub += Scrub;

        PreviewKeyDown += KeyPressed;
        MouseMove += (_, e) =>
        {
            var position = e.GetPosition(this);
            if ((position - lastPointer).Length > 2)    // ignore moves WPF makes up when the layout changes
                WakeControls();
            lastPointer = position;
        };
        VideoView.DoubleClicked += ToggleFullscreen;
        VideoView.PointerMoved += WakeControls;

        // The wheel changes the volume anywhere in the window. WPF's own wheel event misses the
        // title bar and the native picture surface, so take the window messages instead.
        VideoView.WheelTurned += WheelTurned;
        SourceInitialized += (_, _) => ((HwndSource)PresentationSource.FromVisual(this)!).AddHook(WheelHook);
        Surface.MouseLeftButtonDown += (_, e) =>
        {
            if (e.ClickCount == 2 && !Controls.IsMouseOver)
                ToggleFullscreen();
        };
        SizeChanged += (_, _) => { resizeTimer.Stop(); resizeTimer.Start(); };
        Closed += (_, _) => Shutdown();

        RoundedCorners.Apply(this, FrameBorder, square: () => fullscreen);
        PlaceWindow();
        DrawPosition();
    }

    DispatcherTimer Timer(int milliseconds, Action tick)
    {
        var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(milliseconds) };
        timer.Tick += (_, _) =>
        {
            if (timer != idleTimer)
                timer.Stop();
            tick();
        };
        return timer;
    }

    /// <summary>Opens at about the video's size, at most 960x540, centred near the top of the screen.</summary>
    void PlaceWindow()
    {
        var video = app.Video!;
        var area = SystemParameters.WorkArea;
        var zoom = Math.Min(1.0, Math.Min(Math.Min(960, area.Width - 120) / video.Width, Math.Min(540, area.Height - 280) / video.Height));
        Controls.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        Width = Math.Max(video.Width * zoom, 760) + 2;
        Height = video.Height * zoom + Controls.DesiredSize.Height + 32 + 2;
        Left = area.Left + Math.Max(0, (area.Width - Width) / 2);
        Top = area.Top + 20;
        Screens.PlacementOverride?.Invoke(this);
    }

    // ---- what to render

    /// <summary>The job to render now and keys for its picture and sound, or null without a size limit.</summary>
    (EncodeJob Job, string Picture, string Sound)? Wanted()
    {
        if (app.CurrentJob() is not EncodeJob job)
            return null;
        var (bps, each) = Encoder.PlanBitrate(job);
        var picture = $"{RuntimeHelpers.GetHashCode(job.Video)}|{job.First}|{job.Last}|{job.TargetBytes}|{bps}|{each}|{job.Audio.OutputTracks()}";
        return (job, picture, job.Audio.Key());
    }

    /// <summary>Plays from the current position, rendering first if the settings changed.</summary>
    public void Play()
    {
        if (Wanted() is not var (job, picture, soundKey))
        {
            Say("enter a size limit in the main window first", Palette.End);
            return;
        }
        Halt();
        if (picture != files.PictureKey || soundKey != files.SoundKey || files.Clip == null)
        {
            Render(job, picture, soundKey);
            return;
        }
        if (stateShown != picture + soundKey)
        {
            LoadSound();
            stateShown = picture + soundKey;
        }
        Begin(Mode.Buffering);
    }

    /// <summary>Encodes in the background; when only the audio changed, only the audio is encoded again.</summary>
    void Render(EncodeJob job, string picture, string soundKey)
    {
        var pictureToo = picture != files.PictureKey || files.Clip == null;
        if (pictureToo)
            offset = 0;
        UnloadSound();
        renderCancel.Cancel();
        renderCancel = new CancellationTokenSource();
        var cancel = renderCancel.Token;
        var jobNumber = ++renderJob;
        var clipPath = pictureToo ? files.NewPath(".mp4") : null;
        var soundPath = pictureToo ? null : files.NewPath(".m4a");
        var wav = files.NewPath(".wav");

        SetMode(Mode.Rendering);
        resumeAfterRender = true;
        ToggleButton.Content = "PAUSE";
        Say(pictureToo ? "rendering the real copy..." : "updating the sound...");
        if (pictureToo)
        {
            VideoView.Clear();
            VideoView.Visibility = Visibility.Hidden;   // a native window would cover the message
            Message.Text = "[ RENDERING  0% ]";
            Message.Visibility = Visibility.Visible;
        }

        var task = Task.Run(() =>
        {
            try
            {
                Video? clip = null;
                long size = 0;
                var source = soundPath;
                if (pictureToo)
                {
                    size = Encoder.Encode(job, clipPath!, (fraction, attempt) =>
                        Dispatcher.BeginInvoke(() => RenderProgress(jobNumber, fraction, attempt)), cancel);
                    clip = new Video(clipPath!);
                    source = clipPath;
                }
                else if (job.Audio.Kept().Length > 0)
                {
                    Encoder.EncodeSoundOnly(job, Encoder.PlanBitrate(job).AudioEach, soundPath!);
                }
                cancel.ThrowIfCancellationRequested();
                var hasSound = job.Audio.Kept().Length > 0 && PreviewFiles.SoundToWav(source!, wav);
                Dispatcher.BeginInvoke(() => Rendered(jobNumber, job.First, picture, soundKey, clip, size, hasSound ? wav : null));
            }
            catch (OperationCanceledException) { }
            catch (Exception error)
            {
                if (!cancel.IsCancellationRequested)
                    Dispatcher.BeginInvoke(() => RenderFailed(jobNumber, error.Message));
            }
            finally
            {
                PreviewFiles.Discard(soundPath);
            }
        });
        files.Track(task, renderCancel);
    }

    void RenderProgress(int job, double fraction, int attempt)
    {
        if (job == renderJob && mode == Mode.Rendering)
            Message.Text = $"[ RENDERING {fraction * 100,3:0}%{(attempt > 1 ? $", attempt {attempt}" : "")} ]";
    }

    void RenderFailed(int job, string error)
    {
        if (job != renderJob || closed)
            return;
        Message.Visibility = Visibility.Collapsed;
        Pause();
        var lines = error.Trim().Split('\n');
        var last = lines[^1].Trim();
        Say("render failed: " + (last.Length > 90 ? last[..90] : last), Palette.End);
    }

    void Rendered(int job, int sourceFirst, string picture, string soundKey, Video? clip, long size, string? wav)
    {
        if (job != renderJob || closed)
            return;
        if (clip != null)
        {
            PreviewFiles.Discard(files.Clip?.Path);
            files.Clip = clip;
            files.Size = size;
            files.SourceFirst = sourceFirst;
        }
        PreviewFiles.Discard(files.Wav);
        files.PictureKey = picture;
        files.SoundKey = soundKey;
        files.Wav = wav;
        Message.Visibility = Visibility.Collapsed;
        VideoView.Visibility = Visibility.Visible;
        LoadSound();
        stateShown = picture + soundKey;
        Begin(resumeAfterRender ? Mode.Buffering : Mode.Still);
    }

    void LoadSound()
    {
        UnloadSound();
        var clip = files.Clip!;
        var info = $"rendered copy: {files.Size / (double)Tools.MB:0.00} MB, {files.Size * 8 / clip.Duration / 1e6:0.0} Mbps";
        var colour = Palette.Label;
        if (files.Wav == null)
        {
            info += "  |  silent";
        }
        else
        {
            try
            {
                sound = new Sound(files.Wav);
            }
            catch (Exception error) when (error is InvalidOperationException or FormatException)
            {
                (info, colour) = ($"no sound: {error.Message}", Palette.Warn);
            }
        }
        if (app.Audio.Kept().Length > 1 && !app.Audio.Mix)
            info += "  |  all tracks heard together";
        Say(info, colour);
    }

    void UnloadSound()
    {
        sound?.Dispose();
        sound = null;
    }

    /// <summary>Notices settings changed in the main window, and stops showing an outdated render.</summary>
    void CheckSettings()
    {
        if (mode is not (Mode.Playing or Mode.Stopped) || stateShown == null || volumeTimer.IsEnabled)
            return;
        if (Wanted() is var (_, picture, soundKey) && picture + soundKey != stateShown)
        {
            Pause();
            stateShown = null;
            Say("settings changed: press PLAY to render the new version", Palette.Warn);
        }
    }

    // ---- controls

    void Say(string text, Brush? colour = null)
    {
        NoteText.Text = text;
        NoteText.Foreground = colour ?? Palette.Label;
    }

    void ToggleClicked(object sender, RoutedEventArgs e) => Toggle();
    void RestartClicked(object sender, RoutedEventArgs e) => Restart();
    void BackFrameClicked(object sender, RoutedEventArgs e) => StepFrames(-1);
    void NextFrameClicked(object sender, RoutedEventArgs e) => StepFrames(1);
    void FullscreenClicked(object sender, RoutedEventArgs e) => ToggleFullscreen();
    void MinimizeClicked(object sender, RoutedEventArgs e) => WindowState = WindowState.Minimized;
    void CloseClicked(object sender, RoutedEventArgs e) => Close();

    void KeyPressed(object sender, KeyEventArgs e)
    {
        switch (e.Key)
        {
            case Key.Space: Toggle(); break;
            case Key.F: ToggleFullscreen(); break;
            case Key.Escape: if (fullscreen) ToggleFullscreen(); else Close(); break;
            case Key.Left: Jump(-JumpSeconds); break;
            case Key.Right: Jump(JumpSeconds); break;
            case Key.OemComma: StepFrames(-1); break;
            case Key.OemPeriod: StepFrames(1); break;
            default: return;
        }
        e.Handled = true;
    }

    public void Toggle()
    {
        if (mode is Mode.Playing or Mode.Buffering)
            Pause();
        else if (mode == Mode.Rendering)
        {
            resumeAfterRender = !resumeAfterRender;
            ToggleButton.Content = resumeAfterRender ? "PAUSE" : "PLAY";
        }
        else
            Play();
    }

    /// <summary>Plays from the beginning of the copy.</summary>
    public void Restart()
    {
        offset = 0;
        if (mode == Mode.Rendering)
            resumeAfterRender = true;
        else
            Play();
    }

    public void Pause()
    {
        Halt();
        SetMode(Mode.Stopped);
        ToggleButton.Content = "PLAY";
        WakeControls();
    }

    /// <summary>Stops sound and decoding without forgetting the position.</summary>
    void Halt()
    {
        stream?.Dispose();
        stream = null;
        pending = null;
        sound?.Stop();
    }

    public void Seek(int frame, bool resume)
    {
        if (stateShown == null || mode == Mode.Rendering)
            return;
        Halt();
        offset = Math.Clamp(frame, 0, files.Clip!.Count - 1);
        Begin(resume ? Mode.Buffering : Mode.Still);
        DrawPosition();
    }

    public void StepFrames(int frames) => Seek(offset + frames, false);

    /// <summary>How far the Left and Right arrow keys move.</summary>
    public const double JumpSeconds = 10;

    public void Jump(double seconds)
    {
        if (files.Clip != null)
            Seek(offset + (int)Math.Round(seconds * files.Clip.Fps), mode is Mode.Playing or Mode.Buffering);
    }

    public void Scrub(double fraction, bool done)
    {
        if (stateShown == null || mode == Mode.Rendering)
            return;
        if (!scrubbing)
        {
            scrubResume = mode is Mode.Playing or Mode.Buffering;
            Pause();
            scrubbing = true;
        }
        offset = (int)Math.Round(fraction * (files.Clip!.Count - 1));
        DrawPosition();
        if (done)
        {
            scrubbing = false;
            Seek(offset, scrubResume);
        }
        else if (stream == null || pending != null)
        {
            Halt();
            Begin(Mode.Still);      // show the picture under the pointer
        }
    }

    /// <summary>The master volume of the copy itself, shared with the main window.</summary>
    void VolumeChanged(double value)
    {
        app.SetMaster(value);
        volumeTimer.Stop();
        volumeTimer.Start();
    }

    /// <summary>How much one notch of the mouse wheel changes the volume, in percent.</summary>
    const int WheelVolumeStep = 5;

    /// <summary>Wheel movement not yet adding up to a notch (touchpads send small amounts).</summary>
    int wheelRemainder;

    IntPtr WheelHook(IntPtr hwnd, int message, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        const int WM_MOUSEWHEEL = 0x020A;
        if (message == WM_MOUSEWHEEL)
        {
            WheelTurned((short)((long)wParam >> 16));
            handled = true;
        }
        return IntPtr.Zero;
    }

    void WheelTurned(int delta)
    {
        wheelRemainder += delta;
        var notches = wheelRemainder / Mouse.MouseWheelDeltaForOneLine;
        if (notches == 0)
            return;
        wheelRemainder -= notches * Mouse.MouseWheelDeltaForOneLine;
        VolumeSlider.Nudge(notches * WheelVolumeStep);
        WakeControls();             // show the new volume, in fullscreen too
    }

    void FollowMainVolume() => VolumeSlider.Percent = (int)Math.Round(app.Audio.Master * 100);

    void ApplyVolume()
    {
        if (mode == Mode.Rendering)
        {
            volumeTimer.Interval = TimeSpan.FromMilliseconds(200);
            volumeTimer.Start();
            return;
        }
        volumeTimer.Interval = TimeSpan.FromMilliseconds(350);
        var resume = mode is Mode.Playing or Mode.Buffering;
        Play();
        if (mode == Mode.Rendering)
        {
            resumeAfterRender = resume;
            ToggleButton.Content = resume ? "PAUSE" : "PLAY";
        }
        else if (!resume)
        {
            Seek(offset, false);
        }
    }

    // ---- fullscreen and the controls

    public bool Fullscreen => fullscreen;

    public void ToggleFullscreen()
    {
        fullscreen = !fullscreen;
        if (fullscreen)
        {
            windowedBounds = new Rect(Left, Top, Width, Height);
            var screen = Screens.BoundsOf(this);
            TitleBar.Visibility = Visibility.Collapsed;
            FrameBorder.BorderThickness = new Thickness(0);
            WindowChrome.GetWindowChrome(this).ResizeBorderThickness = new Thickness(0);
            Topmost = true;
            (Left, Top, Width, Height) = (screen.Left, screen.Top, screen.Width, screen.Height);
        }
        else
        {
            TitleBar.Visibility = Visibility.Visible;
            FrameBorder.BorderThickness = new Thickness(1);
            WindowChrome.GetWindowChrome(this).ResizeBorderThickness = new Thickness(6);
            Topmost = false;
            (Left, Top, Width, Height) = (windowedBounds.Left, windowedBounds.Top, windowedBounds.Width, windowedBounds.Height);
        }
        FullscreenButton.Content = fullscreen ? "WINDOW" : "FULLSCREEN";
        RoundedCorners.Update(this);
        WakeControls();
        Activate();
    }

    /// <summary>Shows the controls; in fullscreen they hide again after a while of playing.</summary>
    void WakeControls()
    {
        if (closed)
            return;
        Controls.Visibility = Visibility.Visible;
        Surface.Cursor = null;
        VideoView.HideCursor = false;
        FitPictureArea();
        hideTimer.Stop();
        hideTimer.Interval = TimeSpan.FromMilliseconds(2500);
        if (fullscreen)
            hideTimer.Start();
    }

    void HideControls()
    {
        if (fullscreen && mode == Mode.Playing && !Controls.IsMouseOver)
        {
            Controls.Visibility = Visibility.Hidden;
            Surface.Cursor = Cursors.None;
            VideoView.HideCursor = true;
            FitPictureArea();
        }
        else if (fullscreen)
        {
            hideTimer.Interval = TimeSpan.FromMilliseconds(1000);
            hideTimer.Start();
        }
    }

    public bool ControlsVisible => Controls.Visibility == Visibility.Visible;

    // ---- pictures

    /// <summary>Picture size in device pixels: fits the area, never enlarged in a window.</summary>
    public (int Width, int Height) PictureSize()
    {
        var clip = files.Clip!;
        var scale = VisualTreeHelper.GetDpi(this).DpiScaleX;
        var width = Math.Max(2, Surface.ActualWidth * scale);
        var height = Math.Max(2, (Surface.ActualHeight - (fullscreen ? 0 : Controls.ActualHeight)) * scale);
        var zoom = Math.Min(width / clip.Width, height / clip.Height);
        if (!fullscreen)
            zoom = Math.Min(zoom, 1.0);
        return (Math.Max(2, (int)Math.Round(clip.Width * zoom)), Math.Max(2, (int)Math.Round(clip.Height * zoom)));
    }

    /// <summary>
    /// The picture surface ends where the controls begin. In fullscreen pictures are still
    /// centred on the whole screen, so the controls cover the bottom of the picture until they hide.
    /// </summary>
    void FitPictureArea()
    {
        var controls = Controls.Visibility == Visibility.Visible ? Controls.ActualHeight : 0;
        PictureArea.Margin = new Thickness(0, 0, 0, controls);
    }

    void ApplySize()
    {
        FitPictureArea();
        if (stateShown != null && mode != Mode.Rendering)
            Seek(offset, mode is Mode.Playing or Mode.Buffering);
    }

    void Begin(Mode next)
    {
        var clip = files.Clip!;
        offset = Math.Clamp(offset, 0, clip.Count - 1);
        var (width, height) = PictureSize();
        var scale = VisualTreeHelper.GetDpi(this).DpiScaleX;
        area = ((int)Math.Round(Surface.ActualWidth * scale),
            (int)Math.Round((Surface.ActualHeight - (fullscreen ? 0 : Controls.ActualHeight)) * scale));
        stream = new FrameStream(clip, offset, next == Mode.Still ? offset : clip.Count - 1, width, height);
        SetMode(next);
        ToggleButton.Content = next == Mode.Still ? "PLAY" : "PAUSE";
    }

    void SetMode(Mode next)
    {
        mode = next;
        var wantTicks = next is Mode.Playing or Mode.Buffering or Mode.Still;
        if (wantTicks && metronome == null)
        {
            metronome = new Thread(Metronome) { IsBackground = true, Name = "player clock", Priority = ThreadPriority.AboveNormal };
            metronome.Start();
        }
        else if (!wantTicks)
        {
            metronome = null;       // the thread sees this and ends
        }
    }

    /// <summary>
    /// Asks the window thread to run OnTick about every millisecond while pictures are coming.
    /// WPF's own render ticks arrive too unevenly to show 60 fps video smoothly.
    /// </summary>
    void Metronome()
    {
        var self = Thread.CurrentThread;
        TimerResolution.Begin();
        try
        {
            while (metronome == self && !closed)
            {
                Thread.Sleep(1);
                if (Interlocked.Exchange(ref tickQueued, 1) == 0)
                    Dispatcher.BeginInvoke(DispatcherPriority.Send, () =>
                    {
                        tickQueued = 0;
                        if (metronome == self)
                            OnTick();
                    });
            }
        }
        finally
        {
            TimerResolution.End();
        }
    }

    void Show(Picture picture)
    {
        var current = stream!;
        VideoView.Present(picture.Pixels, current.Width, current.Height, area.Width, area.Height);
        // The surface repaints from the picture it shows, so hand back the one before it instead.
        if (onScreen != null)
            current.Recycle(onScreen);
        onScreen = picture;
        Drawn++;
        if (!scrubbing)
        {
            offset = picture.Frame;
            DrawPosition();
        }
    }

    void DrawPosition()
    {
        var clip = files.Clip;
        if (clip == null || stateShown == null)
        {
            SeekBar.Value = 0;
            ClockText.Text = "";
            return;
        }
        SeekBar.Value = offset / (double)Math.Max(1, clip.Count - 1);
        ClockText.Text = $"{clip.Times[offset]:0.00} / {clip.Duration:0.00} s   frame {files.SourceFirst + offset + 1}";
    }

    /// <summary>The current position within the copy, for tests.</summary>
    public int Offset => offset;
    public string State => mode.ToString();
    public double SoundPosition => sound?.Position ?? 0;
    public string Note => NoteText.Text;

    Picture? NextPicture() => pending ??= stream?.TryTake();

    static readonly Stopwatch TickClock = Stopwatch.StartNew();

    /// <summary>Runs about every millisecond while pictures are coming.</summary>
    void OnTick()
    {
        TickTimes.Add(TickClock.Elapsed.TotalMilliseconds);

        if (mode == Mode.Still && NextPicture() is Picture still)
        {
            Show(still);
            Halt();
            SetMode(Mode.Stopped);
        }
        else if (mode == Mode.Buffering && NextPicture() != null)
        {
            clockBase = files.Clip!.Times[offset];
            sound?.Play(clockBase);
            clockStart.Restart();
            lastSync = TimeSpan.Zero;
            SetMode(Mode.Playing);
            WakeControls();
        }
        if (mode == Mode.Playing)
            Advance();
    }

    void Advance()
    {
        var elapsed = clockBase + clockStart.Elapsed.TotalSeconds;
        // Keep pictures with the sound. The sound card reports its position in coarse steps,
        // so follow it gently instead of jumping to every value: a jump would skip frames.
        if (sound != null && clockStart.Elapsed - lastSync > SyncInterval && sound.Playing)
        {
            lastSync = clockStart.Elapsed;
            var drift = sound.Position - elapsed;
            var correction = Math.Abs(drift) > 0.06 ? drift : drift * 0.2;
            clockBase += correction;
            elapsed += correction;
        }
        var clip = files.Clip!;
        Picture? due = null;
        while (NextPicture() is Picture next && clip.Times[next.Frame] <= elapsed)
        {
            if (due != null)
            {
                Dropped++;                  // too late to be worth showing
                stream!.Recycle(due);
            }
            due = next;
            pending = null;
        }
        if (due != null)
            Show(due);
        if (elapsed >= clip.Duration && stream is { Finished: true, Empty: true } && pending == null)
        {
            Pause();
            offset = 0;                     // PLAY starts again from the beginning
        }
    }

    void Shutdown()
    {
        closed = true;
        renderCancel.Cancel();
        foreach (var timer in new[] { idleTimer, hideTimer, volumeTimer, resizeTimer })
            timer.Stop();
        Halt();
        SetMode(Mode.Stopped);
        UnloadSound();
        app.MasterChanged -= FollowMainVolume;
    }
}
