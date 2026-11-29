using System.Diagnostics;
using System.IO;

namespace ClipFitter.Media;

/// <summary>The part of a video to copy, and the size the copy must fit in.</summary>
public sealed record EncodeJob(Video Video, int First, int Last, long TargetBytes, AudioMix Audio)
{
    public int Frames => Last - First + 1;
    public double Seconds => Video.EndTime(Last) - Video.StartTime(First);
}

/// <summary>The ways of encoding H.264, best first.</summary>
public enum H264Encoder
{
    /// <summary>NVIDIA's hardware encoder.</summary>
    Nvenc,

    /// <summary>The same without the features older NVIDIA cards lack.</summary>
    NvencOlder,

    /// <summary>On the CPU: works on any PC, but is slower.</summary>
    X264,
}

/// <summary>
/// Turns a selection into an H.264 copy that fits in the size limit, using
/// <see cref="Tools.VideoEncoder"/>.
/// </summary>
public static class Encoder
{
    /// <summary>With two passes, the share of the progress bar given to the first.</summary>
    const double FirstPassShare = 0.35;

    /// <summary>Below this the picture falls apart, so the job is refused instead.</summary>
    public const int MinVideoBitrate = 100_000;
    const int MaxAttempts = 6;

    /// <summary>Share of the size limit planned for, leaving room for the container.</summary>
    const double SizeMargin = 0.965;

    /// <summary>The same for x264, which lands closer to its target and so needs more headroom.</summary>
    const double SizeMarginX264 = 0.95;

    static double Margin => Tools.VideoEncoder == H264Encoder.X264 ? SizeMarginX264 : SizeMargin;

    /// <summary>
    /// The rate-control buffer, in seconds of video bitrate. The bitrate never peaks above the
    /// average, so the video can come out at most this much larger than planned. Letting it
    /// peak higher made 3-10 s selections of fast footage overshoot by up to 20%, which meant
    /// a second encode almost every time; capping it measured the same quality (VMAF).
    /// </summary>
    const double BufferSeconds = 0.5;

    /// <summary>Stops boosted or mixed audio from clipping.</summary>
    const string Limiter = "alimiter=limit=0.97:level=disabled:latency=1";

    // ---- planning

    /// <summary>AAC bitrate per output track, lower when the size budget is tight.</summary>
    public static int AudioBitrateEach(int tracks, long targetBytes, double seconds)
    {
        if (tracks == 0)
            return 0;
        var share = targetBytes * 8 / seconds * 0.12 / tracks;
        return (int)Math.Clamp(share, 48_000, 192_000);
    }

    /// <summary>Returns (video bits/s, audio bits/s per track) for the job.</summary>
    public static (int Video, int AudioEach) PlanBitrate(EncodeJob job)
    {
        var tracks = job.Audio.OutputTracks();
        var each = AudioBitrateEach(tracks, job.TargetBytes, job.Seconds);
        // NVENC's buffer can add up to BufferSeconds of bitrate on top of the average, so plan
        // for it: then the first attempt fits instead of overshooting short selections.
        // x264's two passes hit the average, so they need no such reserve.
        var buffer = Tools.VideoEncoder == H264Encoder.X264 ? 0 : BufferSeconds;
        var videoBits = job.TargetBytes * Margin * 8 - each * tracks * job.Seconds;
        var bps = videoBits / (job.Seconds + buffer);
        // No point in spending far more than the source did.
        if (job.Video.Bitrate > 0)
            bps = Math.Min(bps, job.Video.Bitrate * (job.Video.Codec == "h264" ? 1.2 : 2.0));
        return ((int)bps, each);
    }

    // ---- ffmpeg arguments

