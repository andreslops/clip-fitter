using System.IO;
using System.Text.Json;

namespace ClipFitter;

/// <summary>
/// What the app remembers between runs, kept as JSON in %APPDATA%\ClipFitter\settings.json.
/// A missing or damaged file just means the defaults.
/// </summary>
public sealed class Settings
{
    /// <summary>The size limit as typed in the OUTPUT panel, in MB.</summary>
    public string SizeLimit { get; set; } = "20";

    /// <summary>Where the settings live. The self-test points this at a scratch file.</summary>
    public static string FilePath { get; set; } = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "ClipFitter", "settings.json");

    static readonly JsonSerializerOptions Format = new() { WriteIndented = true };

    public static Settings Load()
    {
        try
        {
            return JsonSerializer.Deserialize<Settings>(File.ReadAllText(FilePath)) ?? new Settings();
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException)
        {
            return new Settings();
        }
    }

    /// <summary>Writes the settings; if that fails (read-only folder, say) they are simply not kept.</summary>
    public void Save()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(FilePath)!);
            File.WriteAllText(FilePath, JsonSerializer.Serialize(this, Format));
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
        }
    }
}
