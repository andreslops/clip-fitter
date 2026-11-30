#pragma once
#include <windows.h>

#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#include <string>
#include <vector>

// The drawing devices the windows share, text, and the colours of the night-sky ASCII look.
//
// The interface is drawn with Direct3D's software rasterizer (WARP), which takes a few
// milliseconds to start where the graphics card's driver takes a fifth of a second. Video is
// drawn by the graphics card (see media/gpu.h); Windows composes the two.
namespace ui {

using Microsoft::WRL::ComPtr;

// ---- colours

struct Color {
    float r = 0, g = 0, b = 0, a = 1;
    constexpr operator D2D1_COLOR_F() const { return {r, g, b, a}; }
};

// 0xRRGGBB, with an opacity.
constexpr Color Rgb(unsigned hex, float alpha = 1) {
    return {(hex >> 16 & 0xff) / 255.f, (hex >> 8 & 0xff) / 255.f, (hex & 0xff) / 255.f, alpha};
}

namespace palette {
// Text, from most to least important.
constexpr Color Heading = Rgb(0xf4e7b4);      // panel titles: moonlight
constexpr Color Text = Rgb(0xe8edff);         // values and main text
constexpr Color Label = Rgb(0xaab7f0);        // names of fields
constexpr Color Hint = Rgb(0x8391cf);         // explanations after titles
constexpr Color Disabled = Rgb(0x4b578f);
// Meaning.
constexpr Color Start = Rgb(0x7ee8b0);
constexpr Color End = Rgb(0xff93a3);
constexpr Color Warn = Rgb(0xffcc66);
constexpr Color Accent = Rgb(0xe8dcae);
// Surfaces.
constexpr Color Frame = Rgb(0x5466b8);        // + - | panel frames
constexpr Color Field = Rgb(0x141c4c);        // text boxes
constexpr Color FieldBorder = Rgb(0x3f4c8c);
constexpr Color Panel = Rgb(0x0b1131);        // solid panel colour
constexpr Color TitleBar = Rgb(0x070b24);
constexpr Color Black = Rgb(0x000000);
constexpr Color White = Rgb(0xffffff);
}  // namespace palette

// Font sizes in device-independent pixels.
constexpr float kSmallSize = 12;
constexpr float kBodySize = 13.5f;
constexpr float kFieldSize = 14.5f;
constexpr float kHeadingSize = 16;

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    float Right() const { return x + w; }
    float Bottom() const { return y + h; }
    bool Contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
    bool Empty() const { return w <= 0 || h <= 0; }
    Rect Inflated(float by) const { return {x - by, y - by, w + 2 * by, h + 2 * by}; }
    operator D2D1_RECT_F() const { return {x, y, x + w, y + h}; }
};

// ---- shared devices

struct Gfx {
    ComPtr<ID3D11Device> d3d;               // WARP (or the graphics card, if WARP is missing)
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIFactory2> factory;
    ComPtr<ID2D1Factory1> d2d;
    ComPtr<ID2D1Device> device;
    ComPtr<IDWriteFactory> write;
    ComPtr<IDCompositionDevice> composition;
};

// Creates them on first use; they live as long as the process.
Gfx& Graphics();

// ---- text

enum class Spacing {
    Display,    // glyphs land on whole pixels, for running text (crisp at small sizes)
    Natural,    // the font's own widths, for the characters that draw frames and bars
};

struct Font {
    float size = kBodySize;
    bool bold = false;
    Spacing spacing = Spacing::Display;
};

// The size of one character of the mono font.
struct Cell {
    float width, height, baseline;
};
const Cell& CellOf(const Font& font);

// The app's font: the first installed of Cascadia Mono, Consolas and Courier New.
const wchar_t* FontFamily();

// A piece of text ready to draw. Layouts are cached, so asking again costs nothing.
IDWriteTextLayout* Layout(const std::wstring& text, const Font& font, float pixelsPerDip);
float TextWidth(const std::wstring& text, const Font& font, float pixelsPerDip);

// A run of text with its own colour and weight, for lines that mix them.
struct Span {
    std::wstring text;
    Color color;
    bool bold = false;
};

// ---- drawing

// A drawing context plus the few things every drawing call needs.
class Painter {
public:
    Painter(ID2D1DeviceContext* context, float scale);

    ID2D1DeviceContext* Context() const { return context_; }
    float Scale() const { return scale_; }           // device pixels per DIP

    void Fill(const Rect& rect, const Color& color);
    void FillRounded(const Rect& rect, float radius, const Color& color);
    // A line just inside the rectangle.
    void Border(const Rect& rect, const Color& color, float thickness = 1, float radius = 0);
    void Ellipse(float x, float y, float radius, const Color& color);
    // `top` is the top of the line of text.
    void Text(const std::wstring& text, const Font& font, float x, float top, const Color& color);
    // Text cut off with "..." if wider than `width`.
    void TextTrimmed(const std::wstring& text, const Font& font, float x, float top, float width, const Color& color);
    void Spans(const std::vector<Span>& spans, const Font& font, float x, float top, float width);
    // Makes a see-through hole, so that a video behind the window's picture shows.
    void Hole(const Rect& rect);
    void PushClip(const Rect& rect);
    void PopClip();
    ID2D1SolidColorBrush* Brush(const Color& color);

private:
    ID2D1DeviceContext* context_;
    float scale_;
    ComPtr<ID2D1SolidColorBrush> brush_;
};

}  // namespace ui