    /// <summary>Arguments that select, level and mix the audio tracks.</summary>
    public static List<string> AudioArguments(Video video, AudioMix audio, int bitrateEach)
    {
        var kept = audio.Kept();
        if (kept.Length == 0)
            return ["-an"];

        var mixing = audio.Mix && kept.Length > 1;
        var filters = new List<string>();
        var maps = new List<string>();
        var mixInputs = new List<string>();
        foreach (var track in kept)
        {
            var gain = audio.Volume[track] * audio.Master;
            if (!mixing && Math.Abs(gain - 1) < 1e-6)
            {
                maps.Add($"0:a:{track}");       // untouched track, no filter needed
                continue;
            }
            var chain = new List<string> { "aresample=async=1:first_pts=0" };   // keeps late tracks in sync
            if (mixing)
            {
                chain.Add("aformat=sample_fmts=fltp:sample_rates=48000:channel_layouts=stereo");
                chain.Add($"volume={Tools.Num(gain, 4)}:precision=float");
            }
            else
            {
                chain.Add($"aformat=sample_fmts=fltp,volume={Tools.Num(gain, 4)}:precision=float");
                if (gain > 1)
                    chain.Add(Limiter);
            }
            filters.Add($"[0:a:{track}]{string.Join(",", chain)}[a{track}]");
            (mixing ? mixInputs : maps).Add($"[a{track}]");
        }
        if (mixing)
        {
            filters.Add($"{string.Concat(mixInputs)}amix=inputs={mixInputs.Count}:duration=longest:normalize=0,{Limiter}[mix]");
            maps = ["[mix]"];
        }

        var arguments = new List<string>();
        if (filters.Count > 0)
            arguments.AddRange(["-filter_complex", string.Join(";", filters)]);
        foreach (var target in maps)
            arguments.AddRange(["-map", target]);
        arguments.AddRange(["-c:a", "aac", "-b:a", bitrateEach.ToString()]);
        if (mixing)
        {
            arguments.AddRange(["-metadata:s:a:0", "title=Mix"]);
        }
        else
        {
            for (var position = 0; position < kept.Length; position++)
            {
                var title = video.Audio[kept[position]].Title;
                if (title.Length > 0)
                    arguments.AddRange([$"-metadata:s:a:{position}", $"title={title}"]);
            }
        }
        return arguments;
    }

    /// <summary>The video codec and its quality options (everything but the bitrate).</summary>
    public static string[] CodecArguments(H264Encoder encoder)
    {
        // "fast" matched NVENC's quality at the same size in about half the time of "medium".
        if (encoder == H264Encoder.X264)
            return ["-c:v", "libx264", "-preset", "fast", "-profile:v", "high"];

        string[] nvenc =
        [
            "-c:v", "h264_nvenc", "-preset", "p7", "-tune", "hq", "-profile:v", "high",
            "-rc", "vbr", "-multipass", "fullres", "-spatial-aq", "1", "-rc-lookahead", "32", "-bf", "3",
        ];
        return encoder == H264Encoder.NvencOlder
            ? nvenc
            : [.. nvenc, "-temporal-aq", "1", "-b_ref_mode", "middle"];
    }

    /// <summary>The input and video part of an encode, shared by every pass.</summary>
    static List<string> VideoArguments(EncodeJob job, int bps)
    {
        var video = job.Video;
        var seek = video.SeekPosition(job.First);
        List<string> arguments =
        [
            "-hide_banner", "-v", "error", "-nostats", "-progress", "pipe:1", "-y",
            "-ss", Tools.Num(seek), "-i", video.Path,
            "-t", Tools.Num(video.LengthFrom(job.First, job.Last)), "-frames:v", job.Frames.ToString(),
            "-map", $"0:{video.StreamIndex}", "-map_chapters", "-1",
            .. CodecArguments(Tools.VideoEncoder),
            "-b:v", bps.ToString(), "-pix_fmt", "yuv420p", "-fps_mode", "passthrough",
        ];
        if (Tools.VideoEncoder != H264Encoder.X264)
            arguments.AddRange(["-maxrate", bps.ToString(), "-bufsize", ((int)(bps * BufferSeconds)).ToString()]);
        foreach (var (option, value) in video.ColourOptions)
            arguments.AddRange([option, value]);
        return arguments;
    }

    /// <summary>x264's first pass: only measures the video, and writes what it learns to the pass log.</summary>
    static List<string> FirstPass(EncodeJob job, int bps, string passLog) =>
        [.. VideoArguments(job, bps), "-pass", "1", "-passlogfile", passLog, "-an", "-f", "null", "NUL"];

    /// <param name="passLog">What the first pass wrote, or null when there is only one pass (NVENC).</param>
    static List<string> Command(EncodeJob job, int bps, int audioEach, string? passLog, string output)
    {
        var arguments = VideoArguments(job, bps);
        if (passLog != null)
            arguments.AddRange(["-pass", "2", "-passlogfile", passLog]);
        arguments.AddRange(AudioArguments(job.Video, job.Audio, audioEach));
        arguments.AddRange(["-movflags", "+faststart", "-f", "mp4", output]);
        return arguments;
    }

