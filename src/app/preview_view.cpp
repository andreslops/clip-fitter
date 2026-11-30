#include "app/preview_view.h"

#include <cmath>

#include "core/util.h"

namespace app {
namespace {

const ui::Font kCaption{ui::kBodySize, true, ui::Spacing::Display};
const ui::Font kMessage{ui::kFieldSize, false, ui::Spacing::Display};

}  // namespace

PreviewView::PreviewView(int side, ui::Color accent) : side_(side), accent_(accent) {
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
    visible_ = false;
}

void PreviewView::SetEngine(media::PreviewEngine* engine) {
    engine_ = engine;
    DropLayer();
    ready_ = false;
    wanted_ = shown_ = -1;
    if (!engine) {
        shownCaption_.clear();
        message_ = L"[ DROP A VIDEO HERE ]";
    }
    Invalidate();
}

ui::Rect PreviewView::PictureRect() const {
    if (!engine_ || !window_) return {};
    const float scale = window_->Scale();
    const ui::Rect& r = Bounds();
    const float left = std::round(r.x * scale) + std::floor((std::round(r.w * scale) - engine_->Width()) / 2);
    const float top = std::round(r.y * scale) + std::floor((std::round(r.h * scale) - engine_->Height()) / 2);
    return {left / scale, top / scale, engine_->Width() / scale, engine_->Height() / scale};
}

void PreviewView::Place() {
    if (!visual_ || !window_) return;
    const ui::Rect picture = PictureRect();
    visual_->SetOffsetX(std::round(picture.x * window_->Scale()));
    visual_->SetOffsetY(std::round(picture.y * window_->Scale()));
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
        message_ = L"[ NO PREVIEW ]";
        shownCaption_.clear();
        if (visual_) {
            visual_->SetContent(nullptr);
            window_->Commit();
        }
        visible_ = false;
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
    if ((exact || nearest >= 0) && !visible_) {
        if (!visual_) visual_ = window_->AddVideoVisual();
        if (visual_) {
            visual_->SetContent(chain_.Get());
            visible_ = true;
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
    painter.Fill(r, ui::palette::Black);
    if (visible_) {
        const ui::Rect picture = PictureRect();
        painter.Hole(picture);
        if (dimmed_) painter.Fill(picture, ui::Rgb(0x000000, 0.55f));
    }
    const float scale = painter.Scale();
    if (!message_.empty()) {
        const float width = ui::TextWidth(message_, kMessage, scale);
        const float height = ui::CellOf(kMessage).height;
        painter.Text(message_, kMessage, std::floor(r.x + (r.w - width) / 2), std::floor(r.y + (r.h - height) / 2),
                     ui::palette::Hint);
    }
    if (shownCaption_.empty()) return;
    // The frame number and time, with a bar in the panel's colour on the outer side.
    const float width = std::min(r.w - 12, std::ceil(ui::TextWidth(shownCaption_, kCaption, scale)) + 12 + 3);
    const ui::Rect box{r.x + 6, r.y + 6, width, 16 + 4};
    painter.Fill(box, ui::Rgb(0x000000, 0.8f));
    painter.Fill({side_ == 0 ? box.x : box.Right() - 3, box.y, 3, box.h}, accent_);
    painter.TextTrimmed(shownCaption_, kCaption, box.x + (side_ == 0 ? 9 : 6), box.y + 2, box.w - 15,
                        dimmed_ ? ui::palette::Label : ui::palette::White);
}

void PreviewView::MouseDown(const ui::MouseEvent&) {
    if (onPick) onPick();
}

}  // namespace app
