using System.Runtime.InteropServices;
using System.Text;

namespace ClipFitter.Media;

/// <summary>
/// Plays a WAV through Windows MCI, which can report how far the sound card has got.
/// The player uses that position as its clock, so picture and sound stay together.
/// </summary>
public sealed class Sound : IDisposable
{
    [DllImport("winmm.dll", CharSet = CharSet.Unicode)]
    static extern int mciSendString(string command, StringBuilder? reply, int replyLength, IntPtr callback);

    static int count;
    readonly string alias;

    public int LengthMs { get; }

    public Sound(string path)
    {
        alias = $"clipfitter{Environment.ProcessId}_{Interlocked.Increment(ref count)}";
        Send($"open \"{path}\" type waveaudio alias {alias}");
        Send($"set {alias} time format milliseconds");
        LengthMs = int.Parse(Send($"status {alias} length"));
    }

    static string Send(string command)
    {
        var reply = new StringBuilder(128);
        var error = mciSendString(command, reply, reply.Capacity, IntPtr.Zero);
        if (error != 0)
            throw new InvalidOperationException($"audio playback error {error}");
        return reply.ToString();
    }

    public void Play(double fromSeconds)
    {
        var ms = (int)(fromSeconds * 1000);
        if (ms < LengthMs)
            Send($"play {alias} from {ms}");
    }

    public bool Playing => Send($"status {alias} mode") == "playing";

    /// <summary>The position the sound card has reached, in seconds.</summary>
    public double Position => int.Parse(Send($"status {alias} position")) / 1000.0;

    public void Stop() => Send($"stop {alias}");

    public void Dispose()
    {
        try { Send($"close {alias}"); }
        catch (InvalidOperationException) { }
    }
}
