using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;

namespace ClipFitter.Ui;

/// <summary>
/// A native child window that video frames are drawn into directly with GDI.
///
/// WPF only puts new pictures on screen at its own render ticks, which arrive unevenly
/// (especially with monitors of different refresh rates) and make 60 fps video stutter.
/// Drawing straight into a window shows each frame the moment the player decides to.
/// Being a separate window, WPF content cannot be drawn on top of it.
/// </summary>
public sealed class VideoSurface : HwndHost
{
    const string ClassName = "ClipFitterVideoSurface";
    const int WM_PAINT = 0x000F, WM_ERASEBKGND = 0x0014, WM_SETCURSOR = 0x0020,
        WM_MOUSEMOVE = 0x0200, WM_LBUTTONDBLCLK = 0x0203, WM_MOUSEWHEEL = 0x020A;
    const int BLACKNESS = 0x42;

    static WndProc? classProc;      // kept alive for as long as the class is registered
    static readonly Dictionary<IntPtr, VideoSurface> surfaces = [];

    readonly object gate = new();
    IntPtr window;
    byte[]? pixels;
    int width, height, areaWidth, areaHeight;
    (int X, int Y) lastPointer;

    /// <summary>The picture was double-clicked.</summary>
    public event Action? DoubleClicked;

    /// <summary>The mouse moved over the picture.</summary>
    public event Action? PointerMoved;

    /// <summary>The wheel turned over the picture; 120 per notch, positive away from the user.</summary>
    public event Action<int>? WheelTurned;

    /// <summary>Hide the mouse pointer over the picture (fullscreen playback).</summary>
    public bool HideCursor { get; set; }

    /// <summary>
    /// Draws a BGRA picture centred in an area (device pixels) whose top-left corner is the
    /// top-left of this surface; the rest of the area is painted black. The surface keeps the
    /// array to repaint from, so do not reuse it until another picture has been drawn.
    /// </summary>
    public void Present(byte[] bgra, int pictureWidth, int pictureHeight, int areaW, int areaH)
    {
        lock (gate)
        {
            (pixels, width, height, areaWidth, areaHeight) = (bgra, pictureWidth, pictureHeight, areaW, areaH);
            Paint();
        }
    }

    /// <summary>Forgets the picture and paints the surface black.</summary>
    public void Clear()
    {
        lock (gate)
        {
            pixels = null;
            Paint();
        }
    }

    void Paint()
    {
        if (window == IntPtr.Zero)
            return;
        var dc = GetDC(window);
        try
        {
            GetClientRect(window, out var client);
            if (pixels == null)
            {
                PatBlt(dc, 0, 0, client.Right, client.Bottom, BLACKNESS);
                return;
            }
            var x = (areaWidth - width) / 2;
            var y = (areaHeight - height) / 2;
            var right = Math.Max(client.Right, areaWidth);
            var bottom = Math.Max(client.Bottom, areaHeight);
            Black(dc, 0, 0, right, y);                              // above
            Black(dc, 0, y + height, right, bottom - y - height);   // below
            Black(dc, 0, y, x, height);                             // left
            Black(dc, x + width, y, right - x - width, height);     // right
            var header = new BitmapInfoHeader
            {
                Size = Marshal.SizeOf<BitmapInfoHeader>(), Width = width, Height = -height,  // negative: top row first
                Planes = 1, BitCount = 32,
            };
            SetDIBitsToDevice(dc, x, y, (uint)width, (uint)height, 0, 0, 0, (uint)height, pixels, ref header, 0);
        }
        finally
        {
            ReleaseDC(window, dc);
        }
    }

    static void Black(IntPtr dc, int x, int y, int w, int h)
    {
        if (w > 0 && h > 0)
            PatBlt(dc, x, y, w, h, BLACKNESS);
    }

    // ---- the native window

