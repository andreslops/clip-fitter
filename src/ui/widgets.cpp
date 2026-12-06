#include "ui/widgets.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "core/util.h"

namespace ui {
namespace {

constexpr float kLinkPadding = 4;
constexpr float kMainPadding = 20;
constexpr float kChoicePadding = 12;
constexpr float kHandleRadius = 6;
constexpr float kValueGap = 10, kValueWidth = 44;       // a percentage beside a bar
constexpr float kBoxSize = 16, kSwitchWidth = 42, kSwitchHeight = 24, kLabelGap = 10;
constexpr float kSmallBoxSize = 13, kSmallLabelGap = 7;
constexpr int kSliderTop = 300;

const Font kBody{};
const Font kName{kNameSize};

// Where to put a line of text so that it is centred between `top` and `top + height`.
float Centred(const Font& font, float top, float height) { return std::floor(top + (height - LineHeight(font)) / 2); }

// The 2 px line sliders and bars are drawn as.
void Track(Painter& painter, const Color& color, float from, float to, float middle) {
    painter.FillRounded({from, middle - 1, std::max(0.f, to - from), 2}, 1, color);
}

// A percentage, right-aligned so that it ends at `right`.
void PaintPercent(Painter& painter, int percent, float right, float top, float height, const Color& color) {
    const std::wstring text = core::Format(L"%d%%", percent);
    painter.Text(text, kBody, right - TextWidth(text, kBody), Centred(kBody, top, height), color);
}

ID2D1PathGeometry* Geometry(Icon icon) {
    static std::map<Icon, ComPtr<ID2D1PathGeometry>> cache;
    ComPtr<ID2D1PathGeometry>& geometry = cache[icon];
    if (geometry) return geometry.Get();

    // Each figure is a list of x, y pairs.
    using Figure = std::vector<float>;
    std::vector<Figure> figures;
    auto box = [](float x, float y, float right, float bottom) { return Figure{x, y, right, y, right, bottom, x, bottom}; };
    switch (icon) {
        case Icon::Play: figures = {{3, 1, 14, 8, 3, 15}}; break;
        case Icon::Pause: figures = {box(3, 1, 6.5f, 15), box(9.5f, 1, 13, 15)}; break;
        case Icon::Start: figures = {box(2, 2, 4.5f, 14), {14, 2, 5.5f, 8, 14, 14}}; break;
        case Icon::BackFrame: figures = {{9, 2, 1, 8, 9, 14}, box(11.5f, 2, 14, 14)}; break;
        case Icon::NextFrame: figures = {box(2, 2, 4.5f, 14), {7, 2, 15, 8, 7, 14}}; break;
        case Icon::Fullscreen:
            figures = {{1, 1, 6, 1, 6, 3, 3, 3, 3, 6, 1, 6}, {10, 1, 15, 1, 15, 6, 13, 6, 13, 3, 10, 3},
                       {15, 10, 15, 15, 10, 15, 10, 13, 13, 13, 13, 10}, {6, 15, 1, 15, 1, 10, 3, 10, 3, 13, 6, 13}};
            break;
        case Icon::ExitFullscreen:
            figures = {{4, 1, 6, 1, 6, 6, 1, 6, 1, 4, 4, 4}, {10, 1, 12, 1, 12, 4, 15, 4, 15, 6, 10, 6},
                       {10, 10, 15, 10, 15, 12, 12, 12, 12, 15, 10, 15}, {1, 10, 6, 10, 6, 15, 4, 15, 4, 12, 1, 12}};
            break;
    }
    Graphics().d2d->CreatePathGeometry(&geometry);
    ComPtr<ID2D1GeometrySink> sink;
    geometry->Open(&sink);
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    for (const Figure& figure : figures) {
        sink->BeginFigure({figure[0], figure[1]}, D2D1_FIGURE_BEGIN_FILLED);
        for (size_t i = 2; i + 1 < figure.size(); i += 2) sink->AddLine({figure[i], figure[i + 1]});
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    }
    sink->Close();
    return geometry.Get();
}

}  // namespace

// ---- Label

Label::Label(std::wstring text, Color color, Font font) : text_(std::move(text)), color_(color), font_(font) { hittable = false; }

void Label::Set(const std::wstring& text, const Color& color) {
    if (text == text_ && spans_.empty() && color.r == color_.r && color.g == color_.g && color.b == color_.b) return;
    text_ = text;
    color_ = color;
    spans_.clear();
    Invalidate();
}

void Label::SetSpans(std::vector<Span> spans) {
    spans_ = std::move(spans);
    text_.clear();
    for (const Span& span : spans_) text_ += span.text;
    Invalidate();
}

float Label::Width() const { return TextWidth(text_, font_); }

void Label::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const float x = alignRight ? r.x + std::max(0.f, std::floor(r.w - Width())) : r.x;
    if (spans_.empty())
        painter.TextTrimmed(text_, font_, x, r.y, r.Right() - x, color_);
    else
        painter.Spans(spans_, font_, x, r.y, r.Right() - x);
}

