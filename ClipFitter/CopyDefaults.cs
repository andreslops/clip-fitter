using System.Globalization;
using System.IO;
using System.Text.RegularExpressions;
using ClipFitter.Media;

namespace ClipFitter;

/// <summary>
/// How a size limit is read and what the copy is called, shared by the main window and
/// the right-click "Compress" entry.
/// </summary>
public static class CopyDefaults
{
    /// <summary>A size limit typed in MB, in bytes; null if it is not a usable number.</summary>
    public static long? SizeLimitBytes(string text)
    {
        text = text.Trim().Replace(',', '.');
        if (!double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out var mb) || !(mb > 0 && mb < 1e6))
            return null;
        return (long)(mb * Tools.MB);
    }

    /// <summary>"name (20MB).mp4" next to the original, numbered if that exists already.</summary>
    public static string OutputPath(string source, string sizeLimit)
    {
        var stem = Path.Combine(Path.GetDirectoryName(source)!, Path.GetFileNameWithoutExtension(source));
        stem = Regex.Replace(stem, @" \([\d.]+MB\)( \d+)?$", "");
        var tag = new string(sizeLimit.Trim().Where(c => char.IsAsciiDigit(c) || c == '.').ToArray());
        if (tag.Length == 0)
            tag = "20";
        var path = $"{stem} ({tag}MB).mp4";
        for (var n = 2; File.Exists(path); n++)
            path = $"{stem} ({tag}MB) {n}.mp4";
        return path;
    }
}
