#if DEBUG
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using ClipFitter.Media;

namespace ClipFitter;

/// <summary>
/// Debug builds only: drives the real window and reports timings.
/// Run: ClipFitter.exe --selftest video.mp4 report.txt
/// </summary>
static class SelfTest
{
    [DllImport("winmm.dll")]
    internal static extern int timeBeginPeriod(int milliseconds);

    [DllImport("user32.dll")] internal static extern IntPtr SendMessage(IntPtr hwnd, int message, IntPtr wParam, IntPtr lParam);

    public static Task Run(MainWindow window, string video, string report) => window.RunSelfTest(video, report);

    [DllImport("user32.dll")] static extern IntPtr GetDC(IntPtr hwnd);
    [DllImport("user32.dll")] static extern int ReleaseDC(IntPtr hwnd, IntPtr dc);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr hwnd, out Rect32 rect);
    [DllImport("gdi32.dll")] static extern IntPtr CreateCompatibleDC(IntPtr dc);
    [DllImport("gdi32.dll")] static extern IntPtr CreateCompatibleBitmap(IntPtr dc, int w, int h);
    [DllImport("gdi32.dll")] static extern IntPtr SelectObject(IntPtr dc, IntPtr obj);
    [DllImport("gdi32.dll")] static extern bool BitBlt(IntPtr dst, int x, int y, int w, int h, IntPtr src, int sx, int sy, int rop);
    [DllImport("gdi32.dll")] static extern bool DeleteObject(IntPtr obj);
    [DllImport("gdi32.dll")] static extern bool DeleteDC(IntPtr dc);
    struct Rect32 { public int Left, Top, Right, Bottom; }

    /// <summary>Captures what is really on screen under a window, native child windows included.</summary>
    public static void ScreenShot(Window window, string path)
    {
        GetWindowRect(new System.Windows.Interop.WindowInteropHelper(window).Handle, out var r);
        int w = r.Right - r.Left, h = r.Bottom - r.Top;
        var screen = GetDC(IntPtr.Zero);
        var memory = CreateCompatibleDC(screen);
        var bitmap = CreateCompatibleBitmap(screen, w, h);
        var old = SelectObject(memory, bitmap);
        BitBlt(memory, 0, 0, w, h, screen, r.Left, r.Top, 0x00CC0020);   // SRCCOPY
        SelectObject(memory, old);
        var source = System.Windows.Interop.Imaging.CreateBitmapSourceFromHBitmap(bitmap, IntPtr.Zero, Int32Rect.Empty,
            BitmapSizeOptions.FromEmptyOptions());
        DeleteObject(bitmap);
        DeleteDC(memory);
        ReleaseDC(IntPtr.Zero, screen);
        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(source));
        using var file = File.Create(path);
        encoder.Save(file);
    }

    /// <summary>
    /// Encodes selections of real videos and reports how many attempts each needed to fit.
    /// Run: ClipFitter.exe --fittest report.txt video.mp4 [video.mp4 ...]
    /// Each video gets 3, 5 and 8 s selections at 8, 10 and 20 MB; copies go to the temp folder and are deleted.
    /// </summary>
    public static async Task FitTest(string report, IEnumerable<string> videos)
    {
        var lines = new StringBuilder();
        void Log(string line) { lines.AppendLine(line); File.WriteAllText(report, lines.ToString()); }
        var output = Path.Combine(Path.GetTempPath(), "clipfitter-fittest.mp4");
        Log($"encoder: {Tools.VideoEncoder}");
        int jobs = 0, retried = 0;
        foreach (var path in videos)
        {
            var video = await Task.Run(() => new Video(path));
            foreach (var (start, seconds, mb) in new[] { (2.0, 5.0, 10), (7.0, 5.0, 10), (1.0, 8.0, 10), (3.0, 3.0, 8), (0.0, 12.0, 20) })
            {
                var first = video.FrameAtStart(start);
                var last = video.FrameAtEnd(Math.Min(video.Duration, start + seconds));
                var job = new EncodeJob(video, first, last, mb * Tools.MB, new AudioMix(video.Audio.Count));
                var attempts = 0;
                var size = await Task.Run(() => Media.Encoder.Encode(job, output, (_, attempt) => attempts = Math.Max(attempts, attempt), default));
                File.Delete(output);
                jobs++;
                retried += attempts > 1 ? 1 : 0;
                Log($"{Path.GetFileName(path),-40} {start,4:0.#}s +{job.Seconds,5:0.00}s {mb,3} MB: " +
                    $"{size / (double)Tools.MB,6:0.00} MB ({100.0 * size / job.TargetBytes:0.0}%), attempts {attempts}");
            }
        }
        Log($"{retried} of {jobs} needed more than one attempt");
        Log("done");
    }

    /// <summary>Puts test windows on a monitor other than the main one, so tests do not cover it.</summary>
    public static void PlaceOnOtherMonitor(Window window)
    {
        var monitors = Ui.Screens.All();
        var (area, _) = monitors.FirstOrDefault(m => !m.Primary);
        if (area.Width == 0)
            area = monitors[0].WorkArea;
        var scale = VisualTreeHelper.GetDpi(window).DpiScaleX;
        var width = double.IsNaN(window.Width) ? window.ActualWidth : window.Width;
        window.Left = (area.X + Math.Max(0, (area.Width - width * scale) / 2)) / scale;
        window.Top = (area.Y + 10) / scale;
    }
}