// ---- buttons

void Clickable::MouseUp(const MouseEvent& event) {
    if (!Enabled() || !Bounds().Contains(event.x, event.y) || !onClick) return;
    // A copy: the click may remove the button.
    std::function<void()> click = onClick;
    click();
}

TextButton::TextButton(std::wstring label, Style style) : label_(std::move(label)), style_(style) {}

void TextButton::SetLabel(const std::wstring& label) {
    label_ = label;
    Invalidate();
}

Font TextButton::TextFont() const {
    if (style_ == Style::Small) return {kSmallSize};
    return {kBodySize, DWRITE_FONT_WEIGHT_SEMI_BOLD};
}

float TextButton::Width() const {
    const float padding = style_ == Style::Main ? kMainPadding : kLinkPadding;
    return std::ceil(TextWidth(label_, TextFont())) + 2 * padding;
}

float TextButton::Height() const { return style_ == Style::Main ? 34.f : 30.f; }

void TextButton::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const Font font = TextFont();
    const bool hovered = Hovered();
    Color text = !Enabled() ? palette::Disabled : hovered ? palette::Bright : palette::Dim;
    if (style_ == Style::Main) {
        if (Enabled()) {
            painter.FillRounded(r, 8, hovered ? Rgb(Pressed() ? 0x1c1c1c : 0x242424) : palette::Raised);
            text = palette::Bright;
        }
        painter.Border(r, !Enabled() ? palette::Line : hovered ? palette::Dim : palette::Outline, 1, 8);
    } else if (hovered && Pressed()) {
        text = palette::Text;
    }
    painter.Text(label_, font, std::floor(r.x + (r.w - TextWidth(label_, font)) / 2), Centred(font, r.y, r.h), text);
}

void ChoiceButton::SetChosen(bool chosen) {
    if (chosen == chosen_) return;
    chosen_ = chosen;
    Invalidate();
}

// Measured in the heavier weight, so that choosing one moves nothing.
float ChoiceButton::Width() const {
    return std::ceil(TextWidth(label_, {kBodySize, DWRITE_FONT_WEIGHT_SEMI_BOLD})) + 2 * kChoicePadding;
}

void ChoiceButton::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const Font font{kBodySize, chosen_ ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL};
    Color text = !Enabled() ? palette::Disabled : Hovered() || chosen_ ? palette::Bright : palette::Dim;
    if (chosen_) {
        if (Enabled()) painter.FillRounded(r, 8, palette::Raised);
        painter.Border(r, Enabled() ? palette::Outline : palette::Line, 1, 8);
    }
    painter.Text(label_, font, std::floor(r.x + (r.w - TextWidth(label_, font)) / 2), Centred(font, r.y, r.h), text);
}

void IconButton::SetIcon(Icon icon) {
    if (icon == icon_) return;
    icon_ = icon;
    Invalidate();
}

