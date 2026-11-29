using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Shell;

namespace ClipFitter.Ui;

/// <summary>
/// Smooth (anti-aliased) rounded corners for borderless windows on Windows 10, which cannot
/// round windows by itself.
///
/// The window's glass frame is extended over the whole window, which makes Windows blend
/// the window with what is behind it, and the window is drawn transparent except for a
/// rounded frame. Unlike a see-through (layered) window this keeps the shadow and lets the
/// player's native video surface show.
/// </summary>
public static class RoundedCorners
{
    public const double Radius = 5;

    /// <param name="frame">The border around all of the window's content. It gets the rounded
    /// corners, and its content is clipped to match.</param>
    /// <param name="square">While this returns true (fullscreen, say) the corners are square.</param>
    public static void Apply(Window window, Border frame, Func<bool>? square = null)
    {
        var chrome = WindowChrome.GetWindowChrome(window) ?? new WindowChrome { UseAeroCaptionButtons = false };
        chrome.GlassFrameThickness = new Thickness(-1);     // glass everywhere: per-pixel transparency
        chrome.CornerRadius = new CornerRadius(0);
        WindowChrome.SetWindowChrome(window, chrome);

        // Paint the window clear; the frame and its content paint everything else.
        frame.Background ??= window.Background;
        window.Background = Brushes.Transparent;
        window.SourceInitialized += (_, _) =>
        {
            if (PresentationSource.FromVisual(window) is HwndSource source)
                source.CompositionTarget.BackgroundColor = Colors.Transparent;
        };

        void Update()
        {
            var radius = square?.Invoke() == true || window.WindowState == WindowState.Maximized ? 0 : Radius;
            frame.CornerRadius = new CornerRadius(radius);
            // Border does not clip what is inside it, so clip the content to the inner curve.
            if (frame.Child is FrameworkElement content)
            {
                var inner = Math.Max(0, radius - frame.BorderThickness.Left);
                content.Clip = new RectangleGeometry(new Rect(content.RenderSize), inner, inner);
            }
        }
        frame.SizeChanged += (_, _) => Update();
        window.StateChanged += (_, _) => Update();
        updates[window] = Update;
        window.Closed += (_, _) => updates.Remove(window);
    }

    static readonly Dictionary<Window, Action> updates = [];

    /// <summary>Applies the shape again, e.g. after entering or leaving fullscreen.</summary>
    public static void Update(Window window)
    {
        if (updates.TryGetValue(window, out var update))
            update();
    }
}
