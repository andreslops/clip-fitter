using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Shell;

namespace ClipFitter.Ui;

/// <summary>Message and yes/no boxes in the app's own style, instead of the grey system ones.</summary>
public sealed class Dialog : Window
{
    bool answer;

    Dialog(Window? owner, string title, string message, Brush accent, bool question)
    {
        Title = title;
        Owner = owner;
        WindowStartupLocation = owner != null ? WindowStartupLocation.CenterOwner : WindowStartupLocation.CenterScreen;
        WindowStyle = WindowStyle.None;
        ResizeMode = ResizeMode.NoResize;
        SizeToContent = SizeToContent.WidthAndHeight;
        ShowInTaskbar = owner == null;
        Background = Palette.Panel;
        UseLayoutRounding = true;
        WindowChrome.SetWindowChrome(this, new WindowChrome
        {
            CaptionHeight = 32, ResizeBorderThickness = new Thickness(0), GlassFrameThickness = new Thickness(0),
            UseAeroCaptionButtons = false,
        });

        var heading = new TextBlock
        {
            Text = title.ToUpperInvariant(), Foreground = accent, FontWeight = FontWeights.Bold,
            FontSize = Palette.HeadingSize, FontFamily = Palette.Mono, Margin = new Thickness(14, 0, 0, 0),
            VerticalAlignment = VerticalAlignment.Center,
        };
        var titleBar = new Border { Background = Palette.TitleBar, Height = 32, Child = heading };

        var text = new TextBox
        {
            Text = message, IsReadOnly = true, TextWrapping = TextWrapping.Wrap, BorderThickness = new Thickness(0),
            Background = Brushes.Transparent, Foreground = Palette.Text, FontFamily = Palette.Mono,
            FontSize = Palette.BodySize, MaxWidth = 620, MaxHeight = 420, MinWidth = 320,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto, CaretBrush = Brushes.Transparent,
            SelectionBrush = Palette.Accent, Margin = new Thickness(18, 16, 18, 10),
        };

        var buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(12, 4, 12, 12) };
        Button Add(string label, bool primary, bool result)
        {
            var button = new Button
            {
                Content = label, Margin = new Thickness(8, 0, 0, 0),
                Style = (Style)Application.Current.FindResource(primary ? "PrimaryButton" : "AsciiButton"),
            };
            button.Click += (_, _) => { answer = result; Close(); };
            buttons.Children.Add(button);
            return button;
        }
        if (question)
        {
            Add("YES", true, true);
            Add("NO", false, false);
        }
        else
        {
            Add("OK", true, true);
        }

        var layout = new DockPanel();
        DockPanel.SetDock(titleBar, Dock.Top);
        DockPanel.SetDock(buttons, Dock.Bottom);
        layout.Children.Add(titleBar);
        layout.Children.Add(buttons);
        layout.Children.Add(text);
        var frame = new Border { BorderBrush = Palette.Frame, BorderThickness = new Thickness(1), Child = layout };
        Content = frame;
        RoundedCorners.Apply(this, frame);

        // Enter answers yes / OK, Escape answers no.
        PreviewKeyDown += (_, e) =>
        {
            if (e.Key == Key.Enter) { answer = true; Close(); }
            else if (e.Key == Key.Escape) { answer = false; Close(); }
        };
    }

    public static void ShowError(Window? owner, string title, string message) =>
        new Dialog(owner, title, message, Palette.End, question: false).ShowDialog();

    public static bool Ask(Window? owner, string title, string message)
    {
        var dialog = new Dialog(owner, title, message, Palette.Heading, question: true);
        dialog.ShowDialog();
        return dialog.answer;
    }
}
