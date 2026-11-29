using System.Diagnostics;
using System.IO;
using System.Text;

namespace ClipFitter.Media;

/// <summary>
/// Small JPEG pictures of the frames of a video, for the START and END previews.
///
/// Starting ffmpeg and seeking to a frame costs 0.2 s, and up to a second in recordings with
/// keyframes far apart, because decoding must start at the keyframe before it. That is far
/// too slow for stepping with the arrow keys, so frames are decoded ahead of time, many per
/// ffmpeg run, and kept in a temporary file:
/// <list type="number">
/// <item>Right away, every keyframe is decoded (cheap: no other frame is needed for them).
///   They stand in, dimmed, for frames that are not decoded yet, so a jump always shows something at once.</item>
/// <item>"Near" runs decode the frames around the frame asked for last and around both ends
///   of the selection, ahead and behind, so arrow-key steps find their frame already waiting.</item>
/// <item>A frame asked for that nobody is decoding gets an "urgent" run of its own, and other
///   work is stopped so it gets the whole CPU.</item>
/// <item>When nothing else is left, an idle-priority run fills in the rest of the video.</item>
/// </list>
/// </summary>
public sealed class FrameCache : IDisposable
{
    public const string FilePrefix = "clipfitter-frames-";

    const int Workers = 3;              // ffmpeg runs at once, not counting the keyframe pass
    const int AheadLength = 480;        // frames per run ahead of a point of interest
    const int BehindLength = 480;       // frames per run behind one
    const int FillLength = 600;         // frames per run when filling in the rest
    const int NearDistance = 600;       // how far around a point counts as "near"
    const int SoonFrames = 24;          // a run this close to a frame will deliver it soon enough
    const long FillLimitBytes = 2_000_000_000;  // stop filling in beyond this much disk

    enum Work { Urgent, Near, Fill, KeyFrames }

    sealed class Run
    {
        public required Work Work;
        public int Next;            // index into Frames of the next picture ffmpeg will deliver
        public int End;             // last index it is responsible for; may be lowered
        public required int[] Frames;   // frame number of each picture it delivers, in order
        public Process? Process;
        public int NextFrame => Frames[Next];
    }

    /// <summary>Raised on a worker thread whenever a frame's exact picture becomes available.</summary>
    public event Action<int>? FrameReady;

    /// <summary>Receives a line for every scheduling decision, for debugging.</summary>
    public static Action<string>? Trace;

    readonly Video video;
    readonly object gate = new();
    readonly FileStream store;
    readonly long[] offsets;
    readonly int[] lengths;             // 0 = not decoded yet, -1 = could not be decoded
    readonly long[] standInOffsets;     // keyframe pictures from the keyframe pass
    readonly int[] standInLengths;
    readonly bool[] claimed;            // being decoded by a run
    readonly List<Run> runs = [];
    readonly int[] focus = [-1, -1, -1];    // frame asked for last, selection start, selection end
    readonly int[] identity;            // 0, 1, 2, ... : the frames of an ordinary run
    bool quiet;
    bool disposed;

    /// <param name="boxWidth">Pictures are scaled to fit inside this many pixels.</param>
    public FrameCache(Video video, int boxWidth, int boxHeight)
    {
        this.video = video;
        BoxWidth = boxWidth;
        BoxHeight = boxHeight;
        var count = video.Count;
        offsets = new long[count];
        lengths = new int[count];
        standInOffsets = new long[count];
        standInLengths = new int[count];
        claimed = new bool[count];
        identity = Enumerable.Range(0, count).ToArray();
        // DeleteOnClose: Windows removes the file even if the app is killed.
        var path = Path.Combine(Path.GetTempPath(), FilePrefix + Guid.NewGuid().ToString("N") + ".bin");
        store = new FileStream(path, FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None,
            1 << 16, FileOptions.DeleteOnClose);

        lock (gate)
        {
            if (video.KeyFrames.Length > 1)
                StartKeyFramePass();
        }
    }

    public int BoxWidth { get; }
    public int BoxHeight { get; }

    /// <summary>How many frames have their exact picture, for tests.</summary>
    public int ReadyCount
    {
        get { lock (gate) return lengths.Count(l => l > 0); }
    }

    /// <summary>The JPEG of a frame if it is decoded, otherwise null.</summary>
    public byte[]? TryGet(int frame)
    {
        lock (gate)
            return disposed || lengths[frame] <= 0 ? null : ReadStored(offsets[frame], lengths[frame]);
    }