void IconButton::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const Color fill = !Enabled() ? palette::Disabled : Hovered() ? palette::Bright : color_;
    ID2D1DeviceContext* context = painter.Context();
    D2D1_MATRIX_3X2_F before;
    context->GetTransform(&before);
    context->SetTransform(D2D1::Matrix3x2F::Translation(r.x + (r.w - 16) / 2, r.y + (r.h - 16) / 2) * before);
    context->FillGeometry(Geometry(icon_), painter.Brush(fill));
    context->SetTransform(before);
}

CaptionButton::CaptionButton(Kind kind) : kind_(kind) { cursor = Cursor::Arrow; }

void CaptionButton::SetKind(Kind kind) {
    if (kind == kind_) return;
    kind_ = kind;
    Invalidate();
}

void CaptionButton::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const bool hovered = Hovered();
    const float x = std::floor(r.x + r.w / 2), y = std::floor(r.y + r.h / 2), s = 5;
    auto line = [&](float x1, float y1, float x2, float y2) {
        // Closing gets a soft red halo.
        if (hovered && kind_ == Kind::Close) painter.Line(x1, y1, x2, y2, Rgb(0xff7373, 0.2f), 5);
        painter.Line(x1, y1, x2, y2, hovered ? palette::Bright : palette::Dim);
    };
    auto box = [&](float left, float top, float right, float bottom) {
        line(left, top + 0.5f, right, top + 0.5f);
        line(left, bottom - 0.5f, right, bottom - 0.5f);
        line(left + 0.5f, top, left + 0.5f, bottom);
        line(right - 0.5f, top, right - 0.5f, bottom);
    };
    switch (kind_) {
        case Kind::Minimize: line(x - s, y + 0.5f, x + s, y + 0.5f); break;
        case Kind::Close:
            line(x - s, y - s, x + s, y + s);
            line(x - s, y + s, x + s, y - s);
            break;
        case Kind::Maximize:
        case Kind::Fullscreen: box(x - s, y - s, x + s, y + s); break;
        case Kind::Restore:
            box(x - s, y - s + 2, x + s - 2, y + s);                    // the window in front
            line(x - s + 2, y - s + 0.5f, x + s, y - s + 0.5f);         // what shows of the one behind
            line(x + s - 0.5f, y - s, x + s - 0.5f, y + s - 2);
            line(x - s + 2.5f, y - s, x - s + 2.5f, y - s + 2);
            line(x + s - 2, y + s - 2.5f, x + s, y + s - 2.5f);
            break;
    }
}

// ---- CheckBox and Toggle

CheckBox::CheckBox(std::wstring label) : label_(std::move(label)) {
    onClick = [this] {
        SetChecked(!checked_);
        if (onToggle) onToggle(checked_);
    };
}

void CheckBox::SetChecked(bool checked) {
    if (checked == checked_) return;
    checked_ = checked;
    Invalidate();
}

float CheckBox::Width() const {
    if (compact) return kSmallBoxSize + kSmallLabelGap + std::ceil(TextWidth(label_, {kSmallSize}));
    return kBoxSize + kLabelGap + std::ceil(TextWidth(label_, kName));
}

void CheckBox::PaintLabel(Painter& painter, float indent) {
    const Rect& r = Bounds();
    const Font font = compact ? Font{kSmallSize} : kName;
    const Color resting = checked_ && !compact ? palette::Text : palette::Dim;
    const Color text = !Enabled() ? palette::Disabled : Hovered() ? palette::Bright : resting;
    painter.TextTrimmed(label_, font, r.x + indent, Centred(font, r.y, r.h), r.w - indent, text);
}

void CheckBox::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const float size = compact ? kSmallBoxSize : kBoxSize;
    const Rect box{r.x, std::floor(r.y + (r.h - size) / 2), size, size};
    if (Checked()) {
        const Color fill = !compact ? palette::Fill : Hovered() ? palette::Bright : palette::Dim;
        painter.FillRounded(box, 4, Enabled() ? fill : palette::Disabled);
        const float s = size / kBoxSize;        // the tick is drawn for a 16 x 16 box
        painter.Line(box.x + 4 * s, box.y + 8.5f * s, box.x + 7 * s, box.y + 11.5f * s, palette::Black, 1.6f);
        painter.Line(box.x + 7 * s, box.y + 11.5f * s, box.x + 12 * s, box.y + 4.5f * s, palette::Black, 1.6f);
    } else {
        painter.Border(box, !Enabled() ? palette::Line : Hovered() ? palette::Dim : palette::Disabled, 1, 4);
    }
    PaintLabel(painter, size + (compact ? kSmallLabelGap : kLabelGap));
}

