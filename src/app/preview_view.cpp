#include "app/preview_view.h"

#include <cmath>

#include "core/util.h"

namespace app {
namespace {

const ui::Font kCaption{ui::kSmallSize};
const ui::Font kMessage{};
const wchar_t* const kTooltip = L"Click, then use the Left and Right arrow keys to move this end frame by frame";

// The crop box, in DIPs.
constexpr float kGripReach = 8;             // how near an edge or corner still takes hold of it
constexpr float kSnapReach = 7;             // how near a shape or the middle snaps to it
constexpr float kCornerLength = 16, kSideLength = 20, kHandleWidth = 3;
constexpr float kSideHandleRoom = 60;       // shorter sides have corner handles only

}  // namespace

PreviewView::PreviewView(int side) : side_(side) {
    cursor = ui::Cursor::Hand;
    focusable = true;
    tooltip = kTooltip;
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

// ---- the crop box

void PreviewView::SetCrop(const core::Crop& crop, int frameWidth, int frameHeight) {
    if (crop == crop_ && frameWidth == frameWidth_ && frameHeight == frameHeight_) return;
    crop_ = crop;
    frameWidth_ = frameWidth;
    frameHeight_ = frameHeight;
    if (crop_.Empty()) drag_.reset();
    // The tooltip would cover the box being dragged.
    tooltip = crop_.Empty() ? kTooltip : L"";
    Invalidate();
}

ui::Rect PreviewView::CropRect() const {
    if (crop_.Empty() || !visible_ || frameWidth_ <= 0 || frameHeight_ <= 0) return {};
    const ui::Rect picture = PictureRect();
    const float scale = window_->Scale();
    // On whole pixels, so that its lines stay sharp.
    auto snap = [scale](float value) { return std::round(value * scale) / scale; };
    const float left = snap(picture.x + picture.w * crop_.x / frameWidth_);
    const float top = snap(picture.y + picture.h * crop_.y / frameHeight_);
    const float right = snap(picture.x + picture.w * (crop_.x + crop_.width) / frameWidth_);
    const float bottom = snap(picture.y + picture.h * (crop_.y + crop_.height) / frameHeight_);
    return {left, top, right - left, bottom - top};
}

std::optional<core::CropGrip> PreviewView::GripAt(float x, float y) const {
    const ui::Rect box = CropRect();
    if (box.Empty() || cropLocked_ || !box.Inflated(kGripReach).Contains(x, y)) return std::nullopt;
    // Which edge is within reach along one axis; the nearer one of a very small box.
    auto edge = [](float at, float low, float high) {
        const float toLow = std::fabs(at - low), toHigh = std::fabs(at - high);
        if (std::min(toLow, toHigh) > kGripReach) return 0;
        return toLow < toHigh ? -1 : 1;
    };
    const core::CropGrip grip{edge(x, box.x, box.Right()), edge(y, box.y, box.Bottom())};
    // A box around everything has nowhere to move to.
    if (grip.Moves() && crop_ == core::WholeFrame(frameWidth_, frameHeight_)) return std::nullopt;
    return grip;
}

ui::Cursor PreviewView::CursorAt(float x, float y) const {
    const std::optional<core::CropGrip> grip = drag_ ? drag_->grip : GripAt(x, y);
    if (!grip) return cursor;
    if (grip->Moves()) return ui::Cursor::Move;
    if (!grip->vertical) return ui::Cursor::SizeAcross;
    if (!grip->horizontal) return ui::Cursor::SizeDown;
    return grip->horizontal == grip->vertical ? ui::Cursor::SizeFalling : ui::Cursor::SizeRising;
}

void PreviewView::MouseDown(const ui::MouseEvent& event) {
    drag_.reset();
    if (const std::optional<core::CropGrip> grip = GripAt(event.x, event.y))
        drag_ = Drag{*grip, crop_, event.x, event.y};
    if (onPick) onPick();
}

void PreviewView::MouseDrag(const ui::MouseEvent& event) {
    if (!drag_ || cropLocked_ || !onCrop) return;
    const ui::Rect picture = PictureRect();
    if (picture.Empty()) return;
    const double pixels = frameWidth_ / (double)picture.w;          // video pixels per DIP
    onCrop(core::DragCrop(drag_->start, drag_->grip, (event.x - drag_->x) * pixels, (event.y - drag_->y) * pixels,
                          kSnapReach * pixels, frameWidth_, frameHeight_),
           !drag_->grip.Moves());
}

void PreviewView::ShadeOutsideCrop(ui::Painter& painter) const {
    const ui::Rect box = CropRect();
    if (box.Empty()) return;
    const ui::Rect picture = PictureRect();
    const ui::Color shade = ui::Rgb(0x000000, 0.64f);
    painter.Fill({picture.x, picture.y, picture.w, box.y - picture.y}, shade);
    painter.Fill({picture.x, box.Bottom(), picture.w, picture.Bottom() - box.Bottom()}, shade);
    painter.Fill({picture.x, box.y, box.x - picture.x, box.h}, shade);
    painter.Fill({box.Right(), box.y, picture.Right() - box.Right(), box.h}, shade);
}

// A thin frame, with a heavier handle at each corner and in the middle of each side.
void PreviewView::PaintCropBox(ui::Painter& painter) const {
    const ui::Rect box = CropRect();
    if (box.Empty()) return;
    painter.Border(box, ui::Rgb(0xffffff, 0.85f));
    const ui::Color handle = ui::palette::Bright;
    const float across = std::min(kCornerLength, box.w / 2), down = std::min(kCornerLength, box.h / 2);
    for (const bool right : {false, true})
        for (const bool bottom : {false, true}) {
            painter.Fill({right ? box.Right() - across : box.x, bottom ? box.Bottom() - kHandleWidth : box.y, across,
                          kHandleWidth}, handle);
            painter.Fill({right ? box.Right() - kHandleWidth : box.x, bottom ? box.Bottom() - down : box.y,
                          kHandleWidth, down}, handle);
        }
    if (box.w >= kSideHandleRoom)
        for (const float y : {box.y, box.Bottom() - kHandleWidth})
            painter.Fill({std::floor(box.x + (box.w - kSideLength) / 2), y, kSideLength, kHandleWidth}, handle);
    if (box.h >= kSideHandleRoom)
        for (const float x : {box.x, box.Right() - kHandleWidth})
            painter.Fill({x, std::floor(box.y + (box.h - kSideLength) / 2), kHandleWidth, kSideLength}, handle);
}

// ---- drawing

void PreviewView::Paint(ui::Painter& painter) {
    const ui::Rect& r = Bounds();
    painter.Fill(r, ui::palette::Picture);
    if (visible_) {
        const ui::Rect picture = PictureRect();
        painter.Hole(picture);
        if (dimmed_) painter.Fill(picture, ui::Rgb(0x000000, 0.55f));
        ShadeOutsideCrop(painter);
    }
    if (!message_.empty()) {
        const float width = ui::TextWidth(message_, kMessage);
        const float height = ui::LineHeight(kMessage);
        painter.Text(message_, kMessage, std::floor(r.x + (r.w - width) / 2), std::floor(r.y + (r.h - height) / 2),
                     ui::palette::Faint);
    }
    if (!shownCaption_.empty()) {
        // The frame number and time, in the picture's corner.
        const float width = std::min(r.w - 12, std::ceil(ui::TextWidth(shownCaption_, kCaption)) + 12);
        const ui::Rect box{r.x + 6, r.y + 6, width, 20};
        painter.FillRounded(box, 4, ui::Rgb(0x000000, 0.7f));
        painter.TextTrimmed(shownCaption_, kCaption, box.x + 6,
                            std::floor(box.y + (box.h - ui::LineHeight(kCaption)) / 2), box.w - 12,
                            dimmed_ ? ui::palette::Dim : ui::palette::Text);
    }
    PaintCropBox(painter);          // above the caption, so that no handle hides behind it
}

}  // namespace app