    /// <summary>
    /// The nearest picture that is available, exact or a keyframe stand-in, to show while
    /// a frame is decoded. Returns null when there is none yet.
    /// </summary>
    public (int Frame, byte[] Jpeg)? TryGetNearest(int frame, int maxDistance = 20_000)
    {
        lock (gate)
        {
            if (disposed)
                return null;
            for (var distance = 0; distance <= maxDistance; distance++)
            {
                foreach (var candidate in new[] { frame - distance, frame + distance })
                {
                    if (candidate < 0 || candidate >= video.Count)
                        continue;
                    if (lengths[candidate] > 0)
                        return (candidate, ReadStored(offsets[candidate], lengths[candidate]));
                    if (standInLengths[candidate] > 0)
                        return (candidate, ReadStored(standInOffsets[candidate], standInLengths[candidate]));
                }
                if (frame - distance < 0 && frame + distance >= video.Count)
                    break;
            }
            return null;
        }
    }

    public bool Failed(int frame)
    {
        lock (gate) return lengths[frame] < 0;
    }

    /// <summary>Asks for a frame. FrameReady fires for it once it is decoded.</summary>
    public void Request(int frame)
    {
        lock (gate)
        {
            if (disposed)
                return;
            focus[0] = frame;
            Trace?.Invoke($"request {frame} ({(lengths[frame] != 0 ? "ready" : claimed[frame] ? "claimed" : "free")})");
            if (lengths[frame] == 0)
                ServeUrgently(frame);
            MakeRoomAround(frame);
            FillSlots();
        }
    }

    /// <summary>Tells the cache where the selection starts and ends, so it decodes around both.</summary>
    public void SetSelection(int first, int last)
    {
        lock (gate)
        {
            focus[1] = first;
            focus[2] = last;
            FillSlots();
        }
    }

    /// <summary>While quiet (during an encode) only one run works and nothing is filled in.</summary>
    public void SetQuiet(bool value)
    {
        lock (gate)
        {
            quiet = value;
            if (value)
                foreach (var run in runs.Where(r => r.Work is Work.Near or Work.Fill).ToList())
                    Stop(run);
            FillSlots();
        }
    }

    public void Dispose()
    {
        List<Run> stopping;
        lock (gate)
        {
            if (disposed)
                return;
            disposed = true;
            stopping = [.. runs];
        }
        foreach (var run in stopping)
            Tools.Kill(run.Process);
        lock (gate)
            store.Dispose();
    }

    // ---- scheduling (always called with the lock held)

    void ServeUrgently(int frame)
    {
        var keyFrame = video.KeyFrameBefore(frame);
        foreach (var run in DecodingRuns().Where(r => r.Next <= r.End && r.NextFrame <= frame && frame <= r.Frames[r.End]).ToList())
        {
            // A run that is already past the keyframe gets there as fast as a new run would.
            if (run.NextFrame >= keyFrame || frame - run.NextFrame < SoonFrames)
            {
                Promote(run);
                return;
            }
            // Otherwise take the frame (and those after it) away from that run.
            Unclaim(frame, run.Frames[run.End]);
            run.End = frame - 1 - run.Frames[0];
            if (run.End < run.Next)
                Stop(run);
        }

        // Give the new run the CPU: stop filling in, and stop work far from what matters now.
        foreach (var run in DecodingRuns().ToList())
        {
            if (run.Work == Work.Fill || run.Next > run.End || !NearFocus(run.NextFrame))
                Stop(run);
            else if (run.Work == Work.Urgent)
            {
                run.Work = Work.Near;       // an earlier request; this one comes first now
                SetPriority(run.Process, PriorityOf(Work.Near));
            }
        }
        if (DecodingRuns().Count() >= Workers)
            Stop(DecodingRuns().FirstOrDefault(r => r.Work != Work.Urgent) ?? DecodingRuns().First());
        Start(Work.Urgent, frame, ExtendForward(frame, AheadLength));
    }

    IEnumerable<Run> DecodingRuns() => runs.Where(r => r.Work != Work.KeyFrames);

    bool NearFocus(int frame) => focus.Any(p => p >= 0 && Math.Abs(frame - p) <= NearDistance);

    void FillSlots()
    {
        if (disposed)
            return;
        var slots = quiet ? 1 : Workers;
        while (DecodingRuns().Count() < slots)
        {
            if (NearRange() is var (first, last))
            {
                Start(Work.Near, first, last);
                continue;
            }
            if (!quiet && !DecodingRuns().Any(r => r.Work == Work.Fill) && store.Length < FillLimitBytes
                && FirstFree(0, video.Count - 1) is var free and >= 0)
                Start(Work.Fill, free, ExtendForward(free, FillLength));
            break;
        }
    }

    /// <summary>The most useful frames to decode next around the points of interest, or null.</summary>
    (int First, int Last)? NearRange()
    {
        // First around the frame asked for last, ahead (where stepping usually goes) and behind;
        // then ahead of the selection's start and end, then behind them.
        return Ahead(focus[0]) ?? Behind(focus[0])
            ?? Ahead(focus[1]) ?? Ahead(focus[2]) ?? Behind(focus[1]) ?? Behind(focus[2]);
    }

