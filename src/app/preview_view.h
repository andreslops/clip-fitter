#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "core/crop.h"
#include "media/preview_engine.h"
#include "ui/widgets.h"
#include "ui/window.h"

namespace app {

// The picture of the START or END column, showing a frame. The picture comes from the
// graphics card on a layer behind the window, seen through a hole in the interface; the caption
// and the crop box are drawn over it. Clicking makes this end the one the arrow keys move; the
// box is moved by dragging inside it, and resized by dragging its edges and corners.
class PreviewView : public ui::Widget {
public:
    explicit PreviewView(int side);
    ~PreviewView() override;

    std::function<void()> onPick;
    // The user dragged the crop box (resized it, or only moved it).
    std::function<void(const core::DraggedCrop&, bool resized)> onCrop;

    // The crop box to show, in the pixels of a picture of frameWidth x frameHeight; an empty one
    // shows none. While locked it cannot be dragged.
    void SetCrop(const core::Crop& crop, int frameWidth, int frameHeight);
    void SetCropLocked(bool locked) { cropLocked_ = locked; }
    // Whether (x, y) is inside the crop box, and it can be changed.
    bool InCrop(float x, float y) const { return !cropLocked_ && CropRect().Contains(x, y); }

    // Where the pictures come from; null for no video. Replacing one engine with another (for
    // pictures of a new size) keeps the picture on screen until the new one has the frame.
    void SetEngine(media::PreviewEngine* engine);
    // Shows a frame: at once if it is decoded, otherwise the nearest picture there is, dimmed,
    // until it is.
    void ShowFrame(int frame, const std::wstring& caption);
    // The engine has decoded the frame shown (or cannot).
    void FrameArrived();
    // For tests: the frame whose exact picture is on screen, or -1.
    int Shown() const { return shown_; }

    // Moves the video layer to where the widget is now (after layout or a new picture).
    void Place();

    void Paint(ui::Painter& painter) override;
    void MouseDown(const ui::MouseEvent& event) override;
    void MouseDrag(const ui::MouseEvent& event) override;
    void MouseUp(const ui::MouseEvent&) override { drag_.reset(); }
    ui::Cursor CursorAt(float x, float y) const override;
    void ScaleChanged() override { Place(); }

private:
    friend class SelfTest;

    // The crop box being dragged: what of it, and where it and the pointer were.
    struct Drag {
        core::CropGrip grip;
        core::Crop start;
        float x = 0, y = 0;
    };

    ui::Rect PictureRect() const;           // in DIPs, whole pixels
    ui::Rect CropRect() const;              // the crop box on the picture; empty without one
    // What of the crop box a drag from (x, y) would take hold of, if anything.
    std::optional<core::CropGrip> GripAt(float x, float y) const;
    void ShadeOutsideCrop(ui::Painter& painter) const;
    void PaintCropBox(ui::Painter& painter) const;
    void Present();
    void DropLayer();

    int side_;
    media::PreviewEngine* engine_ = nullptr;
    ui::ComPtr<IDXGISwapChain1> chain_;
    ui::ComPtr<IDCompositionVisual> visual_;
    bool ready_ = false;                    // the engine has delivered a picture
    bool visible_ = false;                  // the layer has a picture in it
    bool current_ = false;                  // ... from the engine in use
    SIZE size_{};                           // of that picture, in pixels
    bool dimmed_ = false;
    int wanted_ = -1, shown_ = -1;
    std::wstring caption_, shownCaption_;
    std::wstring message_ = L"drop a video here";

    core::Crop crop_;                       // empty = not cropping
    int frameWidth_ = 0, frameHeight_ = 0;
    bool cropLocked_ = false;
    std::optional<Drag> drag_;
};

}  // namespace app
