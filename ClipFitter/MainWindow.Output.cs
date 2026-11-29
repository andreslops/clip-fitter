using System.IO;
using System.Windows;
using ClipFitter.Media;
using ClipFitter.Ui;
using Microsoft.Win32;

namespace ClipFitter;

// The OUTPUT panel and the actions: size limit, file name, encoding and the preview player.
public partial class MainWindow
{
    Task? encoding;
    CancellationTokenSource? encodeCancel;

    /// <summary>The user picked or typed a file name, so stop suggesting one.</summary>
    bool outputChosen;

    /// <summary>The rendered preview and its sound, in a temporary folder.</summary>
    public PreviewFiles PreviewFiles { get; } = new();

    PlayerWindow? player;

    void BuildOutput()
    {
        // Say which encoder is in use: the CPU one is noticeably slower.
        OutputBox.Hint = (Tools.VideoEncoder == H264Encoder.X264 ? "x264 H.264 on the CPU (no NVENC)" : "NVENC H.264") +
            ", same size and frame rate";
        RestoreSizeLimit();
        SizeBox.TextChanged += (_, _) => UpdateEstimate();
        OutputPathBox.PreviewTextInput += (_, _) => outputChosen = true;

        // Remember the size limit for next time once the user is done typing it.
        SizeBox.LostKeyboardFocus += (_, _) => SaveSizeLimit();
        Closed += (_, _) => SaveSizeLimit();
    }

    /// <summary>Puts the size limit from the last run back in the field.</summary>
    void RestoreSizeLimit()
    {
        var saved = Settings.Load().SizeLimit;
        var typed = SizeBox.Text;
        SizeBox.Text = saved;
        if (TargetBytes() == null)      // not a usable number: keep the default
            SizeBox.Text = typed;
    }

    void SaveSizeLimit()
    {
        var settings = Settings.Load();
        var limit = SizeBox.Text.Trim();
        if (TargetBytes() == null || settings.SizeLimit == limit)
            return;
        settings.SizeLimit = limit;
        settings.Save();
    }

    /// <summary>The size limit in bytes, or null while the field does not hold a usable number.</summary>
    public long? TargetBytes() => CopyDefaults.SizeLimitBytes(SizeBox.Text);

    /// <summary>What would be encoded right now, or null without a video or a size limit.</summary>
    public EncodeJob? CurrentJob() =>
        Video != null && TargetBytes() is long target
            ? new EncodeJob(Video, frames[0], frames[1], target, Audio.Copy())
            : null;

    void UpdateEstimate()
    {
        if (Video == null)
            return;
        var (first, last) = Selection;
        var seconds = Video.EndTime(last) - Video.StartTime(first);
        SelectionText.Text = $"selection: frames {first + 1} .. {last + 1}   ({last - first + 1} frames, {seconds:0.000} s)";

        if (CurrentJob() is not EncodeJob job)
        {
            EstimateText.Text = "enter a size in MB";
            EstimateText.Foreground = Palette.End;
            return;
        }
        if (!outputChosen && encoding == null)
            OutputPathBox.Text = DefaultOutput();
        var (bps, _) = Encoder.PlanBitrate(job);
        if (bps < Encoder.MinVideoBitrate)
        {
            EstimateText.Text = "too long for this size";
            EstimateText.Foreground = Palette.End;
            return;
        }
        // Bits per pixel per frame: a rough guide to how the copy will look.
        var quality = bps / (Video.Width * Video.Height * Video.Fps);
        EstimateText.Text = $"video bitrate about {bps / 1e6:0.00} Mbps" + (quality < 0.04 ? "   !! expect blocking" : "");
        EstimateText.Foreground = quality < 0.04 ? Palette.Warn : Palette.Text;
    }

    string DefaultOutput() => CopyDefaults.OutputPath(Video!.Path, SizeBox.Text);