    (int First, int Last)? Ahead(int point)
    {
        if (point < 0)
            return null;
        var ahead = FirstFree(point, Math.Min(video.Count - 1, point + NearDistance));
        return ahead >= 0 && !ContinuesRun(ahead) ? (ahead, ExtendForward(ahead, AheadLength)) : null;
    }

    (int First, int Last)? Behind(int point)
    {
        if (point < 0)
            return null;
        var behind = LastFree(point - 1, Math.Max(0, point - NearDistance));
        if (behind < 0)
            return null;
        // Start at the keyframe when it is close: decoding starts there anyway.
        return (Math.Max(ExtendBackward(behind, BehindLength), video.KeyFrameBefore(behind)), behind);
    }

    /// <summary>
    /// Frees a slot for the frames around the frame asked for, taking it from work around the
    /// other end of the selection if need be: what is on screen right now matters most.
    /// </summary>
    void MakeRoomAround(int frame)
    {
        if (DecodingRuns().Count() < (quiet ? 1 : Workers) || (Ahead(frame) ?? Behind(frame)) == null)
            return;
        var elsewhere = DecodingRuns().FirstOrDefault(r =>
            r.Work == Work.Near && r.Next <= r.End && Math.Abs(r.NextFrame - frame) > NearDistance);
        if (elsewhere != null)
            Stop(elsewhere);
    }

    bool Free(int frame) => lengths[frame] == 0 && !claimed[frame];

    /// <summary>
    /// True when the frame just after a running run is in the same stretch between keyframes:
    /// a second run there would decode that stretch again in parallel, so wait for the first.
    /// </summary>
    bool ContinuesRun(int frame) =>
        frame > 0 && claimed[frame - 1] && video.KeyFrameBefore(frame) <= frame - 1;

    int FirstFree(int from, int to)
    {
        for (var i = from; i <= to; i++)
            if (Free(i)) return i;
        return -1;
    }

    int LastFree(int from, int to)
    {
        for (var i = from; i >= to; i--)
            if (Free(i)) return i;
        return -1;
    }

    int ExtendForward(int first, int length)
    {
        var last = first;
        while (last + 1 < video.Count && last + 1 - first < length && Free(last + 1))
            last++;
        return last;
    }

    int ExtendBackward(int last, int length)
    {
        var first = last;
        while (first > 0 && last - first + 1 < length && Free(first - 1))
            first--;
        return first;
    }

    void Unclaim(int firstFrame, int lastFrame)
    {
        for (var i = Math.Max(0, firstFrame); i <= lastFrame && i < claimed.Length; i++)
            claimed[i] = false;
    }

    void Stop(Run run)
    {
        Trace?.Invoke($"stop {run.Work} at {(run.Next <= run.End ? run.NextFrame : -1)}");
        if (run.Work != Work.KeyFrames && run.Next <= run.End)
            Unclaim(run.NextFrame, run.Frames[run.End]);
        run.End = run.Next - 1;     // its reader stops at the next picture
        runs.Remove(run);
        var process = run.Process;
        ThreadPool.QueueUserWorkItem(_ => Tools.Kill(process));
    }

    /// <summary>A frame on screen is waiting on this run: let it go first.</summary>
    static void Promote(Run run)
    {
        if (run.Work == Work.Urgent)
            return;
        run.Work = Work.Urgent;
        SetPriority(run.Process, PriorityOf(Work.Urgent));
    }

    /// <summary>
    /// The frame on screen comes first; work that is likely needed soon next; filling in only
    /// when the computer has nothing else to do.
    /// </summary>
    static ProcessPriorityClass PriorityOf(Work work) => work switch
    {
        Work.Urgent => ProcessPriorityClass.AboveNormal,
        Work.Near => ProcessPriorityClass.BelowNormal,
        Work.KeyFrames => ProcessPriorityClass.Normal,     // quick, and gives every jump a stand-in
        _ => ProcessPriorityClass.Idle,
    };

    static void SetPriority(Process? process, ProcessPriorityClass priority)
    {
        try
        {
            if (process is { HasExited: false })
                process.PriorityClass = priority;
        }
        catch (Exception error) when (error is InvalidOperationException or System.ComponentModel.Win32Exception) { }
    }

    void Start(Work work, int first, int last)
    {
        for (var i = first; i <= last; i++)
            claimed[i] = true;
        var run = new Run { Work = work, Frames = identity[first..(last + 1)], End = last - first };
        Launch(run, [
            "-ss", Tools.Num(video.SeekPosition(first)), "-i", video.Path,
            "-frames:v", (last - first + 1).ToString()]);
    }

