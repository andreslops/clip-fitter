#include "ui/gfx.h"

#include <algorithm>
#include <map>
#include <tuple>

namespace ui {
namespace {

ComPtr<IDWriteTextLayout> MakeLayout(const std::wstring& text, const Font& font, float width) {
    ComPtr<IDWriteTextLayout> layout;
    Graphics().write->CreateTextLayout(text.c_str(), (UINT32)text.size(), Format(font), width, 1000, &layout);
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

IDWriteTextFormat* Format(const Font& font) {
    static std::map<std::pair<float, DWRITE_FONT_WEIGHT>, ComPtr<IDWriteTextFormat>> formats;
    ComPtr<IDWriteTextFormat>& format = formats[{font.size, font.weight}];
    if (!format) {
        Graphics().write->CreateTextFormat(L"Segoe UI", nullptr, font.weight, DWRITE_FONT_STYLE_NORMAL,
                                           DWRITE_FONT_STRETCH_NORMAL, font.size, L"en-us", &format);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    return format.Get();
}

float LineHeight(const Font& font) {
    DWRITE_TEXT_METRICS metrics{};
    Layout(L"M", font)->GetMetrics(&metrics);
    return metrics.height;
}

IDWriteTextLayout* Layout(const std::wstring& text, const Font& font) {
    using Key = std::tuple<std::wstring, float, DWRITE_FONT_WEIGHT>;
    static std::map<Key, ComPtr<IDWriteTextLayout>> cache;
    if (cache.size() > 1500) cache.clear();     // changing numbers add up; start over now and then
    ComPtr<IDWriteTextLayout>& layout = cache[Key{text, font.size, font.weight}];
    if (!layout) layout = MakeLayout(text, font, 100000);
    return layout.Get();
}

float TextWidth(const std::wstring& text, const Font& font) {
    DWRITE_TEXT_METRICS metrics{};
    Layout(text, font)->GetMetrics(&metrics);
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

void Painter::Line(float x1, float y1, float x2, float y2, const Color& color, float thickness) {
    context_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), Brush(color), thickness);
}

void Painter::Ellipse(float x, float y, float radius, const Color& color) {
    context_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius, radius), Brush(color));
}

void Painter::Text(const std::wstring& text, const Font& font, float x, float top, const Color& color) {
    if (text.empty()) return;
    context_->DrawTextLayout(D2D1::Point2F(x, top), Layout(text, font), Brush(color));
}

void Painter::TextTrimmed(const std::wstring& text, const Font& font, float x, float top, float width, const Color& color) {
    if (text.empty() || width <= 0) return;
    if (TextWidth(text, font) <= width) {
        Text(text, font, x, top, color);
        return;
    }
    ComPtr<IDWriteTextLayout> layout = MakeLayout(text, font, width);
    Trim(layout.Get());
    context_->DrawTextLayout(D2D1::Point2F(x, top), layout.Get(), Brush(color));
}

void Painter::Spans(const std::vector<Span>& spans, const Font& font, float x, float top, float width) {
    std::wstring all;
    for (const Span& span : spans) all += span.text;
    if (all.empty() || width <= 0) return;
    ComPtr<IDWriteTextLayout> layout = MakeLayout(all, font, width);
    std::vector<ComPtr<ID2D1SolidColorBrush>> brushes;
    UINT32 start = 0;
    for (const Span& span : spans) {
        DWRITE_TEXT_RANGE range{start, (UINT32)span.text.size()};
        brushes.emplace_back();
        context_->CreateSolidColorBrush(span.color, &brushes.back());
        layout->SetDrawingEffect(brushes.back().Get(), range);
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