    protected override HandleRef BuildWindowCore(HandleRef parent)
    {
        if (classProc == null)
        {
            classProc = ClassProc;
            var windowClass = new WndClass
            {
                Style = 0x0008,     // CS_DBLCLKS: deliver double-clicks
                WndProc = Marshal.GetFunctionPointerForDelegate(classProc),
                Instance = GetModuleHandle(null),
                Cursor = LoadCursor(IntPtr.Zero, 32512),    // IDC_ARROW
                ClassName = ClassName,
            };
            RegisterClass(ref windowClass);
        }
        const int WS_CHILD = 0x40000000, WS_VISIBLE = 0x10000000, WS_CLIPSIBLINGS = 0x04000000;
        window = CreateWindowEx(0, ClassName, "", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
            0, 0, 1, 1, parent.Handle, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
        surfaces[window] = this;
        return new HandleRef(this, window);
    }

    protected override void DestroyWindowCore(HandleRef hwnd)
    {
        lock (gate)
        {
            surfaces.Remove(hwnd.Handle);
            DestroyWindow(hwnd.Handle);
            window = IntPtr.Zero;
        }
    }

    static IntPtr ClassProc(IntPtr hwnd, int message, IntPtr wParam, IntPtr lParam)
    {
        surfaces.TryGetValue(hwnd, out var surface);
        switch (message)
        {
            case WM_ERASEBKGND:
                return 1;           // Paint covers everything
            case WM_PAINT when surface != null:
                ValidateRect(hwnd, IntPtr.Zero);
                lock (surface.gate)
                    surface.Paint();
                return 0;
            case WM_SETCURSOR when surface is { HideCursor: true }:
                SetCursor(IntPtr.Zero);
                return 1;
            case WM_MOUSEMOVE:
                // Windows also sends this when the pointer stays put but the window under it changes.
                GetCursorPos(out var point);
                if (surface != null && (point.X, point.Y) != surface.lastPointer)
                {
                    surface.lastPointer = (point.X, point.Y);
                    surface.PointerMoved?.Invoke();
                }
                break;
            case WM_LBUTTONDBLCLK:
                surface?.DoubleClicked?.Invoke();
                return 0;
            case WM_MOUSEWHEEL:
                surface?.WheelTurned?.Invoke((short)((long)wParam >> 16));
                return 0;
        }
        return DefWindowProc(hwnd, message, wParam, lParam);
    }

    // ---- Win32

    delegate IntPtr WndProc(IntPtr hwnd, int message, IntPtr wParam, IntPtr lParam);

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct WndClass
    {
        public uint Style;
        public IntPtr WndProc;
        public int ClassExtra, WindowExtra;
        public IntPtr Instance, Icon, Cursor, Background;
        public string? MenuName;
        public string ClassName;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct BitmapInfoHeader
    {
        public int Size, Width, Height;
        public short Planes, BitCount;
        public int Compression, ImageSize, XPelsPerMeter, YPelsPerMeter, ColoursUsed, ColoursImportant;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct NativeRect { public int Left, Top, Right, Bottom; }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern ushort RegisterClass(ref WndClass windowClass);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr CreateWindowEx(int exStyle, string className, string title, int style, int x, int y,
        int width, int height, IntPtr parent, IntPtr menu, IntPtr instance, IntPtr param);
    [DllImport("user32.dll")] static extern bool DestroyWindow(IntPtr hwnd);
    [DllImport("user32.dll")] static extern IntPtr DefWindowProc(IntPtr hwnd, int message, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] static extern bool ValidateRect(IntPtr hwnd, IntPtr rect);
    [DllImport("user32.dll")] static extern IntPtr SetCursor(IntPtr cursor);
    [DllImport("user32.dll")] static extern IntPtr LoadCursor(IntPtr instance, int name);
    [DllImport("user32.dll")] static extern IntPtr GetDC(IntPtr hwnd);
    [DllImport("user32.dll")] static extern int ReleaseDC(IntPtr hwnd, IntPtr dc);
    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr hwnd, out NativeRect rect);
    [DllImport("user32.dll")] static extern bool GetCursorPos(out NativePoint point);

    [StructLayout(LayoutKind.Sequential)]
    struct NativePoint { public int X, Y; }
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr GetModuleHandle(string? name);
    [DllImport("gdi32.dll")] static extern bool PatBlt(IntPtr dc, int x, int y, int width, int height, int rop);
    [DllImport("gdi32.dll")]
    static extern int SetDIBitsToDevice(IntPtr dc, int x, int y, uint width, uint height, int srcX, int srcY,
        uint startScan, uint lines, byte[] bits, ref BitmapInfoHeader header, uint usage);
}
