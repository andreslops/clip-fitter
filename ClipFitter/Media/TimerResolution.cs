using System.Runtime.InteropServices;

namespace ClipFitter.Media;

/// <summary>
/// Makes Thread.Sleep(1) sleep about 1 ms instead of up to 15.6 ms, for as long as playback
/// needs it. Calls must be paired.
/// </summary>
public static class TimerResolution
{
    [DllImport("winmm.dll")] static extern int timeBeginPeriod(int milliseconds);
    [DllImport("winmm.dll")] static extern int timeEndPeriod(int milliseconds);

    public static void Begin() => timeBeginPeriod(1);

    public static void End() => timeEndPeriod(1);
}
