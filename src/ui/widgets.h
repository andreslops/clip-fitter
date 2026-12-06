#pragma once
#include <functional>
#include <string>
#include <vector>

#include "ui/gfx.h"
#include "ui/view.h"
#include "ui/window.h"

// The app's controls: flat, in black and greys. Hovering brightens them.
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
    // The width the text needs.
    float Width() const;

    bool alignRight = false;        // against the right edge of its bounds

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

class TextButton : public Clickable {
public:
    enum class Style {
        Link,       // just the words
        Small,      // smaller, lighter words
        Main,       // the one that matters most: outlined
    };
    explicit TextButton(std::wstring label, Style style = Style::Link);
    void SetLabel(const std::wstring& label);
    const std::wstring& Label() const { return label_; }
    // The width it needs (its padding included) and its height.
    float Width() const;
    float Height() const;
    void Paint(Painter& painter) override;

private:
    Font TextFont() const;
    std::wstring label_;
    Style style_;
};

// One of a row of choices: the chosen one is outlined.
class ChoiceButton : public Clickable {
public:
    explicit ChoiceButton(std::wstring label) : label_(std::move(label)) {}
    bool Chosen() const { return chosen_; }
    void SetChosen(bool chosen);
    float Width() const;
    static constexpr float kHeight = 28;
    void Paint(Painter& painter) override;

private:
    std::wstring label_;
    bool chosen_ = false;
};

// The preview player's controls. Icons are drawn on a 16 x 16 grid.
enum class Icon { Play, Pause, Start, BackFrame, NextFrame, Fullscreen, ExitFullscreen };

class IconButton : public Clickable {
public:
    IconButton(Icon icon, Color color = palette::Dim) : icon_(icon), color_(color) {}
    void SetIcon(Icon icon);
    static constexpr float kWidth = 34, kHeight = 30;
    void Paint(Painter& painter) override;

private:
    Icon icon_;
    Color color_;
};

// The title bar buttons.
class CaptionButton : public Clickable {
public:
    enum class Kind { Minimize, Maximize, Restore, Fullscreen, Close };
    explicit CaptionButton(Kind kind);
    void SetKind(Kind kind);
    static constexpr float kWidth = 46;
    void Paint(Painter& painter) override;

private:
    Kind kind_;
};

// A tick box with a label.
class CheckBox : public Clickable {
public:
    explicit CheckBox(std::wstring label);
    std::function<void(bool)> onToggle;
    bool Checked() const { return checked_; }
    void SetChecked(bool checked);
    virtual float Width() const;
    void Paint(Painter& painter) override;

    bool compact = false;       // a smaller box and lighter words, like a Small button's

protected:
    // The label, `indent` from the left.
    void PaintLabel(Painter& painter, float indent);
    std::wstring label_;

private:
    bool checked_ = false;
};

// A check box drawn as an on/off switch.
class Toggle : public CheckBox {
public:
    explicit Toggle(std::wstring label) : CheckBox(std::move(label)) {}
    float Width() const override;
    void Paint(Painter& painter) override;
};

// A volume slider with its percentage, from 0 to 300 % in steps of 5.
// Click or drag to set it; double-click to go back to 100 %.
class Slider : public Widget {
public:
    explicit Slider(float trackWidth) : track_(trackWidth) { cursor = Cursor::Hand; }
    std::function<void(double)> onChange;       // the user changed it (1 = 100 %)
    int Percent() const { return percent_; }
    void SetPercent(int percent);
    // The user moves the volume up or down by this many percent.
    void Nudge(int change) { SetFromUser(percent_ + change); }
    float Width() const;                        // the track and the percentage
    void SetTrack(float width) { track_ = width; }
    static constexpr float kHeight = 18;
    void Paint(Painter& painter) override;
    void MouseDown(const MouseEvent& event) override;
    void MouseDrag(const MouseEvent& event) override;

private:
    void SetFromUser(int value);
    void SetFromPointer(const MouseEvent& event);
    float track_;
    int percent_ = 100;
    bool dragging_ = false;
};

// A thin line that fills up, with a percentage: encoding progress.
class ProgressBar : public Widget {
public:
    ProgressBar() { hittable = false; }
    void SetValue(double value);        // 0 to 1
    double Value() const { return value_; }
    void Paint(Painter& painter) override;

private:
    double value_ = 0;
};

// The trim bar: the selection is filled in, with a handle at each end. Press near one and drag
// to move it.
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
    static constexpr float kHeight = 16;
    void Paint(Painter& painter) override;
    void MouseDown(const MouseEvent& event) override;
    void MouseDrag(const MouseEvent& event) override;

private:
    double first_ = 1, last_ = 0;       // first > last = nothing to show
    bool hasVideo_ = false;
};

// The preview player's seek bar: a track with a round handle, clicked or dragged.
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

// A thin scroll bar.
class ScrollBar : public Widget {
public:
    std::function<void(float)> onScroll;        // the new offset
    // `content` and `view` heights, and how far the content is scrolled.
    void Set(float content, float view, float offset);
    static constexpr float kWidth = 12;
    void Paint(Painter& painter) override;
    void MouseDown(const MouseEvent& event) override;
    void MouseDrag(const MouseEvent& event) override;

private:
    Rect Thumb() const;
    float content_ = 0, view_ = 0, offset_ = 0, grab_ = 0;
};

}  // namespace ui
