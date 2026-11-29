using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Text;

namespace ClipFitter.Media;

/// <summary>A tool such as ffmpeg exited with an error.</summary>
public sealed class ToolException(string message) : Exception(message);

/// <summary>Finds ffmpeg and ffprobe and runs them.</summary>
public static class Tools
{
    /// <summary>Sizes use 1 MB = 1,000,000 bytes, the unit upload limits are usually given in.</summary>
    public const long MB = 1_000_000;

    public static string? Ffmpeg { get; } = Find("ffmpeg.exe");
    public static string? Ffprobe { get; } = Find("ffprobe.exe");

    static string? Find(string exe)
    {
        // The app's own folder first: the portable build carries its own ffmpeg there.
        var folders = (Environment.GetEnvironmentVariable("PATH") ?? "").Split(';', StringSplitOptions.RemoveEmptyEntries)
            .Prepend(AppContext.BaseDirectory)
            .Append(@"C:\ffmpeg\bin");
        foreach (var folder in folders)
        {
            try
            {
                var path = Path.Combine(folder.Trim().Trim('"'), exe);
                if (File.Exists(path))
                    return path;
            }
            catch (ArgumentException)
            {
                // A malformed PATH entry: skip it.
            }
        }
        return null;
    }

    /// <summary>Formats a number for an ffmpeg argument, always with a '.' decimal point.</summary>
    public static string Num(double value, int decimals = 6) =>
        value.ToString("F" + decimals, CultureInfo.InvariantCulture);

    public static ProcessStartInfo StartInfo(string exe, IEnumerable<string> arguments)
    {
        var info = new ProcessStartInfo(exe)
        {
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardInput = true,   // so ffmpeg never waits for a key press
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            StandardErrorEncoding = Encoding.UTF8,
        };
        foreach (var argument in arguments)
            info.ArgumentList.Add(argument);
        return info;
    }

    /// <summary>Runs a tool to completion and returns what it wrote to stdout.</summary>
    public static byte[] Run(string? exe, params string[] arguments)
    {
        if (exe == null)
            throw new ToolException("ffmpeg/ffprobe was not found.");
        using var process = Process.Start(StartInfo(exe, arguments))!;
        process.StandardInput.Close();
        var errors = process.StandardError.ReadToEndAsync();
        using var output = new MemoryStream();
        process.StandardOutput.BaseStream.CopyTo(output);
        process.WaitForExit();
        if (process.ExitCode != 0)
        {
            var message = errors.Result.Trim();
            throw new ToolException(message.Length > 0 ? message : $"{Path.GetFileName(exe)} failed");
        }
        return output.ToArray();
    }

    public static string RunText(string? exe, params string[] arguments) =>
        Encoding.UTF8.GetString(Run(exe, arguments));

    /// <summary>The H.264 encoder that works on this PC; chosen by <see cref="Check"/>.</summary>
    public static H264Encoder VideoEncoder { get; private set; } = H264Encoder.Nvenc;

    /// <summary>
    /// Returns an error message, or null when ffmpeg works and an H.264 encoder was chosen:
    /// the NVIDIA GPU if it can, otherwise x264 on the CPU.
    /// </summary>
    public static string? Check()
    {
        if (Ffmpeg == null)
            return "ffmpeg.exe was not found on PATH or in C:\\ffmpeg\\bin.";
        if (Ffprobe == null)
            return "ffprobe.exe was not found on PATH or in C:\\ffmpeg\\bin.";
        H264Encoder[] candidates = [H264Encoder.Nvenc, H264Encoder.NvencOlder, H264Encoder.X264];
#if DEBUG
        // For testing the fallbacks on a PC that does not need them.
        if (Enum.TryParse<H264Encoder>(Environment.GetEnvironmentVariable("CLIPFITTER_ENCODER"), true, out var forced))
            candidates = [forced];
#endif
        var failure = "";
        foreach (var candidate in candidates)
        {
            // Encode one frame with the same options the copies use, so what passes here works.
            try
            {
                Run(Ffmpeg, ["-v", "error", "-f", "lavfi", "-i", "color=s=640x360:r=30", "-frames:v", "1",
                    .. Encoder.CodecArguments(candidate), "-pix_fmt", "yuv420p", "-f", "null", "-"]);
                VideoEncoder = candidate;
                return null;
            }
            catch (ToolException error)
            {
                failure = error.Message.Length > 600 ? error.Message[^600..] : error.Message;
            }
        }
        return "No H.264 encoder works: neither NVIDIA NVENC nor x264 on the CPU.\n\n" + failure;
    }

    /// <summary>Kills a process and waits for it, ignoring one that already ended.</summary>
    public static void Kill(Process? process)
    {
        if (process == null)
            return;
        try
        {
            if (!process.HasExited)
                process.Kill();
            process.WaitForExit(5000);
        }
        catch (InvalidOperationException) { }
        catch (System.ComponentModel.Win32Exception) { }
    }
}