    /// <summary>Decodes only the keyframes, quickly, to have a stand-in near any frame.</summary>
    void StartKeyFramePass()
    {
        var keys = video.KeyFrames;
        // -discard nokey skips reading the other frames from disk; -skip_frame nokey skips decoding them.
        Launch(new Run { Work = Work.KeyFrames, Frames = keys, End = keys.Length - 1 },
            ["-discard", "nokey", "-skip_frame", "nokey", "-i", video.Path]);
    }

    void Launch(Run run, string[] input)
    {
        runs.Add(run);
        Trace?.Invoke($"start {run.Work} {run.Frames[0]}..{run.Frames[run.End]}");
        // force_original_aspect_ratio keeps the shape; the picture fits inside the box.
        var info = Tools.StartInfo(Tools.Ffmpeg!, [
            "-v", "error", .. input,
            "-map", $"0:{video.StreamIndex}", "-an", "-sn", "-dn",
            "-vf", $"scale={BoxWidth}:{BoxHeight}:force_original_aspect_ratio=decrease",
            "-fps_mode", "passthrough", "-c:v", "mjpeg", "-q:v", "3", "-f", "mpjpeg", "-"]);
        try
        {
            run.Process = Process.Start(info)!;
            run.Process.StandardInput.Close();
            run.Process.ErrorDataReceived += (_, _) => { };
            run.Process.BeginErrorReadLine();
            SetPriority(run.Process, PriorityOf(run.Work));
        }
        catch (Exception error) when (error is InvalidOperationException or System.ComponentModel.Win32Exception)
        {
            // Could not start; the reader below sees no output and cleans up.
        }
        new Thread(() => Read(run)) { IsBackground = true, Name = $"frame cache {run.Work}" }.Start();
    }

    // ---- reading a run (on its own thread)

    void Read(Run run)
    {
        var delivered = 0;
        try
        {
            if (run.Process == null)
                return;
            var stream = new BufferedStream(run.Process.StandardOutput.BaseStream, 1 << 16);
            // mpjpeg writes a small text header with "Content-length: N" before each JPEG.
            while (ReadPartLength(stream) is int length and > 0)
            {
                var data = new byte[length];
                stream.ReadExactly(data);
                int frame;
                lock (gate)
                {
                    if (disposed || run.Next > run.End)
                        break;
                    frame = run.Frames[run.Next++];
                    if (run.Work == Work.KeyFrames)
                    {
                        Store(data, out standInOffsets[frame], out standInLengths[frame]);
                        continue;
                    }
                    claimed[frame] = false;
                    if (lengths[frame] != 0)
                        continue;
                    Store(data, out offsets[frame], out lengths[frame]);
                }
                delivered++;
                FrameReady?.Invoke(frame);
            }
        }
        catch (Exception error) when (error is IOException or ObjectDisposedException or InvalidOperationException)
        {
            // The process was killed or the cache closed.
        }
        finally
        {
            Tools.Kill(run.Process);
            run.Process?.Dispose();
            var failed = -1;
            lock (gate)
            {
                if (runs.Remove(run) && run.Work != Work.KeyFrames && !disposed)
                {
                    // Ended by itself. A run that delivered nothing hit a frame ffmpeg cannot
                    // decode; mark it so it is not tried forever.
                    if (delivered == 0 && run.Next <= run.End)
                    {
                        failed = run.NextFrame;
                        lengths[failed] = -1;
                    }
                    if (run.Next <= run.End)
                        Unclaim(run.NextFrame, run.Frames[run.End]);
                }
                FillSlots();
            }
            if (failed >= 0)
                FrameReady?.Invoke(failed);
        }
    }

    void Store(byte[] data, out long offset, out int length)
    {
        offset = store.Length;
        store.Position = offset;
        store.Write(data);
        length = data.Length;
    }

    byte[] ReadStored(long offset, int length)
    {
        var data = new byte[length];
        store.Position = offset;
        store.ReadExactly(data);
        return data;
    }

    /// <summary>Reads one mpjpeg part header and returns the JPEG length, or null at the end.</summary>
    static int? ReadPartLength(Stream stream)
    {
        int? length = null;
        var line = new StringBuilder();
        var sawHeader = false;
        while (true)
        {
            var b = stream.ReadByte();
            if (b < 0)
                return null;
            if (b == '\r')
                continue;
            if (b != '\n')
            {
                line.Append((char)b);
                continue;
            }
            var text = line.ToString();
            line.Clear();
            if (text.Length == 0)
            {
                if (sawHeader)
                    return length;      // blank line after the headers: the JPEG follows
                continue;
            }
            sawHeader = true;
            if (text.StartsWith("Content-length:", StringComparison.OrdinalIgnoreCase)
                && int.TryParse(text.AsSpan(15).Trim(), out var n))
                length = n;
        }
    }
}
