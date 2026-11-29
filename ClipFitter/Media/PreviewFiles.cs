using System.IO;
using System.Text.Json;

namespace ClipFitter.Media;

/// <summary>
/// The temporary folder holding the rendered preview copy and its sound as a WAV.
/// It is deleted when the player is done with it, when another video is opened and when
/// the app closes; folders left by a crash are deleted on a later start.
/// </summary>
public sealed class PreviewFiles
{
    public const string FolderPrefix = "clipfitter-preview-";

    string? folder;
    int counter;
    readonly List<(Task Task, CancellationTokenSource Cancel)> work = [];

    /// <summary>What the rendered picture was made from; null when nothing is rendered.</summary>
    public string? PictureKey { get; set; }

    /// <summary>What the rendered sound was made from.</summary>
    public string? SoundKey { get; set; }

    /// <summary>The rendered copy, probed like any other video.</summary>
    public Video? Clip { get; set; }

    /// <summary>The copy's size in bytes.</summary>
    public long Size { get; set; }

    /// <summary>All audio of the copy, mixed for listening; null when the copy is silent.</summary>
    public string? Wav { get; set; }

    /// <summary>The first frame of the selection the render was made from (for frame numbers).</summary>
    public int SourceFirst { get; set; }

    public string? Folder => folder;

    public string NewPath(string extension)
    {
        if (folder == null)
        {
            folder = Path.Combine(Path.GetTempPath(), FolderPrefix + Guid.NewGuid().ToString("N")[..10]);
            Directory.CreateDirectory(folder);
        }
        counter++;
        return Path.Combine(folder, counter + extension);
    }

    /// <summary>Remembers background work, so cleanup can stop it before deleting files.</summary>
    public void Track(Task task, CancellationTokenSource cancel)
    {
        work.RemoveAll(w => w.Task.IsCompleted);
        work.Add((task, cancel));
    }

    public static void Discard(string? path)
    {
        try
        {
            if (path != null && File.Exists(path))
                File.Delete(path);
        }
        catch (IOException) { }             // still open: removed with the folder
        catch (UnauthorizedAccessException) { }
    }

    public void Cleanup()
    {
        foreach (var (_, cancel) in work)
            cancel.Cancel();
        foreach (var (task, _) in work)
            task.Wait(TimeSpan.FromSeconds(10));
        work.Clear();
        if (folder != null)
        {
            try { Directory.Delete(folder, recursive: true); }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }
        folder = null;
        PictureKey = SoundKey = Wav = null;
        Clip = null;
    }

    /// <summary>Deletes preview folders and frame caches a crashed session left behind.</summary>
    public static void RemoveStale()
    {
        var temp = Path.GetTempPath();
        var dayAgo = DateTime.Now.AddDays(-1);
        try
        {
            foreach (var path in Directory.EnumerateDirectories(temp, FolderPrefix + "*"))
            {
                try
                {
                    if (Directory.GetLastWriteTime(path) < dayAgo)
                        Directory.Delete(path, recursive: true);
                }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
        }
        catch (IOException) { }
    }

    /// <summary>Decodes every audio track of a rendered file into one WAV. False if it has none.</summary>
    public static bool SoundToWav(string source, string wav)
    {
        using var info = JsonDocument.Parse(Tools.Run(Tools.Ffprobe, "-v", "error", "-select_streams", "a",
            "-show_entries", "stream=index", "-of", "json", source));
        var tracks = info.RootElement.TryGetProperty("streams", out var s) ? s.GetArrayLength() : 0;
        if (tracks == 0)
            return false;

        // Several tracks are heard together, as if mixed.
        string[] select = tracks == 1
            ? ["-map", "0:a:0"]
            : ["-filter_complex",
               string.Concat(Enumerable.Range(0, tracks).Select(i => $"[0:a:{i}]"))
               + $"amix=inputs={tracks}:duration=longest:normalize=0,alimiter=limit=0.97:level=disabled:latency=1[out]",
               "-map", "[out]"];
        Tools.Run(Tools.Ffmpeg, ["-v", "error", "-y", "-i", source, "-vn", .. select,
            "-c:a", "pcm_s16le", "-ar", "48000", "-ac", "2", "-f", "wav", wav]);
        return true;
    }
}
