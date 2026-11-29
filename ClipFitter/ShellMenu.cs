using Microsoft.Win32;

namespace ClipFitter;

/// <summary>
/// The "Open with Clip Fitter" and "Compress with Clip Fitter" entries in Explorer's right-click
/// menu for video files, added for the current user only (no administrator rights).
/// context-menu.ps1 writes the same keys.
/// </summary>
public static class ShellMenu
{
    static readonly string[] Extensions = [".mp4", ".mkv", ".mov"];

    /// <summary>The entries. Explorer lists them in the order of their key names.</summary>
    static readonly (string Name, string Label, string Arguments)[] Entries =
    [
        ("ClipFitter", "Open with Clip Fitter", ""),
        ("ClipFitterCompress", "Compress with Clip Fitter", QuickCompress.Argument + " "),
    ];

    /// <summary>Where the file type keys live. The self-test points this somewhere harmless.</summary>
    public static string ClassesKey { get; set; } = @"Software\Classes";

    // The exe the user started, also for the portable build that unpacks itself elsewhere.
    static string Exe => Environment.ProcessPath!;

    static string Command(string arguments) => $"\"{Exe}\" {arguments}\"%1\"";

    public static string KeyFor(string extension, string name = "ClipFitter") =>
        $@"{ClassesKey}\SystemFileAssociations\{extension}\shell\{name}";

    /// <summary>Whether every video type has every entry, running this exe (not an older copy).</summary>
    public static bool IsAdded() => Extensions.All(extension => Entries.All(entry =>
    {
        using var key = Registry.CurrentUser.OpenSubKey(KeyFor(extension, entry.Name) + @"\command");
        return string.Equals(key?.GetValue(null) as string, Command(entry.Arguments), StringComparison.OrdinalIgnoreCase);
    }));

    public static void Add()
    {
        foreach (var extension in Extensions)
        {
            foreach (var (name, label, arguments) in Entries)
            {
                using var entry = Registry.CurrentUser.CreateSubKey(KeyFor(extension, name));
                entry.SetValue(null, label);
                entry.SetValue("Icon", $"\"{Exe}\",0");
                using var command = entry.CreateSubKey("command");
                command.SetValue(null, Command(arguments));
            }
        }
    }
}
