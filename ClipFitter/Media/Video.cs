using System.Globalization;
using System.IO;
using System.Text.Json;

namespace ClipFitter.Media;

/// <summary>
/// One audio stream of a video file. Name is what to call it on screen (may be empty);
/// Title is the title tag, copied to the output.
/// </summary>
public sealed record AudioTrack(string Name, string Title)
{
    /// <summary>A one-line description such as "track 2: Microphone".</summary>
    public string Describe(int number)
    {
        if (Name.Length == 0)
            return $"track {number}";
        var name = Name.Length > 40 ? Name[..37] + "..." : Name;
        return $"track {number}: {name}";
    }
}

/// <summary>
/// Stream information plus the timestamp of every frame, so cuts can land on exact frames.
/// Frames are numbered from 0 here; the window shows them numbered from 1.
/// </summary>
public sealed class Video
{
    public string Path { get; }
    public int StreamIndex { get; }
    public string Codec { get; }
    public int Width { get; }
    public int Height { get; }
    public double FileStart { get; }
    public long Size { get; }
    public double Bitrate { get; }
    public bool Hdr { get; }
    public IReadOnlyList<AudioTrack> Audio { get; }

    /// <summary>Colour settings worth copying to the output, as (ffmpeg option, value).</summary>
    public IReadOnlyList<(string Option, string Value)> ColourOptions { get; }

    /// <summary>Presentation time of every frame, in seconds, sorted.</summary>
    public double[] Pts { get; }

    /// <summary>Frame times relative to the first frame.</summary>
    public double[] Times { get; }

    public int Count => Pts.Length;
    public double FrameTime { get; }
    public double Fps { get; }
    public double Duration { get; }

    public Video(string path)
    {
        Path = System.IO.Path.GetFullPath(path);

        // The stream list and the frame timestamps come from two ffprobe runs; run them side by side.
        var infoTask = Task.Run(() => Tools.Run(Tools.Ffprobe, "-v", "error", "-show_format",
            "-show_streams", "-of", "json", Path));
        using var info = JsonDocument.Parse(infoTask.Result);
        var streams = info.RootElement.TryGetProperty("streams", out var list)
            ? list.EnumerateArray().ToList() : [];
        var format = info.RootElement.GetProperty("format");

        var video = streams.FirstOrDefault(s => Text(s, "codec_type") == "video" && !IsCoverArt(s));
        if (video.ValueKind != JsonValueKind.Object)
            throw new ToolException("This file has no video stream.");

        StreamIndex = video.GetProperty("index").GetInt32();
        var packetsTask = Task.Run(() => Tools.RunText(Tools.Ffprobe, "-v", "error",
            "-select_streams", StreamIndex.ToString(CultureInfo.InvariantCulture),
            "-show_entries", "packet=pts_time,flags", "-of", "csv=p=0", Path));

        Codec = Text(video, "codec_name");
        Width = video.GetProperty("width").GetInt32();
        Height = video.GetProperty("height").GetInt32();
        FileStart = Number(format, "start_time");
        Size = (long)Number(format, "size");
        Bitrate = Number(video, "bit_rate") is > 0 and var rate ? rate : Number(format, "bit_rate");
        Hdr = Text(video, "color_transfer") is "smpte2084" or "arib-std-b67";
        Audio = streams.Where(s => Text(s, "codec_type") == "audio").Select(ReadTrack).ToList();

        var colours = new List<(string, string)>();
        foreach (var (key, option) in new[] { ("color_range", "-color_range"), ("color_space", "-colorspace"),
                     ("color_transfer", "-color_trc"), ("color_primaries", "-color_primaries") })
        {
            var value = Text(video, key);
            if (value.Length > 0 && value != "unknown")
                colours.Add((option, value));
        }
        ColourOptions = colours;

        (Pts, KeyFrames) = ParsePackets(packetsTask.Result);
        Times = Pts.Select(p => p - Pts[0]).ToArray();
        var gaps = Pts.Zip(Pts.Skip(1), (a, b) => b - a).Order().ToArray();
        FrameTime = gaps.Length > 0 ? gaps[gaps.Length / 2] : 1 / 30.0;
        var span = Pts[^1] - Pts[0];
        Fps = span > 0 ? (Count - 1) / span : 30.0;
        Duration = Times[^1] + FrameTime;
    }

