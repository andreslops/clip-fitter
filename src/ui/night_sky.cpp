#include "ui/night_sky.h"

#include <xmmintrin.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>

namespace ui {
namespace {

constexpr float kTile = 17;             // size of one moon or cloud tile
constexpr float kGridStep = 22;
constexpr float kGlassRadius = 6;
constexpr int kBlurShrink = 4;          // a blur this wide looks the same done on a smaller copy

const char* const kMoon[] = {
    "    ###    ", "  ###      ", " ###       ", " ###       ", "####       ", "####       ", "#####      ",
    "######     ", " ########  ", " ##########", "  #########", "   ####### ", "     ###   ", nullptr};
const char* const kBigCloud[] = {"         ####  ", "     ##########", "  #############", "###############", "  ############ ", nullptr};
const char* const kSmallCloud[] = {"    ####     ", " ##########  ", "#############", " ##########  ", nullptr};

// The generator behind .NET's seeded Random, so the sky is the one the app has always had.
class SeededRandom {
public:
    explicit SeededRandom(int seed) {
        int mj = 161803398 - std::abs(seed);
        seeds_[55] = mj;
        int mk = 1, ii = 0;
        for (int i = 1; i < 55; ++i) {
            if ((ii += 21) >= 55) ii -= 55;
            seeds_[ii] = mk;
            mk = Wrap(mj, mk);
            if (mk < 0) mk += INT_MAX;
            mj = seeds_[ii];
        }
        for (int k = 1; k < 5; ++k) {
            for (int i = 1; i < 56; ++i) {
                int n = i + 30;
                if (n >= 55) n -= 55;
                seeds_[i] = Wrap(seeds_[i], seeds_[1 + n]);
                if (seeds_[i] < 0) seeds_[i] += INT_MAX;
            }
        }
    }

