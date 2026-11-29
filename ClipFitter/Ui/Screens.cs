using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;

namespace ClipFitter.Ui;

/// <summary>Monitor bounds, for fullscreen and for placing windows.</summary>
public static class Screens
{
    [StructLayout(LayoutKind.Sequential)]
    struct NativeRect { public int Left, Top, Right, Bottom; }

    [StructLayout(LayoutKind.Sequential)]
    struct MonitorInfo
    {
        public int Size;
        public NativeRect Bounds;
        public NativeRect WorkArea;
        public int Flags;
    }

    delegate bool MonitorCallback(IntPtr monitor, IntPtr dc, IntPtr rect, IntPtr data);

    [DllImport("user32.dll")]
    static extern IntPtr MonitorFromWindow(IntPtr window, int flags);

    [DllImport("user32.dll")]
    static extern bool GetMonitorInfo(IntPtr monitor, ref MonitorInfo info);

    [DllImport("user32.dll")]
    static extern bool EnumDisplayMonitors(IntPtr dc, IntPtr clip, MonitorCallback callback, IntPtr data);

    [DllImport("user32.dll")]
    static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int width, int height, uint flags);

    const int DefaultToNearest = 2;
    const int PrimaryFlag = 1;

    /// <summary>
    /// When set, windows call this instead of placing themselves. The self-test uses it to
    /// keep its windows off the main monitor.
    /// </summary>
    public static Action<Window>? PlacementOverride { get; set; }

    /// <summary>The whole area of the window's monitor, in device-independent pixels.</summary>
    public static Rect BoundsOf(Window window)
    {
        var handle = new WindowInteropHelper(window).Handle;
        var info = new MonitorInfo { Size = Marshal.SizeOf<MonitorInfo>() };
        if (!GetMonitorInfo(MonitorFromWindow(handle, DefaultToNearest), ref info))
            return new Rect(0, 0, SystemParameters.PrimaryScreenWidth, SystemParameters.PrimaryScreenHeight);
        var dpi = VisualTreeHelper.GetDpi(window);
        var b = info.Bounds;
        return new Rect(b.Left / dpi.DpiScaleX, b.Top / dpi.DpiScaleY,
            (b.Right - b.Left) / dpi.DpiScaleX, (b.Bottom - b.Top) / dpi.DpiScaleY);
    }

    /// <summary>Work areas of all monitors in device pixels, and whether each is the main one.</summary>
    public static List<(Int32Rect WorkArea, bool Primary)> All()
    {
        var found = new List<(Int32Rect, bool)>();
        EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero, (monitor, _, _, _) =>
        {
            var info = new MonitorInfo { Size = Marshal.SizeOf<MonitorInfo>() };
            if (GetMonitorInfo(monitor, ref info))
            {
                var w = info.WorkArea;
                found.Add((new Int32Rect(w.Left, w.Top, w.Right - w.Left, w.Bottom - w.Top), (info.Flags & PrimaryFlag) != 0));
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    /// <summary>Moves a shown window, in device pixels, without resizing or activating it.</summary>
    public static void MoveTo(Window window, int x, int y)
    {
        const uint NoSize = 0x1, NoZOrder = 0x4, NoActivate = 0x10;
        SetWindowPos(new WindowInteropHelper(window).EnsureHandle(), IntPtr.Zero, x, y, 0, 0, NoSize | NoZOrder | NoActivate);
    }
}