float Toggle::Width() const { return kSwitchWidth + kLabelGap + std::ceil(TextWidth(label_, {kNameSize})); }

void Toggle::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const Rect track{r.x, std::floor(r.y + (r.h - kSwitchHeight) / 2), kSwitchWidth, kSwitchHeight};
    if (Checked()) painter.FillRounded(track, kSwitchHeight / 2, Enabled() ? palette::Fill : palette::Disabled);
    else painter.Border(track, Enabled() ? palette::Disabled : palette::Line, 1, kSwitchHeight / 2);
    const Color knob = Checked() ? palette::Black : Enabled() ? palette::Fill : palette::Disabled;
    painter.Ellipse(track.x + (Checked() ? 30.f : 12.f), track.y + kSwitchHeight / 2, 8, knob);
    PaintLabel(painter, kSwitchWidth + kLabelGap);
}

// ---- Slider

float Slider::Width() const { return track_ + kValueGap + kValueWidth; }

void Slider::SetPercent(int percent) {
    percent = std::clamp(percent, 0, kSliderTop);
    if (percent == percent_) return;
    percent_ = percent;
    Invalidate();
}

void Slider::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const bool on = Enabled();
    const float middle = std::floor(r.y + r.h / 2);
    const float from = r.x + kHandleRadius, to = r.x + track_ - kHandleRadius;
    const float handle = from + (to - from) * percent_ / kSliderTop;
    Track(painter, palette::Track, from, to, middle);
    Track(painter, on ? palette::Fill : palette::Disabled, from, handle, middle);
    painter.Ellipse(handle, middle, kHandleRadius, on ? palette::Bright : palette::Disabled);
    PaintPercent(painter, percent_, r.x + Width(), r.y, r.h, on ? palette::Dim : palette::Disabled);
}

void Slider::SetFromUser(int value) {
    value = std::clamp(value, 0, kSliderTop);
    if (!Enabled() || value == percent_) return;
    SetPercent(value);
    if (onChange) onChange(value / 100.0);
}

void Slider::SetFromPointer(const MouseEvent& event) {
    const double fraction = (event.x - Bounds().x - kHandleRadius) / (track_ - 2 * kHandleRadius);
    SetFromUser((int)std::lround(fraction * kSliderTop / 5) * 5);
}

void Slider::MouseDown(const MouseEvent& event) {
    // A press on the percentage does nothing.
    dragging_ = event.clicks != 2 && event.x < Bounds().x + track_ + kValueGap / 2;
    if (dragging_) SetFromPointer(event);
    else if (event.clicks == 2) SetFromUser(100);
}

void Slider::MouseDrag(const MouseEvent& event) {
    if (dragging_) SetFromPointer(event);
}

// ---- ProgressBar

void ProgressBar::SetValue(double value) {
    value = std::clamp(value, 0.0, 1.0);
    if (value == value_) return;
    value_ = value;
    Invalidate();
}

void ProgressBar::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const float middle = std::floor(r.y + r.h / 2), right = r.Right() - kValueWidth - kValueGap;
    Track(painter, palette::Track, r.x, right, middle);
    Track(painter, palette::Fill, r.x, r.x + (right - r.x) * (float)value_, middle);
    PaintPercent(painter, (int)std::lround(value_ * 100), r.Right(), r.y, r.h, palette::Dim);
}

// ---- Timeline

Timeline::Timeline() {
    cursor = Cursor::Hand;
    focusable = true;
}