public partial class MainWindow
{
    internal async Task RunSelfTest(string videoPath, string reportPath)
    {
        var report = new StringBuilder();
        void Log(string line)
        {
            report.AppendLine(line);
            File.WriteAllText(reportPath, report.ToString());
        }
        async Task<bool> Until(Func<bool> condition, double seconds = 60)
        {
            var clock = Stopwatch.StartNew();
            while (clock.Elapsed.TotalSeconds < seconds)
            {
                if (condition())
                    return true;
                await Task.Delay(1);
            }
            return false;
        }
        async Task Wait(double seconds) => await Until(() => false, seconds);
        async Task<double> TimeToShow(Action change, int side, Func<int> expected)
        {
            var clock = Stopwatch.StartNew();
            change();
            var ok = await Until(() => shownFrame[side] == expected(), 10);
            return ok ? clock.Elapsed.TotalMilliseconds : double.NaN;
        }
        void Key(Key key)
        {
            var source = PresentationSource.FromVisual(this)!;
            var target = (IInputElement?)Keyboard.FocusedElement ?? this;
            target.RaiseEvent(new KeyEventArgs(Keyboard.PrimaryDevice, source, 0, key) { RoutedEvent = Keyboard.PreviewKeyDownEvent });
        }
        void Shot(Window window, string name)
        {
            // A real screen grab: it shows native child windows and the rounded window shape.
            {
                SelfTest.ScreenShot(window, Path.Combine(Path.GetDirectoryName(reportPath)!, name));
                return;
            }
            var dpi = VisualTreeHelper.GetDpi(window);
            var bitmap = new RenderTargetBitmap((int)(window.ActualWidth * dpi.DpiScaleX), (int)(window.ActualHeight * dpi.DpiScaleY),
                96 * dpi.DpiScaleX, 96 * dpi.DpiScaleY, PixelFormats.Pbgra32);
            bitmap.Render(window);
            var encoder = new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(bitmap));
            using var file = File.Create(Path.Combine(Path.GetDirectoryName(reportPath)!, name));
            encoder.Save(file);
        }

