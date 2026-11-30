#include "ui/widgets.h"

#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <map>

#include "core/util.h"
#include "ui/night_sky.h"

namespace ui {
namespace {

constexpr float kButtonPadding = 2;
constexpr float kLine = 16;                     // height of a line of body or field text
constexpr float kGlowRadius = 18;
constexpr float kHandleRadius = 7;
constexpr float kTrackHeight = 6;
constexpr int kSliderCells = 30, kSliderTop = 300;

const Font kBody{kBodySize, false, Spacing::Display};
const Font kFrame{kBodySize, false, Spacing::Natural};
const Font kFrameBold{kBodySize, true, Spacing::Natural};
const Font kTitle{kHeadingSize, true, Spacing::Natural};
const Font kHintFont{kSmallSize, false, Spacing::Natural};

Color Faded(Color color, float opacity) {
    color.a *= opacity;
    return color;
}

// Draws text one piece after another, as the ASCII controls are put together.
struct Pen {
    Painter& painter;
    float x, y;
    void Put(const std::wstring& text, const Font& font, const Color& color) {
        if (text.empty()) return;
        painter.Text(text, font, x, y, color);
        x += TextWidth(text, font, painter.Scale());
    }
};

// A stretch of a slider's track, with rounded ends.
void Track(Painter& painter, const Color& color, float from, float to, float middle) {
    painter.FillRounded({from, middle - kTrackHeight / 2, std::max(0.f, to - from), kTrackHeight}, kTrackHeight / 2, color);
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

ComPtr<ID2D1Bitmap1> LoadIconBitmap(ID2D1DeviceContext* context, int resource, int size) {
    HICON icon = nullptr;
    if (FAILED(LoadIconWithScaleDown(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(resource), size, size, &icon))) return nullptr;
    ICONINFO info{};
    GetIconInfo(icon, &info);
    std::vector<uint32_t> pixels((size_t)size * size);
    BITMAPINFO header{};
    header.bmiHeader = {sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB};
    HDC screen = GetDC(nullptr);
    GetDIBits(screen, info.hbmColor, 0, size, pixels.data(), &header, DIB_RGB_COLORS);
    ReleaseDC(nullptr, screen);
    DeleteObject(info.hbmColor);
    DeleteObject(info.hbmMask);
    DestroyIcon(icon);
    for (uint32_t& p : pixels) {        // premultiply
        uint32_t a = p >> 24, r = p >> 16 & 0xff, g = p >> 8 & 0xff, b = p & 0xff;
        p = a << 24 | (r * a / 255) << 16 | (g * a / 255) << 8 | (b * a / 255);
    }
    ComPtr<ID2D1Bitmap1> bitmap;
    auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                              D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    context->CreateBitmap(D2D1::SizeU(size, size), pixels.data(), size * 4, &properties, &bitmap);
    return bitmap;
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

float Label::Width(float scale) const { return TextWidth(text_, font_, scale); }

float Label::Height() const { return std::floor(CellOf(font_).height + 0.5f); }

void Label::Paint(Painter& painter) {
    const Rect& r = Bounds();
    if (spans_.empty())
        painter.TextTrimmed(text_, font_, r.x, r.y, r.w, color_);
    else
        painter.Spans(spans_, font_, r.x, r.y, r.w);
}

// ---- buttons

void Clickable::MouseUp(const MouseEvent& event) {
    if (!Enabled() || !Bounds().Contains(event.x, event.y) || !onClick) return;
    // A copy: the click may remove the button.
    std::function<void()> click = onClick;
    click();
}

TextButton::TextButton(std::wstring label, bool primary)
    : label_(L"[ " + label + L" ]"),
      font_{primary ? kFieldSize : kBodySize, primary, Spacing::Display},
      color_(primary ? palette::Heading : palette::Text) {}

void TextButton::SetLabel(const std::wstring& label) {
    Invalidate();
    label_ = L"[ " + label + L" ]";
    Invalidate();
}

float TextButton::Width(float scale) const { return TextWidth(label_, font_, scale) + 2 * kButtonPadding; }

float TextButton::Height() const { return kLine + 2 * kButtonPadding; }

void TextButton::Paint(Painter& painter) {
    const Rect& r = Bounds();
    Color text = Enabled() ? color_ : palette::Disabled;
    if (Hovered()) {
        painter.FillRounded(r, 2, Faded(color_, Pressed() ? 0.8f : 1.f));
        text = palette::Panel;
    }
    painter.Text(label_, font_, r.x + kButtonPadding, r.y + kButtonPadding, text);
}

CallToActionButton::CallToActionButton(std::wstring label) : label_(std::move(label)) {}

float CallToActionButton::Width(float scale) const {
    return TextWidth(label_, {kHeadingSize, true, Spacing::Display}, scale) + 42;     // padding 20, border 1
}

float CallToActionButton::Height() const { return 35; }

Rect CallToActionButton::PaintBounds() const { return Bounds().Inflated(kGlowRadius); }

void CallToActionButton::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const Font font{kHeadingSize, true, Spacing::Display};
    float textWidth = TextWidth(label_, font, painter.Scale());
    float textX = std::floor(r.x + (r.w - textWidth) / 2), textY = r.y + 8;
    if (!Enabled()) {       // nothing to create yet: only an outline, no glow
        painter.Border(r, palette::Disabled, 1, 4);
        painter.Text(label_, font, textX, textY, palette::Disabled);
        return;
    }
    float opacity = Pressed() && Hovered() ? 0.8f : 1.f;
    float scale = painter.Scale();
    if (!glow_ || glowWidth_ != r.w || glowHeight_ != r.h || glowScale_ != scale) {
        glowWidth_ = r.w;
        glowHeight_ = r.h;
        glowScale_ = scale;
        D2D1_SIZE_U size = D2D1::SizeU((UINT32)std::ceil((r.w + 2 * kGlowRadius) * scale),
                                       (UINT32)std::ceil((r.h + 2 * kGlowRadius) * scale));
        glow_ = RenderBlurred(size, D2D1::Matrix3x2F::Scale(scale, scale), kGlowRadius * scale, false, [&](Painter& p) {
            p.FillRounded({kGlowRadius, kGlowRadius, r.w, r.h}, 4, palette::Heading);
        });
    }
    if (glow_) {
        Rect to{r.x - kGlowRadius, r.y - kGlowRadius, glow_->GetPixelSize().width / scale, glow_->GetPixelSize().height / scale};
        painter.Context()->DrawBitmap(glow_.Get(), to, 0.75f * opacity, D2D1_INTERPOLATION_MODE_LINEAR);
    }
    painter.FillRounded(r, 4, Faded(Hovered() ? Rgb(0xfffbe9) : palette::Heading, opacity));
    painter.Text(label_, font, textX, textY, palette::Panel);
}

void IconButton::SetIcon(Icon icon) {
    if (icon == icon_) return;
    icon_ = icon;
    Invalidate();
}

void IconButton::Paint(Painter& painter) {
    const Rect& r = Bounds();
    Color fill = color_;
    if (Hovered()) {
        painter.FillRounded(r, 2, Faded(color_, Pressed() ? 0.8f : 1.f));
        fill = palette::Panel;
    }
    ID2D1DeviceContext* context = painter.Context();
    D2D1_MATRIX_3X2_F before;
    context->GetTransform(&before);
    context->SetTransform(D2D1::Matrix3x2F::Translation(r.x + 8, r.y + 4) * before);
    context->FillGeometry(Geometry(icon_), painter.Brush(fill));
    context->SetTransform(before);
}

CaptionButton::CaptionButton(std::wstring label, bool close) : label_(std::move(label)), close_(close) {
    cursor = Cursor::Arrow;
}

void CaptionButton::Paint(Painter& painter) {
    const Rect& r = Bounds();
    Color text = palette::Label;
    if (Hovered()) {
        painter.Fill(r, close_ ? Rgb(0xd0404f) : Rgb(0xffffff, 0x26 / 255.f));
        text = close_ ? palette::White : palette::Text;
    }
    float width = TextWidth(label_, kBody, painter.Scale());
    painter.Text(label_, kBody, std::floor(r.x + (r.w - width) / 2), std::floor(r.y + (r.h - kLine) / 2), text);
}

// ---- CheckBox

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

float CheckBox::Width(float scale) const { return TextWidth(L"[x]  " + label_, kBody, scale); }

void CheckBox::Paint(Painter& painter) {
    const Rect& r = Bounds();
    Color mark = !Enabled() ? palette::Disabled : checked_ ? palette::Start : palette::Label;
    Color text = !Enabled() ? palette::Disabled : checked_ ? palette::Text : palette::Label;
    std::wstring box = checked_ ? L"[x] " : L"[ ] ";
    std::wstring all = box + L" " + label_;
    float y = r.y + 1;
    painter.PushClip(r);
    painter.Text(box, kBody, r.x, y, mark);
    painter.Text(L" " + label_, kBody, r.x + TextWidth(box, kBody, painter.Scale()), y, text);
    if (Hovered())
        painter.Fill({r.x, y + std::floor(CellOf(kBody).baseline) + 2, std::min(r.w, TextWidth(all, kBody, painter.Scale())), 1}, text);
    painter.PopClip();
}

// ---- AsciiSlider

float AsciiSlider::Width() { return std::ceil(CellOf(kFrame).width * (kSliderCells + 8)); }

float AsciiSlider::Height() { return std::floor(CellOf(kFrame).height + 0.5f); }

void AsciiSlider::SetPercent(int percent) {
    percent = std::clamp(percent, 0, kSliderTop);
    if (percent == percent_) return;
    percent_ = percent;
    Invalidate();
}

void AsciiSlider::Paint(Painter& painter) {
    const Rect& r = Bounds();
    int position = (int)std::lround(percent_ / (double)kSliderTop * kSliderCells);
    bool on = Enabled();
    auto colour = [on](const Color& c) { return on ? c : palette::Disabled; };
    Pen pen{painter, r.x, r.y};
    pen.Put(L"[", kFrame, colour(palette::Label));
    pen.Put(std::wstring(position, L'='), kFrame, colour(palette::Text));
    pen.Put(L"|", kFrameBold, colour(palette::Accent));
    pen.Put(std::wstring(kSliderCells - position, L'.'), kFrame, colour(palette::Frame));
    pen.Put(L"] ", kFrame, colour(palette::Label));
    pen.Put(core::Format(L"%3d%%", percent_), kFrameBold, colour(palette::Text));
}

void AsciiSlider::SetFromUser(int value) {
    value = std::clamp(value, 0, kSliderTop);
    if (!Enabled() || value == percent_) return;
    SetPercent(value);
    if (onChange) onChange(value / 100.0);
}

void AsciiSlider::SetFromPointer(const MouseEvent& event) {
    float cell = CellOf(kFrame).width;
    double fraction = (event.x - Bounds().x - cell * 1.5) / (cell * kSliderCells);
    SetFromUser((int)std::lround(fraction * kSliderTop / 5) * 5);
}

void AsciiSlider::MouseDown(const MouseEvent& event) {
    dragging_ = event.clicks != 2;
    if (dragging_)
        SetFromPointer(event);
    else
        SetFromUser(100);
}

void AsciiSlider::MouseDrag(const MouseEvent& event) {
    if (dragging_) SetFromPointer(event);
}

// ---- AsciiBar

void AsciiBar::SetValue(double value) {
    value = std::clamp(value, 0.0, 1.0);
    if (value == value_) return;
    value_ = value;
    Invalidate();
}

void AsciiBar::Paint(Painter& painter) {
    const Rect& r = Bounds();
    int cells = std::max(10, (int)(r.w / CellOf(kFrame).width) - 2 - 5);
    int done = (int)std::lround(value_ * cells);
    Pen pen{painter, r.x, r.y};
    pen.Put(L"[", kFrame, palette::Label);
    pen.Put(std::wstring(done, L'#'), kFrame, Enabled() ? palette::Accent : palette::Disabled);
    pen.Put(std::wstring(cells - done, L'.'), kFrame, palette::Frame);
    pen.Put(L"]", kFrame, palette::Label);
    pen.Put(core::Format(L" %3.0f%%", value_ * 100), kFrame, palette::Text);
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
    float middle = r.y + r.h / 2;
    Track(painter, palette::Frame, r.x, r.Right(), middle);
    if (!hasVideo_) return;
    float left = XOf(first_) - kHandleRadius, right = XOf(last_) + kHandleRadius;   // the handles' centres
    Track(painter, palette::Accent, left, right, middle);
    painter.Ellipse(left, middle, kHandleRadius, palette::Start);
    painter.Ellipse(right, middle, kHandleRadius, palette::End);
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
    float middle = r.y + kHeight / 2;
    float handle = r.x + kHandleRadius + (float)value_ * std::max(1.f, r.w - 2 * kHandleRadius);
    Track(painter, palette::Frame, r.x, r.Right(), middle);
    Track(painter, palette::Accent, r.x, handle, middle);
    painter.Ellipse(handle, middle, kHandleRadius, palette::Accent);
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

// ---- AsciiBox

AsciiBox::AsciiBox(std::wstring title, Color titleColor) : title_(std::move(title)), titleColor_(titleColor) { hittable = false; }

void AsciiBox::SetHint(const std::wstring& hint) {
    if (hint == hint_) return;
    hint_ = hint;
    Invalidate();
}

static float TopHeight() { return CellOf(kTitle).height + 2; }
float AsciiBox::TopInset() { return TopHeight() + 2; }
float AsciiBox::SideInset() { return CellOf(kFrame).width * 2; }
float AsciiBox::BottomInset() { return CellOf(kFrame).height * 0.9f; }

void AsciiBox::Paint(Painter& painter) {
    const Rect& r = Bounds();
    const Cell& cell = CellOf(kFrame);
    float scale = painter.Scale();
    // Everything on the top line is centred on the same horizontal line.
    float middle = r.y + TopHeight() / 2;
    float x = r.x;
    auto put = [&](const std::wstring& text, const Font& font, const Color& color) {
        painter.Text(text, font, x, middle - CellOf(font).height / 2, color);
        x += TextWidth(text, font, scale);
    };
    auto dashes = [&](float from, float to) { return std::wstring(std::max(0, (int)((to - from) / cell.width)), L'-'); };

    put(L"+--[ ", kFrame, palette::Frame);
    put(title_, kTitle, titleColor_);
    if (!hint_.empty()) put(L"  " + hint_, kHintFont, palette::Hint);
    put(L" ]", kFrame, palette::Frame);
    put(dashes(x - r.x, r.w - cell.width), kFrame, palette::Frame);
    x = r.Right() - cell.width;
    put(L"+", kFrame, palette::Frame);

    // Sides, one | per text line, down to the bottom line.
    float bottom = r.h - cell.height;
    for (float y = TopHeight(); y < bottom - cell.height * 0.3f; y += cell.height) {
        painter.Text(L"|", kFrame, r.x, r.y + y, palette::Frame);
        painter.Text(L"|", kFrame, r.Right() - cell.width, r.y + y, palette::Frame);
    }
    painter.Text(L"+", kFrame, r.x, r.y + bottom, palette::Frame);
    painter.Text(dashes(cell.width, r.w - cell.width), kFrame, r.x + cell.width, r.y + bottom, palette::Frame);
    painter.Text(L"+", kFrame, r.Right() - cell.width, r.y + bottom, palette::Frame);
}

// ---- Image

Image::Image(int iconResource) : resource_(iconResource) { hittable = false; }

void Image::Paint(Painter& painter) {
    if (!bitmap_) bitmap_ = LoadIconBitmap(painter.Context(), resource_, (int)std::lround(Bounds().w * painter.Scale()) * 2);
    if (bitmap_)
        painter.Context()->DrawBitmap(bitmap_.Get(), Bounds(), 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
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
    return {r.x + 2, std::floor(top), r.w - 4, std::floor(length)};
}

void ScrollBar::Paint(Painter& painter) {
    painter.FillRounded(Bounds(), 3, Rgb(0x000000, 0x33 / 255.f));
    painter.FillRounded(Thumb(), 3, palette::Frame);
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
