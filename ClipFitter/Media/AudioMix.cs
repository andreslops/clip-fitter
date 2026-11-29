namespace ClipFitter.Media;

/// <summary>Which audio tracks to keep, how loud, and whether to merge them into one.</summary>
public sealed class AudioMix
{
    /// <summary>Whether each source track goes into the copy.</summary>
    public bool[] Keep { get; }

    /// <summary>Volume of each track (1 = unchanged), applied before mixing.</summary>
    public double[] Volume { get; }

    /// <summary>Volume applied to everything that is kept.</summary>
    public double Master { get; set; } = 1.0;

    /// <summary>Merge the kept tracks into a single track (on unless the user turns it off).</summary>
    public bool Mix { get; set; } = true;

    public AudioMix(int tracks)
    {
        Keep = Enumerable.Repeat(true, tracks).ToArray();
        Volume = Enumerable.Repeat(1.0, tracks).ToArray();
    }

    public int TrackCount => Keep.Length;

    public AudioMix Copy()
    {
        var copy = new AudioMix(TrackCount) { Master = Master, Mix = Mix };
        Keep.CopyTo(copy.Keep, 0);
        Volume.CopyTo(copy.Volume, 0);
        return copy;
    }

    /// <summary>Source track numbers (from 0) that are kept.</summary>
    public int[] Kept() => Enumerable.Range(0, TrackCount).Where(i => Keep[i]).ToArray();

    /// <summary>How many audio tracks the copy will have.</summary>
    public int OutputTracks()
    {
        var kept = Kept().Length;
        return Mix ? Math.Min(kept, 1) : kept;
    }

    /// <summary>A value that changes whenever the audio of the copy would change.</summary>
    public string Key() =>
        string.Join(",", Keep.Select(k => k ? "1" : "0")) + "|" +
        string.Join(",", Volume.Select(v => Tools.Num(v, 4))) + "|" + Tools.Num(Master, 4) + "|" + Mix;
}