    double NextDouble() { return Sample() * (1.0 / INT_MAX); }
    int Next(int maximum) { return (int)(Sample() * (1.0 / INT_MAX) * maximum); }

private:
    static int Wrap(int a, int b) { return (int)((uint32_t)a - (uint32_t)b); }
    int Sample() {
        if (++next_ >= 56) next_ = 1;
        if (++nextOther_ >= 56) nextOther_ = 1;
        int value = Wrap(seeds_[next_], seeds_[nextOther_]);
        if (value == INT_MAX) --value;
        if (value < 0) value += INT_MAX;
        seeds_[next_] = value;
        return value;
    }
    int seeds_[56]{};
    int next_ = 0, nextOther_ = 21;
};

Color Blend(const Color& a, const Color& b, double amount) {
    auto channel = [amount](float from, float to) {
        int f = (int)std::lround(from * 255), t = (int)std::lround(to * 255);
        return (float)(int)(f + (t - f) * amount) / 255.f;
    };
    return {channel(a.r, b.r), channel(a.g, b.g), channel(a.b, b.b), 1};
}

// Draws a shape as a grid of small square tiles with a letter on each.
void Tiles(Painter& painter, const char* const* shape, float left, float top, const Color (&fills)[3], const Color& ink,
           const char* letters, SeededRandom& random, bool lettering) {
    const Font font{kTile * 0.7f, true, Spacing::Natural};
    const int letterCount = (int)strlen(letters);
    for (int row = 0; shape[row]; ++row) {
        for (int column = 0; shape[row][column]; ++column) {
            if (shape[row][column] != '#') continue;
            float x = left + column * kTile, y = top + row * kTile;
            painter.Fill({x, y, kTile - 2, kTile - 2}, fills[random.Next(3)]);
            wchar_t picked = letters[random.Next(letterCount)];     // drawn or not, for the same sky
            if (!lettering) continue;
            std::wstring letter(1, picked);
            float width = TextWidth(letter, font, painter.Scale());
            painter.Text(letter, font, x + (kTile - 2 - width) / 2, y + (kTile - 2 - CellOf(font).height) / 2, ink);
        }
    }
}

// `lettering`: whether to draw the letters on the tiles and the + stars.
void DrawSky(Painter& painter, const SkyLayout& layout, bool lettering) {
    const float width = layout.width, height = layout.height, margin = layout.margin;
    ID2D1DeviceContext* context = painter.Context();
    SeededRandom random(7);         // the same sky every time

    // Gradient, darker for longer at the top.
    const Color top = Rgb(0x0f1438), bottom = Rgb(0x223070);
    D2D1_GRADIENT_STOP stops[9];
    for (int i = 0; i <= 8; ++i) {
        float t = i / 8.f;
        stops[i] = {t, Blend(top, bottom, std::pow(i / 8.0, 1.5))};
    }
    ComPtr<ID2D1GradientStopCollection> collection;
    ComPtr<ID2D1LinearGradientBrush> gradient;
    context->CreateGradientStopCollection(stops, 9, &collection);
    context->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, 0}, {0, height}), collection.Get(), &gradient);
    context->FillRectangle(D2D1::RectF(0, 0, width, height), gradient.Get());

    ID2D1SolidColorBrush* grid = painter.Brush(Rgb(0x1d2763));
    for (float x = 0.5f; x < width; x += kGridStep) context->DrawLine({x, 0}, {x, height}, grid, 1);
    for (float y = 0.5f; y < height; y += kGridStep) context->DrawLine({0, y}, {width, y}, grid, 1);

    // Stars: mostly dots, a few + signs.
    const Color stars[3] = {Rgb(0xdbe3ff), Rgb(0x8e9ede), Rgb(0x5f6fb8)};
    const Font plus{12, false, Spacing::Natural};
    int count = (int)(width * height / 9000);
    for (int i = 0; i < count; ++i) {
        double x = random.NextDouble() * width;
        double y = random.NextDouble() * height;
        double kind = random.NextDouble();
        if (kind < 0.07) {
            if (lettering)
                painter.Text(L"+", plus, (float)x - TextWidth(L"+", plus, painter.Scale()) / 2,
                             (float)y - CellOf(plus).height / 2, Rgb(0x8e9ede));
        } else {
            float dot = kind < 0.5 ? 2.f : 1.f;
            int colour = random.Next(3);
            painter.Fill({(float)x, (float)y, dot, dot}, stars[colour]);
        }
    }

    const Color blues[3] = {Rgb(0x2b3b88), Rgb(0x31449a), Rgb(0x3a4ea6)};
    const Color creams[3] = {Rgb(0x8d886f), Rgb(0xaaa285), Rgb(0xd6cca4)};
    auto cloud = [&](const char* const* shape, float x, float y) {
        Tiles(painter, shape, x, y, blues, Rgb(0xbcc9ff), "tSSSX%", random, lettering);
    };
    Tiles(painter, kMoon, width - margin * 0.5f - 5.5f * kTile, 14, creams, Rgb(0x2c2a3c), ":t%%", random, lettering);
    cloud(kBigCloud, -5 * kTile, 22);
    cloud(kSmallCloud, width * 0.52f, layout.header * 0.18f);
    cloud(kBigCloud, width - margin + kTile, 14 + 15 * kTile);
    cloud(kSmallCloud, -6 * kTile, height * 0.47f);
    cloud(kSmallCloud, width - 7 * kTile, height * 0.66f);
    cloud(kBigCloud, -7 * kTile, height - 9 * kTile);
    cloud(kSmallCloud, width - margin + 2 * kTile, height - 6 * kTile);
}

// Gaussian blur of premultiplied BGRA pixels: one pass across, then one down.
std::vector<uint32_t> Blur(const uint8_t* source, int pitch, int width, int height, float radius, bool repeatEdges) {
    int reach = std::max(1, (int)std::ceil(radius));
    float sigma = radius / 3;
    std::vector<float> weights(reach * 2 + 1);
    float total = 0;
    for (int i = -reach; i <= reach; ++i) total += weights[i + reach] = std::exp(-(float)(i * i) / (2 * sigma * sigma));
    for (float& weight : weights) weight /= total;

    std::vector<__m128> pixels((size_t)width * height), across((size_t)width * height);
    for (int y = 0; y < height; ++y) {
        const uint8_t* row = source + (size_t)y * pitch;
        for (int x = 0; x < width; ++x)
            pixels[(size_t)y * width + x] = _mm_setr_ps(row[x * 4], row[x * 4 + 1], row[x * 4 + 2], row[x * 4 + 3]);
    }
    // One line of `length` pixels, `step` apart.
    auto line = [&](const __m128* from, __m128* to, int length, int step) {
        for (int i = 0; i < length; ++i) {
            __m128 sum = _mm_setzero_ps();
            for (int k = -reach; k <= reach; ++k) {
                int j = i + k;
                if (!repeatEdges && (j < 0 || j >= length)) continue;
                j = std::clamp(j, 0, length - 1);
                sum = _mm_add_ps(sum, _mm_mul_ps(_mm_set1_ps(weights[k + reach]), from[(size_t)j * step]));
            }
            to[(size_t)i * step] = sum;
        }
    };
    for (int y = 0; y < height; ++y) line(&pixels[(size_t)y * width], &across[(size_t)y * width], width, 1);
    for (int x = 0; x < width; ++x) line(&across[x], &pixels[x], height, width);

    std::vector<uint32_t> result((size_t)width * height);
    const __m128 half = _mm_set1_ps(0.5f);
    for (size_t i = 0; i < result.size(); ++i) {
        alignas(16) float channel[4];
        _mm_store_ps(channel, _mm_add_ps(pixels[i], half));
        result[i] = (uint32_t)channel[0] | (uint32_t)channel[1] << 8 | (uint32_t)channel[2] << 16 | (uint32_t)channel[3] << 24;
    }
    return result;
}

