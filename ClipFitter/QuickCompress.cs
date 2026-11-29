using ClipFitter.Media;

namespace ClipFitter;

/// <summary>
/// "Compress with Clip Fitter" in the right-click menu: copies the whole video with the
/// default settings, next to the original, without opening a window.
/// The defaults are the ones the window starts with: the last size limit used, every audio
/// track at 100 %, mixed into one.
/// </summary>
public static class QuickCompress
{
    /// <summary>Command line: ClipFitter.exe --compress video</summary>
    public const string Argument = "--compress";

    /// <summary>Makes the copy and returns its path. Blocks until it is done.</summary>
    public static string Run(string source)
    {
        // Explorer starts the app once per selected file. Take turns: the GPU only allows a few
        // encodes at a time, and two copies must not pick the same name.
        using var turn = new Mutex(false, @"Local\ClipFitter.Compress");
        try
        {
            turn.WaitOne();
        }
        catch (AbandonedMutexException)
        {
            // The one before was closed halfway through; the turn is ours all the same.
        }
        try
        {
            if (Tools.Check() is string problem)
                throw new ToolException(problem);

            var limit = Settings.Load().SizeLimit;
            if (CopyDefaults.SizeLimitBytes(limit) == null)
                limit = new Settings().SizeLimit;

            var video = new Video(source);
            var job = new EncodeJob(video, 0, video.Count - 1, CopyDefaults.SizeLimitBytes(limit)!.Value,
                new AudioMix(video.Audio.Count));
            var output = CopyDefaults.OutputPath(video.Path, limit);
            Encoder.Encode(job, output, (_, _) => { }, CancellationToken.None);
            return output;
        }
        finally
        {
            turn.ReleaseMutex();
        }
    }
}
