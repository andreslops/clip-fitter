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

// The drawing devices the windows share, text, and the colours: flat black and neutral greys.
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
constexpr Color Bright = Rgb(0xffffff);       // hovered, warnings and results
constexpr Color Title = Rgb(0xebebeb);        // the app's name
constexpr Color Text = Rgb(0xdbdbdb);         // values and main text
constexpr Color Dim = Rgb(0x8f8f8f);          // names, headings, plain buttons
constexpr Color Faint = Rgb(0x7a7a7a);        // side notes
constexpr Color Disabled = Rgb(0x4a4a4a);
// Lines and surfaces.
constexpr Color Line = Rgb(0x262626);         // under text boxes
constexpr Color Track = Rgb(0x292929);        // the empty part of sliders and bars
constexpr Color Fill = Rgb(0xe6e6e6);         // the filled part, ticked boxes, switches
constexpr Color Raised = Rgb(0x161616);       // the main button
constexpr Color Outline = Rgb(0x6e6e6e);      // the main button's edge
constexpr Color Picture = Rgb(0x0b0b0c);      // behind the previews
constexpr Color Edge = Rgb(0x1f1f1f);         // the window's frame
constexpr Color Black = Rgb(0x000000);
}  // namespace palette

// Font sizes in device-independent pixels.
constexpr float kSmallSize = 12;
constexpr float kBodySize = 13;
constexpr float kNameSize = 14;
constexpr float kHeadingSize = 18;
constexpr float kTitleSize = 28;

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

struct Font {
    float size = kBodySize;
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
};

// Segoe UI at this size and weight, on one line.
IDWriteTextFormat* Format(const Font& font);
// The height of one line of it.
float LineHeight(const Font& font);

// A piece of text ready to draw. Layouts are cached, so asking again costs nothing.
IDWriteTextLayout* Layout(const std::wstring& text, const Font& font);
float TextWidth(const std::wstring& text, const Font& font);

// A run of text with its own colour, for lines that mix them.
struct Span {
    std::wstring text;
    Color color;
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
    void Line(float x1, float y1, float x2, float y2, const Color& color, float thickness = 1);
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