ID2D1DeviceContext* Offscreen() {
    static ComPtr<ID2D1DeviceContext> context;
    if (!context) {
        Graphics().device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context);
        context->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    return context.Get();
}

ComPtr<ID2D1Bitmap1> MakeBitmap(D2D1_SIZE_U size, D2D1_BITMAP_OPTIONS options, const void* data = nullptr, UINT32 pitch = 0) {
    ComPtr<ID2D1Bitmap1> bitmap;
    auto properties = D2D1::BitmapProperties1(options,
                                              D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    Offscreen()->CreateBitmap(size, data, pitch, &properties, &bitmap);
    return bitmap;
}

// Draws into `target`, in coordinates mapped to its pixels by `transform`.
bool DrawInto(ID2D1Bitmap1* target, const D2D1_MATRIX_3X2_F& transform, const std::function<void(Painter&)>& draw) {
    ID2D1DeviceContext* context = Offscreen();
    context->SetTarget(target);
    context->BeginDraw();
    context->SetTransform(transform);
    {
        Painter painter(context, transform._11);
        draw(painter);
    }
    context->SetTransform(D2D1::Matrix3x2F::Identity());
    HRESULT result = context->EndDraw();
    context->SetTarget(nullptr);
    return SUCCEEDED(result);
}

}  // namespace

ComPtr<ID2D1Bitmap1> RenderBlurred(D2D1_SIZE_U pixels, const D2D1_MATRIX_3X2_F& transform, float radius, bool repeatEdges,
                                   const std::function<void(Painter&)>& draw) {
    ComPtr<ID2D1Bitmap1> target = MakeBitmap(pixels, D2D1_BITMAP_OPTIONS_TARGET);
    ComPtr<ID2D1Bitmap1> staging = MakeBitmap(pixels, D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW);
    if (!target || !staging || !DrawInto(target.Get(), transform, [&](Painter& painter) {
            painter.Context()->Clear(D2D1::ColorF(0, 0));
            draw(painter);
        }))
        return nullptr;
    staging->CopyFromBitmap(nullptr, target.Get(), nullptr);
    D2D1_MAPPED_RECT mapped{};
    if (FAILED(staging->Map(D2D1_MAP_OPTIONS_READ, &mapped))) return nullptr;
    std::vector<uint32_t> blurred = Blur(mapped.bits, mapped.pitch, pixels.width, pixels.height, radius, repeatEdges);
    staging->Unmap();
    return MakeBitmap(pixels, D2D1_BITMAP_OPTIONS_NONE, blurred.data(), pixels.width * 4);
}

