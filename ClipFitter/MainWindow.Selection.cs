using System.Globalization;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media.Imaging;
using ClipFitter.Media;
using ClipFitter.Ui;

namespace ClipFitter;

// The selection: which frames the copy starts and ends on, how they are chosen and previewed.
public partial class MainWindow
{
    /// <summary>First and last frame of the selection, numbered from 0.</summary>
    int[] frames = [0, 0];

    /// <summary>The selection as (first, last).</summary>
    public (int First, int Last) Selection => (frames[0], frames[1]);

    readonly List<EdgeCard> cards = [];
    EdgeCard StartCard => cards[0];
    EdgeCard EndCard => cards[1];

    /// <summary>The card (0 = start, 1 = end) that the Left and Right keys move.</summary>
    int active;

    /// <summary>Text each frame/time box was last filled with, to tell typing from what we put there.</summary>
    readonly Dictionary<TextBox, string> shownText = [];

    FrameCache? frameCache;

    /// <summary>The frame each preview wants to show; read from the cache's worker threads.</summary>
    readonly int[] wantedFrame = [-1, -1];

    /// <summary>The frame each preview is showing.</summary>
    readonly int[] shownFrame = [-1, -1];

    int dragging = -1;          // the timeline handle being dragged, or -1

    void BuildCards()
    {
        // Smaller previews on small screens so the whole window stays visible.
        var room = (SystemParameters.WorkArea.Height - 800) / 270;
        var zoom = Math.Clamp(room, 0.6, 1.0);
        for (var side = 0; side < 2; side++)
        {
            var card = new EdgeCard(side, Math.Round(480 * zoom), Math.Round(270 * zoom));
            Grid.SetColumn(card, side * 2);
            Cards.Children.Add(card);
            cards.Add(card);
            card.Picked += Pick;
            card.Stepped += (c, step) => StepBy(c.Side, step);
            foreach (var (box, kind) in new[] { (card.FrameBox, Field.Frame), (card.TimeBox, Field.Time) })
            {
                var cardSide = side;
                box.TextChanged += (_, _) => Typing(cardSide, kind);
                box.LostKeyboardFocus += (_, _) => Commit(cardSide, kind);
                box.GotKeyboardFocus += (_, _) => SetActive(cardSide);
                box.PreviewKeyDown += (_, e) => FieldKey(cardSide, kind, box, e);
            }
        }
    }

    void BuildSelection()
    {
        TimelineBar.Pressed += TimelinePressed;
        TimelineBar.Dragged += TimelineDragged;
        SetActive(0);
    }

    enum Field { Frame, Time }

    TextBox Box(int side, Field kind) => kind == Field.Frame ? cards[side].FrameBox : cards[side].TimeBox;

    // ---- choosing frames

    /// <summary>Moves one end of the selection; the other end follows if they would cross.</summary>
    public void SetFrame(int side, int frame)
    {
        if (Video == null)
            return;
        frame = Video.Clamp(frame);
        frames[side] = frame;
        var crossed = frames[0] > frames[1];
        if (crossed)
            frames[1 - side] = frame;
        Refresh(side);
        if (crossed)
            Refresh(1 - side);
        frameCache?.SetSelection(frames[0], frames[1]);
    }

    /// <summary>Fills in a card's fields and preview, and the timeline, from the selection.</summary>
    void Refresh(int side)
    {
        var video = Video!;
        var frame = frames[side];
        var time = side == 0 ? video.StartTime(frame) : video.EndTime(frame);
        Fill(Box(side, Field.Frame), (frame + 1).ToString(CultureInfo.InvariantCulture));
        Fill(Box(side, Field.Time), time.ToString("0.000", CultureInfo.InvariantCulture));
        ShowPreview(side, frame);
        TimelineBar.Show(video.StartTime(frames[0]) / video.Duration, video.EndTime(frames[1]) / video.Duration);
        UpdateEstimate();
    }

    void Fill(TextBox box, string text)
    {
        shownText[box] = text;
        box.Text = text;
    }