        try
        {
            SelfTestTimer();
            var clock = Stopwatch.StartNew();
            Load(videoPath);
            await Until(() => Video != null && !loading);
            var video = Video!;
            Log($"ffmpeg: {Tools.Ffmpeg}, encoder: {Tools.VideoEncoder}");
            Log($"output panel hint: {OutputBox.Hint}");
            Log($"loaded in {clock.ElapsedMilliseconds} ms: {video.Width}x{video.Height} {video.Count} frames {video.Fps:0.##} fps");

            Log("--- start/end previews (ms until the picture is on screen)");
            clock.Restart();
            await Until(() => frameCache!.TryGet(0) != null, 20);
            var inCache = clock.ElapsedMilliseconds;
            await Until(() => shownFrame[0] == 0, 20);
            Log($"first frame after loading: decoded at {inCache}, on screen at {clock.ElapsedMilliseconds}");
            Log($"last frame, cold: {await TimeToShow(() => { }, 1, () => video.Count - 1):0}");
            var cold = new List<double>();
            var jumps = new Random(5);
            for (var i = 0; i < 6; i++)
            {
                var target = jumps.Next(video.Count);
                var standIn = frameCache!.TryGetNearest(target) is var (near, _) ? Math.Abs(near - target) : -1;
                Log($"  jump to {target}: stand-in {standIn} frames away shown at once");
                cold.Add(await TimeToShow(() => SetFrame(1, target), 1, () => frames[1]));
                await Wait(0.3);
            }
            Log($"6 jumps to far frames (drag on the timeline): {string.Join(" ", cold.Select(s => s.ToString("0")))}");
            var middle = video.Count / 2;
            Log($"jump to middle, cold: {await TimeToShow(() => SetFrame(0, middle), 0, () => middle):0}");
            var steps = new List<double>();
            for (var i = 0; i < 20; i++)
            {
                steps.Add(await TimeToShow(() => StepBy(0, new Ui.Step(1, 0)), 0, () => frames[0]));
                await Wait(0.033);      // key repeat speed
            }
            Log($"20 x Right: {string.Join(" ", steps.Select(s => s.ToString("0")))}");
            var far = video.Count * 3 / 4;
            var trace = new System.Collections.Concurrent.ConcurrentQueue<string>();
            var traceClock = Stopwatch.StartNew();
            FrameCache.Trace = line => trace.Enqueue($"    {traceClock.ElapsedMilliseconds,6} {line}");
            Log($"jump to 3/4, cold: {await TimeToShow(() => SetFrame(1, far), 1, () => far):0}");
            steps.Clear();
            for (var i = 0; i < 20; i++)
            {
                steps.Add(await TimeToShow(() => StepBy(1, new Ui.Step(-1, 0)), 1, () => frames[1]));
                await Wait(0.033);
            }
            Log($"20 x Left: {string.Join(" ", steps.Select(s => s.ToString("0")))}");
            FrameCache.Trace = null;
            foreach (var line in trace.Take(40))
                Log(line);
            clock.Restart();
            var readyBefore = frameCache!.ReadyCount;
            await Until(() => frameCache!.ReadyCount == video.Count, 60);
            var filled = frameCache!.ReadyCount - readyBefore;
            Log($"filling in: {frameCache.ReadyCount}/{video.Count} cached after {clock.ElapsedMilliseconds} ms more " +
                $"({filled * 1000.0 / Math.Max(1, clock.ElapsedMilliseconds):0} frames/s)");
            if (Environment.GetCommandLineArgs().Contains("--previews-only"))
            {
                Log("done");
                Application.Current.Shutdown();
                return;
            }
            var random = new Random(1);
            steps.Clear();
            for (var i = 0; i < 20; i++)
            {
                var target = random.Next(video.Count);
                steps.Add(await TimeToShow(() => SetFrame(0, target), 0, () => frames[0]));
            }
            Log($"20 random jumps when cached: max {steps.Max():0.0}, mean {steps.Average():0.0}");

            Log("--- arrow keys");
            SetFrame(0, 10);
            SetFrame(1, video.Count - 11);
            Pick(StartCard);
            Key(System.Windows.Input.Key.Right); Key(System.Windows.Input.Key.Right); Key(System.Windows.Input.Key.Right);
            Log($"start clicked, 3x Right: {frames[0]} (expect 13), {frames[1]}");
            Pick(EndCard);
            Key(System.Windows.Input.Key.Left);
            Log($"end clicked, Left: {frames[1]} (expect {video.Count - 12}), active {active}");
            EndCard.FrameBox.Focus();
            Key(System.Windows.Input.Key.Left);
            Log($"end frame field, Left: {frames[1]} (expect {video.Count - 13}), field {EndCard.FrameBox.Text}");
            var before = (frames[0], frames[1]);
            SizeBox.Focus();
            Key(System.Windows.Input.Key.Left);
            Log($"size field, Left leaves frames alone: {before == (frames[0], frames[1])}");
            StartCard.FrameBox.Focus();
            StartCard.FrameBox.Text = "40";
            Log($"typed 40 in start field: preview shows {wantedFrame[0] + 1}, selection still {frames[0] + 1}");
            Key(System.Windows.Input.Key.Enter);
            Log($"Enter applies it: {frames[0] + 1}");
            Pick(StartCard);
            Shot(this, "shot_main.png");

            Log("--- size limit is remembered");
            Log($"no settings file: field shows {SizeBox.Text} (expect 20)");
            SizeBox.Focus();
            SizeBox.Text = "12.5";
            StartCard.FrameBox.Focus();         // leaving the field saves it
            Log($"typed 12.5 and left the field: saved {Settings.Load().SizeLimit} (expect 12.5)");
            SizeBox.Focus();
            SizeBox.Text = "abc";
            StartCard.FrameBox.Focus();
            Log($"typed abc and left the field: saved {Settings.Load().SizeLimit} (expect 12.5)");
            SizeBox.Text = "20";
            RestoreSizeLimit();
            Log($"next run: field shows {SizeBox.Text} (expect 12.5)");
            File.WriteAllText(Settings.FilePath, "{ not json");
            SizeBox.Text = "20";
            RestoreSizeLimit();
            Log($"damaged settings file: field shows {SizeBox.Text} (expect 20)");
            Pick(StartCard);

            Log($"mix on by default: {MixToggle.IsChecked}, {Audio.Mix} (expect True, True)");

            Log("--- right-click menu button");
            Log($"before: \"{MenuButton.Content}\", enabled {MenuButton.IsEnabled} (expect ADD..., True)");
            MenuButton.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));
            using (var entry = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(ShellMenu.KeyFor(".mkv") + @"\command"))
                Log($".mkv command: {entry?.GetValue(null)}");
            using (var entry = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(ShellMenu.KeyFor(".mov", "ClipFitterCompress") + @"\command"))
                Log($".mov compress command: {entry?.GetValue(null)}");
            Log($"after: \"{MenuButton.Content}\", enabled {MenuButton.IsEnabled}, added {ShellMenu.IsAdded()} (expect IN..., False, True)");
            Shot(this, "shot_menu.png");
            Microsoft.Win32.Registry.CurrentUser.DeleteSubKeyTree(ShellMenu.ClassesKey, throwOnMissingSubKey: false);

            Log("--- encode");
            SetFrame(0, 30);
            SetFrame(1, Math.Min(video.Count - 1, 30 + 299));
            SizeBox.Text = "8";
            var output = Path.Combine(Path.GetTempPath(), "clipfitter-selftest.mp4");
            clock.Restart();
            StartEncoding(CurrentJob()!, output);
            await Until(() => encoding == null, 300);
            var copy = new Video(output);
            Log($"{StatusText.Text}: {new FileInfo(output).Length} bytes (limit 8000000), {copy.Count} frames (expect 300), " +
                $"{copy.Width}x{copy.Height}, {clock.ElapsedMilliseconds} ms");
            File.Delete(output);

            Log("--- player");
            clock.Restart();
            OpenPlayer();
            var p = player!;
            await Until(() => p.State == "Playing", 120);
            Log($"rendered and playing in {clock.ElapsedMilliseconds} ms; {PreviewFiles.Size / (double)Media.Tools.MB:0.00} MB, " +
                $"note \"{p.Note}\" (expect empty)");
            async Task Measure(string name)
            {
                p.Restart();
                await Until(() => p.State == "Playing");
                p.Drawn = p.Dropped = 0;
                p.TickTimes.Clear();
                var t = Stopwatch.StartNew();
                await Wait(2.5);
                var took = t.Elapsed.TotalSeconds;
                var drift = PreviewFiles.Clip!.Times[p.Offset] - p.SoundPosition;
                var gaps = p.TickTimes.Zip(p.TickTimes.Skip(1), (a, b) => b - a).ToList();
                Log($"  ticks {gaps.Count / took:0}/s, gaps over 20 ms: {gaps.Count(g => g > 20)}, longest {gaps.DefaultIfEmpty().Max():0} ms");
                Log($"{name}: picture {p.PictureSize()}, drew {p.Drawn / took:0.0} fps, dropped {p.Dropped}, video-audio {drift * 1000:+0;-0} ms");
            }
            var raw = Stopwatch.StartNew();
            var rawFrames = 0;
            using (var rawStream = new FrameStream(PreviewFiles.Clip!, 0, PreviewFiles.Clip!.Count - 1, 1920, 1080))
            {
                while (!(rawStream.Finished && rawStream.Empty) && raw.Elapsed.TotalSeconds < 20)
                {
                    if (rawStream.TryTake() is { } picture) { rawFrames++; rawStream.Recycle(picture); }
                    else await Task.Delay(1);
                }
            }
            Log($"raw 1080p frame pipe: {rawFrames / raw.Elapsed.TotalSeconds:0} frames/s");
            await Measure("windowed");
            Shot(p, "shot_player.png");
            p.Toggle();
            var pausedAt = p.Offset;
            await Wait(0.5);
            Log($"pause holds position: {p.State} {p.Offset == pausedAt}");
            p.StepFrames(1);
            await Until(() => p.State == "Stopped");
            Log($"frame step: {pausedAt} -> {p.Offset}");
            p.Scrub(0.5, false);
            await Wait(0.3);
            p.Scrub(0.5, true);
            await Until(() => p.State == "Stopped");
            Log($"seek bar to 50%: {p.Offset} of {PreviewFiles.Clip!.Count}");
            p.Jump(-PlayerWindow.JumpSeconds);
            await Until(() => p.State == "Stopped");
            Log($"Left jumps back {PlayerWindow.JumpSeconds} s: {p.Offset} (expect 0, the clip is shorter)");
            p.Jump(1.0);
            await Until(() => p.State == "Stopped");
            Log($"jump +1s: {p.Offset} (expect {(int)Math.Round(PreviewFiles.Clip!.Fps)})");
            p.ToggleFullscreen();
            await Wait(1.0);
            await Measure("fullscreen");
            p.Restart();
            await Wait(3.2);
            Log($"controls hidden in fullscreen while playing: {!p.ControlsVisible}");
            Shot(p, "shot_fullscreen.png");
            p.ToggleFullscreen();
            await Wait(0.5);
            Log($"left fullscreen: {!p.Fullscreen} {p.ActualWidth:0}x{p.ActualHeight:0}");

            p.Pause();
            var clipPath = PreviewFiles.Clip!.Path;
            var level = Loudness(PreviewFiles.Wav!);
            p.VolumeSlider_Set(50);
            await Until(() => PreviewFiles.SoundKey == Audio.Key() && p.State != "Rendering", 60);
            await Wait(0.5);
            Log($"volume 50%: {Loudness(PreviewFiles.Wav!) - level:+0.0;-0.0} dB, picture re-rendered: {PreviewFiles.Clip!.Path != clipPath}, " +
                $"main slider {MasterSlider.Percent}%");

            // Real wheel messages: to the window (title bar, controls) and to the picture surface.
            var frame = new System.Windows.Interop.WindowInteropHelper(p).Handle;
            var surfaceWindow = p.VideoView.Handle;
            string Wheel(IntPtr target, int delta)
            {
                SelfTest.SendMessage(target, 0x020A, (IntPtr)(delta << 16), IntPtr.Zero);
                return $"{MasterSlider.Percent}%";
            }
            Log($"wheel up on window {Wheel(frame, 120)} (expect 55%), up on picture {Wheel(surfaceWindow, 120)} (expect 60%), " +
                $"down on picture {Wheel(surfaceWindow, -120)} (expect 55%), down on window {Wheel(frame, -120)} (expect 50%)");
            Log($"two half notches: {Wheel(frame, 60)} (expect 50%), {Wheel(frame, 60)} (expect 55%)");
            Wheel(frame, -120);
            await Until(() => PreviewFiles.SoundKey == Audio.Key() && p.State != "Rendering", 60);
            SetFrame(0, 60);
            await Wait(0.3);
            Log($"after changing the start: {p.Note}");
            p.Play();
            await Until(() => p.State == "Playing", 120);
            Log($"re-rendered: {PreviewFiles.Clip!.Path != clipPath}, {PreviewFiles.Clip.Count} frames");
            var folder = PreviewFiles.Folder;
            p.Close();
            OpenPlayer();
            Log($"reopen reuses render: {player!.State is "Buffering" or "Playing"}");
            player.Close();
            Log($"no errors so far");
            ShutDown();
            Log($"temp folder removed: {folder != null && !Directory.Exists(folder)}");
        }
        catch (Exception error)
        {
            Log("FAILED: " + error);
        }
        Log("done");
        Application.Current.Shutdown();
    }

    static void SelfTestTimer() => SelfTest.timeBeginPeriod(1);    // 1 ms timer steps for precise timings

    static double Loudness(string wav)
    {
        var bytes = File.ReadAllBytes(wav);
        double sum = 0;
        var count = 0;
        for (var i = 44; i + 1 < bytes.Length; i += 2, count++)
        {
            double sample = BitConverter.ToInt16(bytes, i);
            sum += sample * sample;
        }
        return 20 * Math.Log10(Math.Sqrt(sum / Math.Max(1, count)) / 32768);
    }
}

public partial class PlayerWindow
{
    internal void VolumeSlider_Set(int percent)
    {
        VolumeSlider.Percent = percent;
        VolumeChanged(percent / 100.0);
    }
}
#endif
