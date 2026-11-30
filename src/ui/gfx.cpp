#include "ui/gfx.h"

#include <algorithm>
#include <map>
#include <tuple>

namespace ui {
namespace {

IDWriteTextFormat* Format(float size, bool bold) {
    static std::map<std::pair<float, bool>, ComPtr<IDWriteTextFormat>> formats;
    ComPtr<IDWriteTextFormat>& format = formats[{size, bold}];
    if (!format) {
        Graphics().write->CreateTextFormat(FontFamily(), nullptr, bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                           DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &format);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    return format.Get();
}

ComPtr<IDWriteTextLayout> MakeLayout(const std::wstring& text, const Font& font, float pixelsPerDip, float width) {
    ComPtr<IDWriteTextLayout> layout;
    IDWriteFactory* write = Graphics().write.Get();
    if (font.spacing == Spacing::Display) {
        write->CreateGdiCompatibleTextLayout(text.c_str(), (UINT32)text.size(), Format(font.size, font.bold), width, 1000,
                                             pixelsPerDip, nullptr, FALSE, &layout);
    } else {
        write->CreateTextLayout(text.c_str(), (UINT32)text.size(), Format(font.size, font.bold), width, 1000, &layout);
    }
    return layout;
}

void Trim(IDWriteTextLayout* layout) {
    ComPtr<IDWriteInlineObject> ellipsis;
    DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    ComPtr<IDWriteTextFormat> format;
    layout->QueryInterface(IID_PPV_ARGS(&format));
    Graphics().write->CreateEllipsisTrimmingSign(format.Get(), &ellipsis);
    layout->SetTrimming(&trimming, ellipsis.Get());
}

}  // namespace

Gfx& Graphics() {
    static Gfx gfx = [] {
        Gfx g;
        const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION,
                                     &g.d3d, nullptr, nullptr)))
            D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION,
                              &g.d3d, nullptr, nullptr);
        g.d3d.As(&g.dxgi);
        ComPtr<IDXGIAdapter> adapter;
        g.dxgi->GetAdapter(&adapter);
        adapter->GetParent(IID_PPV_ARGS(&g.factory));
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, g.d2d.GetAddressOf());
        g.d2d->CreateDevice(g.dxgi.Get(), &g.device);
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(g.write.GetAddressOf()));
        DCompositionCreateDevice(g.dxgi.Get(), IID_PPV_ARGS(&g.composition));
        return g;
    }();
    return gfx;
}

const wchar_t* FontFamily() {
    static const wchar_t* family = [] {
        const wchar_t* const families[] = {L"Cascadia Mono", L"Consolas", L"Courier New"};
        ComPtr<IDWriteFontCollection> fonts;
        Graphics().write->GetSystemFontCollection(&fonts);
        for (const wchar_t* name : families) {
            UINT32 index = 0;
            BOOL exists = FALSE;
            if (fonts && SUCCEEDED(fonts->FindFamilyName(name, &index, &exists)) && exists) return name;
        }
        return families[2];
    }();
    return family;
}

const Cell& CellOf(const Font& font) {
    static std::map<std::tuple<float, bool, Spacing>, Cell> cells;
    auto key = std::make_tuple(font.size, font.bold, font.spacing);
    auto found = cells.find(key);
    if (found != cells.end()) return found->second;
    ComPtr<IDWriteTextLayout> layout = MakeLayout(L"M", font, 1, 1000);
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    DWRITE_LINE_METRICS line{};
    UINT32 lines = 0;
    layout->GetLineMetrics(&line, 1, &lines);
    return cells.emplace(key, Cell{metrics.widthIncludingTrailingWhitespace, line.height, line.baseline}).first->second;
}

IDWriteTextLayout* Layout(const std::wstring& text, const Font& font, float pixelsPerDip) {
    using Key = std::tuple<std::wstring, float, bool, Spacing, float>;
    static std::map<Key, ComPtr<IDWriteTextLayout>> cache;
    if (cache.size() > 1500) cache.clear();     // changing numbers add up; start over now and then
    ComPtr<IDWriteTextLayout>& layout = cache[Key{text, font.size, font.bold, font.spacing, pixelsPerDip}];
    if (!layout) layout = MakeLayout(text, font, pixelsPerDip, 100000);
    return layout.Get();
}

float TextWidth(const std::wstring& text, const Font& font, float pixelsPerDip) {
    DWRITE_TEXT_METRICS metrics{};
    Layout(text, font, pixelsPerDip)->GetMetrics(&metrics);
    return metrics.widthIncludingTrailingWhitespace;
}

Painter::Painter(ID2D1DeviceContext* context, float scale) : context_(context), scale_(scale) {
    context_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), &brush_);
}

ID2D1SolidColorBrush* Painter::Brush(const Color& color) {
    brush_->SetColor(color);
    return brush_.Get();
}

void Painter::Fill(const Rect& rect, const Color& color) { context_->FillRectangle(rect, Brush(color)); }

void Painter::FillRounded(const Rect& rect, float radius, const Color& color) {
    context_->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), Brush(color));
}

void Painter::Border(const Rect& rect, const Color& color, float thickness, float radius) {
    Rect inner = rect.Inflated(-thickness / 2);
    if (radius > 0)
        context_->DrawRoundedRectangle(D2D1::RoundedRect(inner, radius, radius), Brush(color), thickness);
    else
        context_->DrawRectangle(inner, Brush(color), thickness);
}

void Painter::Ellipse(float x, float y, float radius, const Color& color) {
    context_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius, radius), Brush(color));
}

void Painter::Text(const std::wstring& text, const Font& font, float x, float top, const Color& color) {
    if (text.empty()) return;
    context_->DrawTextLayout(D2D1::Point2F(x, top), Layout(text, font, scale_), Brush(color));
}

void Painter::TextTrimmed(const std::wstring& text, const Font& font, float x, float top, float width, const Color& color) {
    if (text.empty() || width <= 0) return;
    if (TextWidth(text, font, scale_) <= width) {
        Text(text, font, x, top, color);
        return;
    }
    ComPtr<IDWriteTextLayout> layout = MakeLayout(text, font, scale_, width);
    Trim(layout.Get());
    context_->DrawTextLayout(D2D1::Point2F(x, top), layout.Get(), Brush(color));
}

void Painter::Spans(const std::vector<Span>& spans, const Font& font, float x, float top, float width) {
    std::wstring all;
    for (const Span& span : spans) all += span.text;
    if (all.empty() || width <= 0) return;
    ComPtr<IDWriteTextLayout> layout = MakeLayout(all, font, scale_, width);
    std::vector<ComPtr<ID2D1SolidColorBrush>> brushes;
    UINT32 start = 0;
    for (const Span& span : spans) {
        DWRITE_TEXT_RANGE range{start, (UINT32)span.text.size()};
        brushes.emplace_back();
        context_->CreateSolidColorBrush(span.color, &brushes.back());
        layout->SetDrawingEffect(brushes.back().Get(), range);
        if (span.bold) layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
        start += range.length;
    }
    Trim(layout.Get());
    context_->DrawTextLayout(D2D1::Point2F(x, top), layout.Get(), Brush(palette::Text));
}

void Painter::Hole(const Rect& rect) {
    context_->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_ALIASED);
    context_->Clear(D2D1::ColorF(0, 0));
    context_->PopAxisAlignedClip();
}

void Painter::PushClip(const Rect& rect) { context_->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_ALIASED); }

void Painter::PopClip() { context_->PopAxisAlignedClip(); }

}  // namespace ui
