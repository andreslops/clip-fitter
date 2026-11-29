using System.Collections.Concurrent;
using System.Diagnostics;
using System.IO;

namespace ClipFitter.Media;

/// <summary>One decoded picture: 4 bytes (BGRA) per pixel.</summary>
public sealed record Picture(int Frame, byte[] Pixels);

/// <summary>
/// Streams the frames first..last of a video as raw BGRA pictures of a given size,
/// a few frames ahead of playback. Used by the preview player.
/// </summary>
public sealed class FrameStream : IDisposable
{
    readonly BlockingCollection<Picture> ready = new(boundedCapacity: 6);
    readonly ConcurrentBag<byte[]> spare = [];      // buffers to reuse instead of allocating 8 MB a frame
    readonly CancellationTokenSource stop = new();
    readonly Process? process;
    readonly int first;

    public int Width { get; }
    public int Height { get; }
    public int FrameBytes => Width * Height * 4;

    /// <summary>True once ffmpeg has delivered everything (or stopped).</summary>
    public bool Finished { get; private set; }

    public FrameStream(Video video, int first, int last, int width, int height)
    {
        this.first = first;
        Width = width;
        Height = height;
        process = Process.Start(Tools.StartInfo(Tools.Ffmpeg!, [
            "-v", "error", "-ss", Tools.Num(video.SeekPosition(first)), "-i", video.Path,
            "-map", $"0:{video.StreamIndex}", "-frames:v", (last - first + 1).ToString(),
            "-vf", $"scale={width}:{height}", "-pix_fmt", "bgra", "-fps_mode", "passthrough",
            "-f", "rawvideo", "-"]))!;
        process.StandardInput.Close();
        process.ErrorDataReceived += (_, _) => { };
        process.BeginErrorReadLine();
        new Thread(Read) { IsBackground = true, Name = "player frames" }.Start();
    }

    void Read()
    {
        var frame = first;
        try
        {
            var output = process!.StandardOutput.BaseStream;
            while (!stop.IsCancellationRequested)
            {
                var pixels = spare.TryTake(out var reused) ? reused : new byte[FrameBytes];
                if (output.ReadAtLeast(pixels, FrameBytes, throwOnEndOfStream: false) < FrameBytes)
                    break;
                ready.Add(new Picture(frame++, pixels), stop.Token);
            }
        }
        catch (OperationCanceledException) { }
        catch (IOException) { }
        catch (ObjectDisposedException) { }
        finally
        {
            Finished = true;
            Tools.Kill(process);
        }
    }

    /// <summary>The next picture if one is decoded, without waiting.</summary>
    public Picture? TryTake() => ready.TryTake(out var picture) ? picture : null;

    public bool Empty => ready.Count == 0;

    /// <summary>Hands a picture's buffer back once it has been drawn.</summary>
    public void Recycle(Picture picture)
    {
        if (picture.Pixels.Length == FrameBytes && spare.Count < 8)
            spare.Add(picture.Pixels);
    }

    public void Dispose()
    {
        stop.Cancel();
        Tools.Kill(process);
        process?.Dispose();
    }
}
