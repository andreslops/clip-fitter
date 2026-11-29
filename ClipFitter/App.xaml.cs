using System.Globalization;
using System.IO;
using System.Windows;
using ClipFitter.Media;
using ClipFitter.Ui;

namespace ClipFitter;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        // Numbers are shown and typed with a '.' decimal point, and ffmpeg needs it too.
        CultureInfo.DefaultThreadCurrentCulture = CultureInfo.InvariantCulture;
        CultureInfo.DefaultThreadCurrentUICulture = CultureInfo.InvariantCulture;
        Thread.CurrentThread.CurrentCulture = CultureInfo.InvariantCulture;

        if (e.Args is [QuickCompress.Argument, var source])
        {
            ShutdownMode = ShutdownMode.OnExplicitShutdown;     // no window is shown
            CompressAndExit(source);
            return;
        }

        var problem = Tools.Check();
        if (problem != null)
        {
            Dialog.ShowError(null, "Clip Fitter", problem);
            Shutdown(1);
            return;
        }
        PreviewFiles.RemoveStale();

#if DEBUG
        if (e.Args.Length >= 3 && e.Args[0] == "--fittest")
        {
            ShutdownMode = ShutdownMode.OnExplicitShutdown;     // no window is shown
            SelfTest.FitTest(e.Args[1], e.Args[2..]).ContinueWith(done =>
                Dispatcher.Invoke(() => Shutdown(done.IsCompletedSuccessfully ? 0 : 1)));
            return;
        }
        if (e.Args.Length >= 3 && e.Args[0] == "--selftest")
        {
            Screens.PlacementOverride = SelfTest.PlaceOnOtherMonitor;
            // Keep the test's size limits out of the user's own settings.
            Settings.FilePath = Path.Combine(Path.GetTempPath(), "clipfitter-selftest-settings.json");
            File.Delete(Settings.FilePath);
            // And its right-click menu entry out of the real file types.
            ShellMenu.ClassesKey = @"Software\ClipFitter-selftest";
            Microsoft.Win32.Registry.CurrentUser.DeleteSubKeyTree(ShellMenu.ClassesKey, throwOnMissingSubKey: false);
        }
#endif
        var window = new MainWindow();
        MainWindow = window;
        window.Show();

#if DEBUG
        if (e.Args.Length >= 3 && e.Args[0] == "--selftest")
        {
            _ = SelfTest.Run(window, e.Args[1], e.Args[2]);
            return;
        }
#endif
        if (e.Args.Length > 0)          // a video dropped onto the exe or its shortcut
            window.Load(e.Args[0]);
    }

    /// <summary>The right-click "Compress" entry: nothing is shown unless it fails.</summary>
    async void CompressAndExit(string source)
    {
        try
        {
            await Task.Run(() => QuickCompress.Run(source));
            Shutdown(0);
        }
        catch (Exception error)      // whatever went wrong, say so: there is no window to show it
        {
            Dialog.ShowError(null, "Compression failed", Path.GetFileName(source) + "\n\n" + error.Message);
            Shutdown(1);
        }
    }
}