void Timeline::Show(double first, double last) {
    if (hasVideo_ && first == first_ && last == last_) return;
    first_ = first;
    last_ = last;
    hasVideo_ = true;
    Invalidate();
}

void Timeline::Clear() {
    hasVideo_ = false;
    first_ = 1;
    last_ = 0;
    Invalidate();
}

float Timeline::XOf(double fraction) const {
    return Bounds().x + 2 * kHandleRadius + (float)fraction * std::max(1.f, Bounds().w - 4 * kHandleRadius);
}

double Timeline::FractionAt(float x) const { return std::clamp((double)(x - XOf(0)) / (XOf(1) - XOf(0)), 0.0, 1.0); }

void Timeline::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const float middle = r.y + r.h / 2;
    Track(painter, palette::Track, r.x, r.Right(), middle);
    if (!hasVideo_) return;
    const float left = XOf(first_) - kHandleRadius, right = XOf(last_) + kHandleRadius;   // the handles' centres
    Track(painter, palette::Fill, left, right, middle);
    painter.Ellipse(left, middle, kHandleRadius, palette::Bright);
    painter.Ellipse(right, middle, kHandleRadius, palette::Bright);
}

void Timeline::MouseDown(const MouseEvent& event) {
    if (onPress) onPress(FractionAt(event.x));
}

void Timeline::MouseDrag(const MouseEvent& event) {
    if (onDrag) onDrag(FractionAt(event.x));
}

// ---- ScrubBar

void ScrubBar::SetValue(double value) {
    value = std::clamp(value, 0.0, 1.0);
    if (value == value_) return;
    value_ = value;
    Invalidate();
}

double ScrubBar::FractionAt(float x) const {
    double travel = std::max(1.f, Bounds().w - 2 * kHandleRadius);
    return std::clamp((x - Bounds().x - kHandleRadius) / travel, 0.0, 1.0);
}

void ScrubBar::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const float middle = r.y + kHeight / 2;
    const float handle = r.x + kHandleRadius + (float)value_ * std::max(1.f, r.w - 2 * kHandleRadius);
    Track(painter, palette::Track, r.x, r.Right(), middle);
    Track(painter, palette::Fill, r.x, handle, middle);
    painter.Ellipse(handle, middle, kHandleRadius, palette::Bright);
}

void ScrubBar::MouseDown(const MouseEvent& event) {
    dragging_ = true;
    if (onScrub) onScrub(FractionAt(event.x), false);
}

void ScrubBar::MouseDrag(const MouseEvent& event) {
    if (dragging_ && onScrub) onScrub(FractionAt(event.x), false);
}

void ScrubBar::MouseUp(const MouseEvent& event) {
    if (!dragging_) return;
    dragging_ = false;
    if (onScrub) onScrub(FractionAt(event.x), true);
}

// ---- ScrollBar

void ScrollBar::Set(float content, float view, float offset) {
    content_ = content;
    view_ = view;
    offset_ = offset;
    Invalidate();
}

Rect ScrollBar::Thumb() const {
    const Rect& r = Bounds();
    if (content_ <= view_) return {};
    float length = std::max(12.f, r.h * view_ / content_);
    float top = r.y + (r.h - length) * offset_ / (content_ - view_);
    return {r.Right() - 6, std::floor(top), 6, std::floor(length)};
}

void ScrollBar::Paint(Painter& painter) {
    painter.FillRounded(Thumb(), 3, Rgb(0xffffff, Hovered() || Pressed() ? 0.35f : 0.14f));
}

void ScrollBar::MouseDown(const MouseEvent& event) {
    Rect thumb = Thumb();
    grab_ = thumb.Contains(event.x, event.y) ? event.y - thumb.y : -1;
}

void ScrollBar::MouseDrag(const MouseEvent& event) {
    Rect thumb = Thumb();
    float room = Bounds().h - thumb.h;
    if (grab_ < 0 || room <= 0 || !onScroll) return;
    float fraction = std::clamp((event.y - grab_ - Bounds().y) / room, 0.f, 1.f);
    onScroll(fraction * (content_ - view_));
}

}  // namespace ui