ComPtr<ID2D1Bitmap1> PaintSky(const SkyLayout& layout) {
    const float scale = layout.scale;
    D2D1_SIZE_U size = D2D1::SizeU((UINT32)std::ceil(layout.width * scale), (UINT32)std::ceil(layout.height * scale));
    D2D1_SIZE_U quarter = D2D1::SizeU(std::max(1u, (UINT32)std::ceil(layout.width * scale / kBlurShrink)),
                                    std::max(1u, (UINT32)std::ceil(layout.height * scale / kBlurShrink)));
    // Stretched to fill the quarter bitmap exactly, so that no edge pixel is left half empty.
    D2D1_MATRIX_3X2_F shrink = D2D1::Matrix3x2F::Scale(quarter.width / layout.width, quarter.height / layout.height);

    // The glass shows a blurred copy of the sky. The blur wipes out the letters on the tiles,
    // so that copy goes without.
    ComPtr<ID2D1Bitmap1> blurred = RenderBlurred(quarter, shrink, 26 * scale / kBlurShrink, true,
                                                 [&](Painter& painter) { DrawSky(painter, layout, false); });
    ComPtr<ID2D1Bitmap1> shadow = RenderBlurred(quarter, shrink, 34 * scale / kBlurShrink, false, [&](Painter& painter) {
        for (const Rect& panel : layout.panels) {
            Rect around = panel.Inflated(8);
            around.y += 6;
            painter.FillRounded(around, 14, palette::Black);
        }
    });

    // The app's name over the sky, with a soft dark shadow around the letters.
    const Font title{40, true, Spacing::Display};
    const D2D1_MATRIX_3X2_F full = D2D1::Matrix3x2F::Scale(scale, scale);
    const Rect around = layout.title.Inflated(10);
    D2D1_SIZE_U titleSize = D2D1::SizeU((UINT32)std::ceil(around.w * scale), (UINT32)std::ceil(around.h * scale));
    ComPtr<ID2D1Bitmap1> titleShadow =
        RenderBlurred(titleSize, D2D1::Matrix3x2F::Translation(-around.x, -around.y) * full, 8 * scale, false,
                      [&](Painter& painter) { painter.Text(L"CLIP FITTER", title, layout.title.x, layout.title.y, palette::Black); });

    ComPtr<ID2D1Bitmap1> picture = MakeBitmap(size, D2D1_BITMAP_OPTIONS_TARGET);
    if (!picture || !blurred || !shadow || !titleShadow) return nullptr;
    DrawInto(picture.Get(), full, [&](Painter& painter) {
        ID2D1DeviceContext* context = painter.Context();
        const Rect everything{0, 0, layout.width, layout.height};
        DrawSky(painter, layout, true);
        context->DrawBitmap(shadow.Get(), everything, 0.6f, D2D1_INTERPOLATION_MODE_LINEAR);

        // The blurred sky, a little oversized, which is how the glass has always looked.
        ComPtr<ID2D1BitmapBrush1> glass;
        context->CreateBitmapBrush(blurred.Get(), &glass);
        glass->SetInterpolationMode1(D2D1_INTERPOLATION_MODE_LINEAR);
        glass->SetExtendModeX(D2D1_EXTEND_MODE_CLAMP);
        glass->SetExtendModeY(D2D1_EXTEND_MODE_CLAMP);
        glass->SetTransform(D2D1::Matrix3x2F::Scale((layout.width + 80) / quarter.width, (layout.height + 80) / quarter.height) *
                            D2D1::Matrix3x2F::Translation(-40, -40));

        D2D1_GRADIENT_STOP stops[2] = {{0, D2D1::ColorF(1, 1, 1, 0x1c / 255.f)}, {1, D2D1::ColorF(1, 1, 1, 0)}};
        ComPtr<ID2D1GradientStopCollection> collection;
        context->CreateGradientStopCollection(stops, 2, &collection);
        for (const Rect& panel : layout.panels) {
            D2D1_ROUNDED_RECT shape = D2D1::RoundedRect(panel, kGlassRadius, kGlassRadius);
            context->FillRoundedRectangle(shape, glass.Get());
            context->FillRoundedRectangle(shape, painter.Brush(Rgb(0x0a1030, 0xb8 / 255.f)));
            ComPtr<ID2D1LinearGradientBrush> sheen;
            context->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties({0, panel.y}, {0, panel.y + std::min(60.f, panel.h)}), collection.Get(), &sheen);
            context->FillRoundedRectangle(shape, sheen.Get());
            Rect outline = panel.Inflated(-0.5f);
            context->DrawRoundedRectangle(D2D1::RoundedRect(outline, kGlassRadius, kGlassRadius),
                                          painter.Brush(Rgb(0xb4c4ff, 0x55 / 255.f)), 1);
        }

        context->DrawBitmap(titleShadow.Get(),
                            D2D1::RectF(around.x, around.y, around.x + titleSize.width / scale, around.y + titleSize.height / scale),
                            0.9f, D2D1_INTERPOLATION_MODE_LINEAR);
        painter.Text(L"CLIP FITTER", title, layout.title.x, layout.title.y, palette::Heading);
    });
    return picture;
}

}  // namespace ui