    void BrowseClicked(object sender, RoutedEventArgs e)
    {
        var current = OutputPathBox.Text;
        var dialog = new SaveFileDialog
        {
            Title = "Save copy as", DefaultExt = ".mp4", Filter = "MP4 video|*.mp4",
            InitialDirectory = Path.GetDirectoryName(current), FileName = Path.GetFileName(current),
        };
        if (dialog.ShowDialog(this) == true)
        {
            OutputPathBox.Text = dialog.FileName;
            outputChosen = true;
        }
    }

    // ---- encoding

    void CreateClicked(object sender, RoutedEventArgs e)
    {
        ApplyTypedFields();
        var output = OutputPathBox.Text.Trim();
        if (CurrentJob() is not EncodeJob job || output.Length == 0)
        {
            Dialog.ShowError(this, "Clip Fitter", "Set a size limit and a file name.");
            return;
        }
        if (!output.EndsWith(".mp4", StringComparison.OrdinalIgnoreCase))
            output += ".mp4";
        try
        {
            output = Path.GetFullPath(output);
        }
        catch (Exception error) when (error is ArgumentException or NotSupportedException or PathTooLongException)
        {
            Dialog.ShowError(this, "Clip Fitter", "That file name cannot be used.\n\n" + error.Message);
            return;
        }
        if (File.Exists(output))
        {
            if (string.Equals(output, job.Video.Path, StringComparison.OrdinalIgnoreCase))
            {
                Dialog.ShowError(this, "Clip Fitter", "Choose a different name: that is the original.");
                return;
            }
            if (!Dialog.Ask(this, "Clip Fitter", "Replace the existing file?\n\n" + output))
                return;
        }
        OutputPathBox.Text = output;
        StartEncoding(job, output);
    }

    void StartEncoding(EncodeJob job, string output)
    {
        encodeCancel = new CancellationTokenSource();
        var cancel = encodeCancel.Token;
        ProgressBar.Value = 0;
        Say("encoding...", Palette.Text);
        frameCache?.SetQuiet(true);     // leave the CPU to the encode

        encoding = Task.Run(() => Encoder.Encode(job, output,
            (fraction, attempt) => Dispatcher.BeginInvoke(() => ShowProgress(fraction, attempt, cancel)), cancel));
        SetReady();
        encoding.ContinueWith(done => Dispatcher.BeginInvoke(() => EncodingFinished(done, output)));
    }

    void ShowProgress(double fraction, int attempt, CancellationToken cancel)
    {
        if (cancel.IsCancellationRequested)
            return;
        ProgressBar.Value = fraction;
        Say("encoding..." + (attempt > 1 ? $"  (attempt {attempt}: lowering the bitrate to fit)" : ""), Palette.Text);
    }

    void EncodingFinished(Task done, string output)
    {
        encoding = null;
        frameCache?.SetQuiet(false);
        SetReady();
        if (done.IsCompletedSuccessfully)
        {
            var size = ((Task<long>)done).Result;
            ProgressBar.Value = 1;
            Say($"done: {size / (double)Tools.MB:0.00} MB -> {Path.GetFileName(output)}", Palette.Start);
            outputChosen = false;
            OutputPathBox.Text = DefaultOutput();
        }
        else if (done.IsCanceled || done.Exception?.InnerException is OperationCanceledException)
        {
            ProgressBar.Value = 0;
            Say("cancelled: no file was written");
        }
        else
        {
            ProgressBar.Value = 0;
            Say("encoding failed", Palette.End);
            Dialog.ShowError(this, "Encoding failed", done.Exception?.InnerException?.Message ?? "Unknown error");
        }
    }

    void CancelClicked(object sender, RoutedEventArgs e) => encodeCancel?.Cancel();

    // ---- preview player

    void PlayClicked(object sender, RoutedEventArgs e) => OpenPlayer();

    public PlayerWindow? Player => player;

    public void OpenPlayer()
    {
        if (Video == null || loading)
            return;
        ApplyTypedFields();
        if (player == null)
        {
            player = new PlayerWindow(this);
            player.Closed += (_, _) => player = null;
            player.Show();
        }
        player.Activate();
        player.UpdateLayout();          // so the picture area has its real size
        player.Restart();
    }

    void ClosePlayer() => player?.Close();
}
