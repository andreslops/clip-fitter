#include "app/preview_view.h"

#include <cmath>

#include "core/util.h"

namespace app {
namespace {

const ui::Font kCaption{ui::kSmallSize};
const ui::Font kMessage{};

}  // namespace

PreviewView::PreviewView(int side) : side_(side) {
    cursor = ui::Cursor::Hand;
    focusable = true;
    tooltip = L"Click, then use the Left and Right arrow keys to move this end frame by frame";
}

PreviewView::~PreviewView() { DropLayer(); }

void PreviewView::DropLayer() {
    if (visual_ && window_) {
        window_->RemoveVideoVisual(visual_.Get());
        window_->Commit();
    }
    visual_.Reset();
    chain_.Reset();
    visible_ = current_ = false;
}

void PreviewView::SetEngine(media::PreviewEngine* engine) {
    engine_ = engine;
    if (!engine) DropLayer();
    chain_.Reset();                 // the layer keeps showing it until there is a new one
    ready_ = current_ = false;
    wanted_ = shown_ = -1;
    if (!engine) {
        shownCaption_.clear();
        message_ = L"drop a video here";
    }
    Invalidate();
}

// The picture is shown pixel for pixel, or stretched to fit while the window is being resized.
ui::Rect PreviewView::PictureRect() const {
    if (size_.cx <= 0 || size_.cy <= 0 || !window_) return {};
    const float scale = window_->Scale();
    const ui::Rect& r = Bounds();
    const float boxWidth = std::round(r.w * scale), boxHeight = std::round(r.h * scale);
    const float zoom = std::min(boxWidth / size_.cx, boxHeight / size_.cy);
    const float width = std::round(size_.cx * zoom), height = std::round(size_.cy * zoom);
    const float left = std::round(r.x * scale) + std::floor((boxWidth - width) / 2);
    const float top = std::round(r.y * scale) + std::floor((boxHeight - height) / 2);
    return {left / scale, top / scale, width / scale, height / scale};
}

void PreviewView::Place() {
    if (!visual_ || !window_ || size_.cx <= 0) return;
    const float scale = window_->Scale();
    const ui::Rect picture = PictureRect();
    visual_->SetOffsetX(std::round(picture.x * scale));
    visual_->SetOffsetY(std::round(picture.y * scale));
    visual_->SetTransform(D2D1::Matrix3x2F::Scale(picture.w * scale / size_.cx, picture.h * scale / size_.cy));
    window_->Commit();
    Invalidate();
}

void PreviewView::ShowFrame(int frame, const std::wstring& caption) {
    if (!engine_) return;
    wanted_ = frame;
    caption_ = caption;
    engine_->Want(side_, frame);
    Present();
}

void PreviewView::FrameArrived() {
    ready_ = true;          // the graphics device is up and the engine has a picture
    if (wanted_ >= 0 && wanted_ != shown_) Present();
}

void PreviewView::Present() {
    if (engine_->Failed(wanted_)) {
        message_ = L"no preview";
        shownCaption_.clear();
        if (visual_) {
            visual_->SetContent(nullptr);
            window_->Commit();
        }
        visible_ = current_ = false;
        shown_ = wanted_;
        Invalidate();
        return;
    }

    // The swap chain is made once pictures arrive, so that opening a video never waits for the
    // graphics card on the window's thread.
    if (!chain_ && ready_) chain_ = media::CreateVideoSwapChain(engine_->Width(), engine_->Height());

    int nearest = -1;
    bool exact = false;
    if (chain_) {
        exact = engine_->Present(wanted_, chain_.Get());
        if (!exact) nearest = engine_->PresentNearest(wanted_, chain_.Get());
    }
    // After a resize the old picture stays until the exact frame is there at the new size.
    if (visible_ && !current_ && !exact) return;
    if ((exact || nearest >= 0) && !current_) {
        if (!visual_) visual_ = window_->AddVideoVisual();
        if (visual_) {
            visual_->SetContent(chain_.Get());
            size_ = {engine_->Width(), engine_->Height()};
            visible_ = current_ = true;
            message_.clear();
            Place();
        }
    }

    if (exact) {
        shown_ = wanted_;
        dimmed_ = false;
        shownCaption_ = caption_;
    } else {
        shown_ = -1;
        dimmed_ = true;
        shownCaption_ = nearest >= 0 ? caption_ + core::Format(L"  ... (showing %d)", nearest + 1) : caption_ + L"  ...";
    }
    if (visible_) message_.clear();
    Invalidate();
}

void PreviewView::Paint(ui::Painter& painter) {
    const ui::Rect& r = Bounds();
    painter.Fill(r, ui::palette::Picture);
    if (visible_) {
        const ui::Rect picture = PictureRect();
        painter.Hole(picture);
        if (dimmed_) painter.Fill(picture, ui::Rgb(0x000000, 0.55f));
    }
    if (!message_.empty()) {
        const float width = ui::TextWidth(message_, kMessage);
        const float height = ui::LineHeight(kMessage);
        painter.Text(message_, kMessage, std::floor(r.x + (r.w - width) / 2), std::floor(r.y + (r.h - height) / 2),
                     ui::palette::Faint);
    }
    if (shownCaption_.empty()) return;
    // The frame number and time, in the picture's corner.
    const float width = std::min(r.w - 12, std::ceil(ui::TextWidth(shownCaption_, kCaption)) + 12);
    const ui::Rect box{r.x + 6, r.y + 6, width, 20};
    painter.FillRounded(box, 4, ui::Rgb(0x000000, 0.7f));
    painter.TextTrimmed(shownCaption_, kCaption, box.x + 6, std::floor(box.y + (box.h - ui::LineHeight(kCaption)) / 2),
                        box.w - 12, dimmed_ ? ui::palette::Dim : ui::palette::Text);
}

void PreviewView::MouseDown(const ui::MouseEvent&) {
    if (onPick) onPick();
}

}  // namespace app