    /// <summary>The frame typed in a field, or null while it is not a new, usable number.</summary>
    int? Parse(int side, Field kind)
    {
        var box = Box(side, kind);
        var text = box.Text.Trim().Replace(',', '.');
        if (Video == null || shownText.GetValueOrDefault(box) == text)
            return null;
        if (kind == Field.Frame)
            return int.TryParse(text, out var number) ? Video.Clamp(number - 1) : null;
        if (!double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out var seconds) || !double.IsFinite(seconds))
            return null;
        return Video.Clamp(side == 0 ? Video.FrameAtStart(seconds) : Video.FrameAtEnd(seconds));
    }

    /// <summary>Previews what is being typed without moving the selection until Enter.</summary>
    void Typing(int side, Field kind)
    {
        if (Parse(side, kind) is not int frame)
            return;
        ShowPreview(side, frame);
        Say($"preview: the copy would {(side == 0 ? "start" : "end")} on frame {frame + 1}. Press Enter to apply.");
    }

    void Commit(int side, Field kind)
    {
        if (Video == null || encoding != null || loading)
            return;
        if (Parse(side, kind) is int frame)
        {
            SetFrame(side, frame);
            Say("ready");
        }
        else
        {
            Refresh(side);      // put back the text for the current frame
        }
    }

    /// <summary>Applies anything typed in the frame and time fields but not confirmed yet.</summary>
    public void ApplyTypedFields()
    {
        for (var side = 0; side < 2; side++)
            foreach (var kind in new[] { Field.Frame, Field.Time })
                if (Parse(side, kind) is int frame)
                    SetFrame(side, frame);
    }

    void StepBy(int side, Step step)
    {
        if (Video == null || encoding != null || loading)
            return;
        SetActive(side);
        var amount = step.Frames + step.Seconds * (int)Math.Round(Video.Fps);
        SetFrame(side, frames[side] + amount);
    }

    // ---- keyboard

    void SetActive(int side)
    {
        active = side;
        for (var i = 0; i < cards.Count; i++)
            cards[i].Active = i == side;
    }

    void Pick(EdgeCard card)
    {
        SetActive(card.Side);
        card.PreviewArea.Focus();       // also applies a half-typed field
    }

    /// <summary>Left and Right move the active end by one frame, unless a text box needs them.</summary>
    void KeyPressed(object sender, KeyEventArgs e)
    {
        if (e.Key is not (Key.Left or Key.Right) || Keyboard.FocusedElement is TextBox)
            return;             // text boxes handle their own keys (see FieldKey)
        StepBy(active, new Step(e.Key == Key.Right ? 1 : -1, 0));
        e.Handled = true;
    }

    void FieldKey(int side, Field kind, TextBox box, KeyEventArgs e)
    {
        switch (e.Key)
        {
            case Key.Enter:
                Commit(side, kind);
                box.SelectAll();
                e.Handled = true;
                break;
            case Key.Up or Key.Down:
                StepBy(side, new Step(e.Key == Key.Up ? 1 : -1, 0));
                e.Handled = true;
                break;
            case Key.Left or Key.Right:
                // With nothing half typed, the arrows step frames; otherwise they move the cursor.
                SetActive(side);
                if (shownText.GetValueOrDefault(box) == box.Text.Trim())
                {
                    StepBy(side, new Step(e.Key == Key.Right ? 1 : -1, 0));
                    e.Handled = true;
                }
                break;
        }
    }

    // ---- timeline

    void TimelinePressed(double fraction)
    {
        if (Video == null || encoding != null || loading)
            return;
        // The nearer handle; when they overlap, the side of the click decides.
        var first = Video.StartTime(frames[0]) / Video.Duration;
        var last = Video.EndTime(frames[1]) / Video.Duration;
        dragging = Math.Abs(TimelineBar.XOf(first) - TimelineBar.XOf(last)) < 2
            ? (fraction < first ? 0 : 1)
            : (Math.Abs(fraction - first) <= Math.Abs(fraction - last) ? 0 : 1);
        SetActive(dragging);
        TimelineDragged(fraction);
    }

    void TimelineDragged(double fraction)
    {
        if (dragging < 0 || Video == null || encoding != null || loading)
            return;
        var time = fraction * Video.Duration;
        SetFrame(dragging, dragging == 0 ? Video.FrameAtStart(time) : Video.FrameAtEnd(time));
    }

    // ---- previews

    void StartFrameCache(Video video)
    {
        frameCache?.Dispose();
        var scale = System.Windows.Media.VisualTreeHelper.GetDpi(this).DpiScaleX;
        frameCache = new FrameCache(video,
            (int)Math.Round(StartCard.PreviewArea.Width * scale), (int)Math.Round(StartCard.PreviewArea.Height * scale));
        frameCache.FrameReady += FrameDecoded;
        wantedFrame[0] = wantedFrame[1] = -1;
        frameCache.SetSelection(0, video.Count - 1);
    }

    /// <summary>Shows a frame in a card: at once if it is decoded already, otherwise when it is.</summary>
    void ShowPreview(int side, int frame)
    {
        var cache = frameCache;
        if (cache == null || Video == null)
            return;
        wantedFrame[side] = frame;
        if (ShowCached(side, frame))
            return;
        // Not decoded yet: show the nearest picture there is, dimmed, until it is.
        if (cache.TryGetNearest(frame) is var (near, jpeg))
            cards[side].ShowStandIn(DecodeJpeg(jpeg), Caption(frame), near + 1);
        else
            cards[side].ShowWaiting(Caption(frame));
        shownFrame[side] = -1;
        cache.Request(frame);
    }

    /// <summary>Called on a cache worker thread for every frame decoded.</summary>
    void FrameDecoded(int frame)
    {
        for (var side = 0; side < 2; side++)
        {
            if (wantedFrame[side] != frame)
                continue;
            var s = side;
            Dispatcher.BeginInvoke(() => { if (wantedFrame[s] == frame) ShowCached(s, frame); });
        }
    }

    bool ShowCached(int side, int frame)
    {
        var cache = frameCache!;
        if (cache.Failed(frame))
        {
            cards[side].ShowMessage("[ NO PREVIEW ]");
            return true;
        }
        if (cache.TryGet(frame) is not byte[] jpeg)
            return false;
        cards[side].ShowPicture(DecodeJpeg(jpeg), Caption(frame));
        shownFrame[side] = frame;
        return true;
    }

    string Caption(int frame) => $"frame {frame + 1} @ {Video!.StartTime(frame):0.000}s";

    static BitmapSource DecodeJpeg(byte[] jpeg)
    {
        using var stream = new MemoryStream(jpeg);
        var decoder = new JpegBitmapDecoder(stream, BitmapCreateOptions.PreservePixelFormat, BitmapCacheOption.OnLoad);
        var bitmap = decoder.Frames[0];
        bitmap.Freeze();
        return bitmap;
    }
}