    /// <summary>Reads "pts_time,flags" lines into sorted frame times and the frame numbers of keyframes.</summary>
    static (double[] Pts, int[] KeyFrames) ParsePackets(string csv)
    {
        var pts = new List<double>();
        var keys = new List<double>();
        foreach (var line in csv.Split('\n'))
        {
            var parts = line.Trim().Split(',');
            if (parts.Length < 2 || parts[1].Contains('D'))     // D = dropped by an edit list
                continue;
            if (!double.TryParse(parts[0], NumberStyles.Float, CultureInfo.InvariantCulture, out var value))
                continue;
            pts.Add(value);
            if (parts[1].Contains('K'))
                keys.Add(value);
        }
        if (pts.Count == 0)
            throw new ToolException("Could not read the frame timestamps.");
        pts.Sort();
        var sorted = pts.ToArray();
        var keyFrames = keys.Select(k => Array.BinarySearch(sorted, k)).Where(i => i >= 0).Distinct().Order().ToArray();
        return (sorted, keyFrames);
    }

    /// <summary>Frame numbers of the keyframes, where decoding can start; sorted.</summary>
    public int[] KeyFrames { get; }

    /// <summary>The keyframe that decoding has to start from to reach this frame.</summary>
    public int KeyFrameBefore(int frame)
    {
        var i = Array.BinarySearch(KeyFrames, frame);
        if (i >= 0)
            return KeyFrames[i];
        i = ~i - 1;
        return i >= 0 ? KeyFrames[i] : 0;
    }

    /// <summary>Handler names that recorders fill in by default; they say nothing about the track.</summary>
    static readonly string[] GenericHandlers = ["SoundHandler", "SoundHandle", "Sound Media Handler"];

    static AudioTrack ReadTrack(JsonElement stream)
    {
        var tags = stream.TryGetProperty("tags", out var t) && t.ValueKind == JsonValueKind.Object ? t : default;
        string Tag(string key) => tags.ValueKind == JsonValueKind.Object ? Text(tags, key) : "";

        var title = Tag("title");
        var handler = Tag("handler_name");
        if (GenericHandlers.Contains(handler, StringComparer.OrdinalIgnoreCase))
            handler = "";
        // MP4 recorders such as NVIDIA's store the track's name under "name" rather than "title".
        var name = new[] { title, Tag("name"), handler }.FirstOrDefault(n => n.Length > 0) ?? "";
        return new AudioTrack(name, title);
    }

    static bool IsCoverArt(JsonElement stream) =>
        stream.TryGetProperty("disposition", out var d) && d.TryGetProperty("attached_pic", out var a)
        && a.GetInt32() != 0;

    static string Text(JsonElement element, string name) =>
        element.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.String
            ? value.GetString() ?? "" : "";

    static double Number(JsonElement element, string name)
    {
        if (!element.TryGetProperty(name, out var value))
            return 0;
        if (value.ValueKind == JsonValueKind.Number)
            return value.GetDouble();
        return double.TryParse(value.GetString(), NumberStyles.Float, CultureInfo.InvariantCulture, out var n) ? n : 0;
    }

    // ---- frame and time conversions

    public double StartTime(int frame) => Times[frame];

    /// <summary>The moment at which this frame stops being shown.</summary>
    public double EndTime(int frame) => frame + 1 < Count ? Times[frame + 1] : Duration;

    /// <summary>The frame being shown at this time, for the start of a selection.</summary>
    public int FrameAtStart(double seconds) => Math.Max(0, BisectRight(Times, seconds + 0.0006) - 1);

    /// <summary>The last frame that starts before this time, for the end of a selection.</summary>
    public int FrameAtEnd(double seconds) => Math.Max(0, BisectLeft(Times, seconds - 0.0006) - 1);

    /// <summary>Value for ffmpeg's -ss (before -i) that lands exactly on this frame.</summary>
    public double SeekPosition(int frame) => Math.Max(0.0, Pts[frame] - FileStart - 0.001);

    /// <summary>Value for ffmpeg's -t that, with SeekPosition(first), ends after the last frame.</summary>
    public double LengthFrom(int first, int last) => Pts[0] - FileStart + EndTime(last) - SeekPosition(first);

    public int Clamp(int frame) => Math.Clamp(frame, 0, Count - 1);

    static int BisectLeft(double[] sorted, double value)
    {
        int low = 0, high = sorted.Length;
        while (low < high)
        {
            var middle = (low + high) / 2;
            if (sorted[middle] < value) low = middle + 1; else high = middle;
        }
        return low;
    }

    static int BisectRight(double[] sorted, double value)
    {
        int low = 0, high = sorted.Length;
        while (low < high)
        {
            var middle = (low + high) / 2;
            if (sorted[middle] <= value) low = middle + 1; else high = middle;
        }
        return low;
    }
}
