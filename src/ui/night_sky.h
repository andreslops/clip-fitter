#pragma once
#include <functional>
#include <vector>

#include "ui/gfx.h"

namespace ui {

// Draws into a bitmap of `pixels` size, then blurs it (on the CPU, as a Gaussian reaching
// `radius` pixels). `repeatEdges` carries the edge pixels on past the edges, so they do not
// fade. `transform` maps the drawing's coordinates to the bitmap's pixels.
ComPtr<ID2D1Bitmap1> RenderBlurred(D2D1_SIZE_U pixels, const D2D1_MATRIX_3X2_F& transform, float radius, bool repeatEdges,
                                   const std::function<void(Painter&)>& draw);

// Paints the window background: a night sky with a grid, stars, an ASCII-tile moon and clouds,
// a pane of frosted glass behind every panel, and the app's big title.
//
// The glass is the sky blurred, tinted dark and edged with a faint light line, with a soft
// shadow that dims the sky around it. The panels never move once laid out, so the picture is
// put together once.
struct SkyLayout {
    float width = 0, height = 0;            // of the area, in DIPs
    float scale = 1;                        // device pixels per DIP
    float margin = 0;                       // distance from the window edges to the panels
    float header = 0;                       // where the first row of panels starts
    std::vector<Rect> panels;               // to put frosted glass behind
    Rect title;                             // where "CLIP FITTER" goes
};
ComPtr<ID2D1Bitmap1> PaintSky(const SkyLayout& layout);

}  // namespace ui
