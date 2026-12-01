#pragma once
#include <functional>
#include <memory>
#include <string>

#include "media/preview_engine.h"
#include "ui/widgets.h"
#include "ui/window.h"

namespace app {

// The picture of the START or END column, showing a frame. The picture comes from the
// graphics card on a layer behind the window, seen through a hole in the interface; the caption
// is drawn over it. Clicking makes this end the one the arrow keys move.
class PreviewView : public ui::Widget {
public:
    explicit PreviewView(int side);
    ~PreviewView() override;

    std::function<void()> onPick;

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
    void ScaleChanged() override { Place(); }

private:
    friend class SelfTest;

    ui::Rect PictureRect() const;           // in DIPs, whole pixels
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
};

}  // namespace app
