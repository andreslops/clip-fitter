#pragma once
#include <functional>
#include <memory>
#include <string>

#include "media/preview_engine.h"
#include "ui/widgets.h"
#include "ui/window.h"

namespace app {

// The black area of the START or END panel, showing a frame. The picture comes from the
// graphics card on a layer behind the window, seen through a hole in the interface; the caption
// is drawn over it. Clicking makes this panel the one the arrow keys move.
class PreviewView : public ui::Widget {
public:
    PreviewView(int side, ui::Color accent);
    ~PreviewView() override;

    std::function<void()> onPick;

    // Where the pictures come from; null for no video.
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
    ui::Color accent_;
    media::PreviewEngine* engine_ = nullptr;
    ui::ComPtr<IDXGISwapChain1> chain_;
    ui::ComPtr<IDCompositionVisual> visual_;
    bool ready_ = false;                    // the engine has delivered a picture
    bool visible_ = false;                  // the layer has a picture in it
    bool dimmed_ = false;
    int wanted_ = -1, shown_ = -1;
    std::wstring caption_, shownCaption_;
    std::wstring message_ = L"[ DROP A VIDEO HERE ]";
};

}  // namespace app