    /// <summary>Encodes only the audio of the selection, exactly as the copy would have it.</summary>
    public static void EncodeSoundOnly(EncodeJob job, int bitrateEach, string output)
    {
        var video = job.Video;
        var arguments = new List<string>
        {
            "-v", "error", "-y", "-ss", Tools.Num(video.SeekPosition(job.First)), "-i", video.Path,
            "-t", Tools.Num(video.LengthFrom(job.First, job.Last)), "-vn", "-map_chapters", "-1",
        };
        arguments.AddRange(AudioArguments(video, job.Audio, bitrateEach));
        arguments.AddRange(["-f", "mp4", output]);
        Tools.Run(Tools.Ffmpeg, [.. arguments]);
    }

    // ---- encoding

    /// <summary>
    /// Encodes the job to <paramref name="output"/>, lowering the bitrate and trying again
    /// whenever the encoder overshoots the limit. Returns the size of the file written.
    /// </summary>
    /// <param name="progress">Called with (fraction done, attempt number) from a worker thread.</param>
    public static long Encode(EncodeJob job, string output, Action<double, int> progress, CancellationToken cancel)
    {
        output = Path.GetFullPath(output);
        if (string.Equals(output, job.Video.Path, StringComparison.OrdinalIgnoreCase))
            throw new ToolException("The copy cannot overwrite the original video.");

        var (bps, audioEach) = PlanBitrate(job);
        var folder = Path.GetDirectoryName(output)!;
        var temporary = Path.Combine(folder, $".{Path.GetFileNameWithoutExtension(output)}.{Guid.NewGuid():N}.part.mp4");
        // x264 takes two passes; retries reuse what the first one measured.
        var passLog = Tools.VideoEncoder == H264Encoder.X264
            ? Path.Combine(Path.GetTempPath(), $"clipfitter-pass-{Guid.NewGuid():N}")
            : null;
        try
        {
            for (var attempt = 1; attempt <= MaxAttempts; attempt++)
            {
                if (bps < MinVideoBitrate)
                    throw new ToolException("This selection is too long for that size. Raise the size limit or cut it shorter.");

                // The part of the progress bar left for the pass that writes the copy.
                var start = 0.0;
                if (passLog != null && attempt == 1)
                {
                    start = FirstPassShare;
                    RunEncoder(FirstPass(job, bps, passLog), job.Frames,
                        done => progress(done * FirstPassShare, attempt), cancel);
                }
                RunEncoder(Command(job, bps, audioEach, passLog, temporary), job.Frames,
                    done => progress(start + done * (1 - start), attempt), cancel);

                var size = new FileInfo(temporary).Length;
                if (size <= job.TargetBytes)
                {
                    File.Move(temporary, output, overwrite: true);
                    return size;
                }
                // Overshot: scale the bitrate down by the excess, plus a margin.
                bps = (int)(bps * Math.Min(0.95, job.TargetBytes * Margin / size));
            }
            throw new ToolException($"Could not get under the limit in {MaxAttempts} attempts.");
        }
        finally
        {
            if (File.Exists(temporary))
                File.Delete(temporary);
            if (passLog != null)
            {
                // ffmpeg adds its own endings to the name: -0.log and -0.log.mbtree.
                foreach (var log in Directory.GetFiles(Path.GetTempPath(), Path.GetFileName(passLog) + "*"))
                    File.Delete(log);
            }
        }
    }

    /// <param name="progress">Called with the fraction of this run that is done.</param>
    static void RunEncoder(List<string> arguments, int frames, Action<double> progress, CancellationToken cancel)
    {
        using var process = Process.Start(Tools.StartInfo(Tools.Ffmpeg!, arguments))!;
        process.StandardInput.Close();
        var errors = process.StandardError.ReadToEndAsync();
        using (cancel.Register(() => Tools.Kill(process)))
        {
            // ffmpeg -progress writes key=value lines; "frame=N" tells how far it is.
            while (process.StandardOutput.ReadLine() is { } line)
            {
                if (line.StartsWith("frame=") && int.TryParse(line.AsSpan(6), out var done))
                    progress(Math.Min(1.0, done / (double)frames));
            }
            process.WaitForExit();
        }
        cancel.ThrowIfCancellationRequested();
        if (process.ExitCode != 0)
        {
            var message = errors.Result;
            throw new ToolException(message.Length > 900 ? message[^900..] : message);
        }
    }
}
