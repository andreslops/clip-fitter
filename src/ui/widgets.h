#pragma once
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "ui/gfx.h"
#include "ui/view.h"
#include "ui/window.h"

// The app's controls, drawn in its ASCII style.
namespace ui {

// A line of text. Not clickable: the mouse goes through it.
class Label : public Widget {
public:
    Label(std::wstring text, Color color, Font font = {});
    void Set(const std::wstring& text) { Set(text, color_); }
    void Set(const std::wstring& text, const Color& color);
    // Several colours on one line.
    void SetSpans(std::vector<Span> spans);
    const std::wstring& Text() const { return text_; }
    const Color& TextColor() const { return color_; }
    void Paint(Painter& painter) override;
    // The size the text needs.
    float Width(float scale) const;
    float Height() const;

private:
    std::wstring text_;
    std::vector<Span> spans_;
    Color color_;
    Font font_;
};

// Something that is clicked: pressed and released over it.
class Clickable : public Widget {
public:
    std::function<void()> onClick;
    Clickable() { cursor = Cursor::Hand; }
    void MouseDrag(const MouseEvent&) override {}
    void MouseUp(const MouseEvent& event) override;
};

// [ LABEL ]. Hovering inverts the colours.
class TextButton : public Clickable {
public:
    TextButton(std::wstring label, bool primary = false);
    void SetLabel(const std::wstring& label);
    const std::wstring& Label() const { return label_; }
    // The width and height it needs (its padding included).
    float Width(float scale) const;
    float Height() const;
    void Paint(Painter& painter) override;

private:
    std::wstring label_;
    Font font_;
    Color color_;
};

// The one button that matters most (CREATE COPY): a solid, glowing block of moonlight.
class CallToActionButton : public Clickable {
public:
    explicit CallToActionButton(std::wstring label);
    float Width(float scale) const;
    float Height() const;
    Rect PaintBounds() const override;
    void ScaleChanged() override { glow_.Reset(); }
    void Paint(Painter& painter) override;

private:
    std::wstring label_;
    ComPtr<ID2D1Bitmap1> glow_;
    float glowWidth_ = 0, glowHeight_ = 0, glowScale_ = 0;
};

// The preview player's controls. Icons are drawn on a 16 x 16 grid.
enum class Icon { Play, Pause, Start, BackFrame, NextFrame, Fullscreen, ExitFullscreen };

class IconButton : public Clickable {
public:
    IconButton(Icon icon, Color color = palette::Text) : icon_(icon), color_(color) {}
    void SetIcon(Icon icon);
    static constexpr float kWidth = 32, kHeight = 24;
    void Paint(Painter& painter) override;

private:
    Icon icon_;
    Color color_;
};

// The title bar buttons: _ [] x
class CaptionButton : public Clickable {
public:
    CaptionButton(std::wstring label, bool close = false);
    static constexpr float kWidth = 46;
    void Paint(Painter& painter) override;

private:
    std::wstring label_;
    bool close_;
};

// [x] check box
class CheckBox : public Clickable {
public:
    explicit CheckBox(std::wstring label);
    std::function<void(bool)> onToggle;
    bool Checked() const { return checked_; }
    void SetChecked(bool checked);
    float Width(float scale) const;
    static float Height() { return 18; }
    void Paint(Painter& painter) override;

private:
    std::wstring label_;
    bool checked_ = false;
};

// A volume slider drawn as [=====|.........] 100%, from 0 to 300 % in steps of 5.
// Click or drag to set it; double-click to go back to 100 %.
class AsciiSlider : public Widget {
public:
    AsciiSlider() { cursor = Cursor::Hand; }
    std::function<void(double)> onChange;       // the user changed it (1 = 100 %)
    int Percent() const { return percent_; }
    void SetPercent(int percent);
    // The user moves the volume up or down by this many percent.
    void Nudge(int change) { SetFromUser(percent_ + change); }
    static float Width();
    static float Height();
    void Paint(Painter& painter) override;
    void MouseDown(const MouseEvent& event) override;
    void MouseDrag(const MouseEvent& event) override;

private:
    void SetFromUser(int value);
    void SetFromPointer(const MouseEvent& event);
    int percent_ = 100;
    bool dragging_ = false;
};

// [######.........] that fills its width, with a percentage: encoding progress.
class AsciiBar : public Widget {
public:
    AsciiBar() { hittable = false; }
    void SetValue(double value);        // 0 to 1
    double Value() const { return value_; }
    void Paint(Painter& painter) override;

private:
    double value_ = 0;
};

// The trim bar, drawn like the player's seek bar: the selection is filled in, with a handle at
// each end. Press near one and drag to move it.
class Timeline : public Widget {
public:
    Timeline();
    std::function<void(double)> onPress, onDrag;    // fraction of the video
    void Show(double first, double last);
    void Clear();
    // The x position of a fraction of the video. Each end leaves room for a handle, because
    // the handles sit outside the selection: they stay apart however short it is.
    float XOf(double fraction) const;
    double FractionAt(float x) const;
    static constexpr float kHeight = 25;
    void Paint(Painter& painter) override;
    void MouseDown(const MouseEvent& event) override;
    void MouseDrag(const MouseEvent& event) override;

private:
    double first_ = 1, last_ = 0;       // first > last = nothing to show
    bool hasVideo_ = false;
};

// The preview player's seek bar: a rounded track with a round handle, clicked or dragged.
class ScrubBar : public Widget {
public:
    ScrubBar() { cursor = Cursor::Hand; }
    // Fraction under the pointer, while pressed (done = false) and on release (done = true).
    std::function<void(double, bool)> onScrub;
    void SetValue(double value);
    double Value() const { return value_; }
    static constexpr float kHeight = 16;
    void Paint(Painter& painter) override;
    void MouseDown(const MouseEvent& event) override;
    void MouseDrag(const MouseEvent& event) override;
    void MouseUp(const MouseEvent& event) override;

private:
    double FractionAt(float x) const;
    double value_ = 0;
    bool dragging_ = false;
};

// A panel framed with + - | characters, with a title:
//   +--[ TITLE  hint ]---------------+
//   |  content                       |
//   +--------------------------------+
class AsciiBox : public Widget {
public:
    AsciiBox(std::wstring title, Color titleColor = palette::Heading);
    void SetHint(const std::wstring& hint);
    const std::wstring& Hint() const { return hint_; }
    void Paint(Painter& painter) override;

    // Space between the frame and the content.
    static float TopInset();
    static float SideInset();
    static float BottomInset();

private:
    std::wstring title_, hint_;
    Color titleColor_;
};

// A picture, such as the app's icon.
class Image : public Widget {
public:
    explicit Image(int iconResource);
    void ScaleChanged() override { bitmap_.Reset(); }
    void Paint(Painter& painter) override;

private:
    int resource_;
    ComPtr<ID2D1Bitmap1> bitmap_;
};

// A thin scroll bar.
class ScrollBar : public Widget {
public:
    std::function<void(float)> onScroll;        // the new offset
    // `content` and `view` heights, and how far the content is scrolled.
    void Set(float content, float view, float offset);
    static constexpr float kWidth = 10;
    void Paint(Painter& painter) override;
    void MouseDown(const MouseEvent& event) override;
    void MouseDrag(const MouseEvent& event) override;

private:
    Rect Thumb() const;
    float content_ = 0, view_ = 0, offset_ = 0, grab_ = 0;
};

}  // namespace ui
