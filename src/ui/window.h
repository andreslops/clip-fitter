#pragma once
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "ui/view.h"

namespace ui {

// The self-test sets these to keep its windows off the main monitor and from taking focus.
struct Placement {
    // Given the monitor's work area a window would use, returns the one it should use instead.
    std::function<RECT(const RECT&)> workArea;
    bool neverActivate = false;
    bool topmost = false;       // above other windows, so that screen captures show them
};
Placement& TestPlacement();

// The work area and the whole area of the monitor a window (or the main monitor) is on.
RECT WorkAreaOf(HWND window);
RECT MonitorAreaOf(HWND window);

// Runs the message loop, drawing windows as they need it, until `done` returns true (or, with
// no `done`, until the application quits). `done` is asked after every message and at least
// every `maxWait` milliseconds.
void RunLoop(const std::function<bool()>& done = {}, DWORD maxWait = INFINITE);
void Quit(int code = 0);
int ExitCode();

struct WindowOptions {
    std::wstring title;
    HWND owner = nullptr;
    float captionHeight = 34;           // the top strip that moves the window
    float resizeBorder = 0;             // 0 = the size is fixed
    float minWidth = 0, minHeight = 0;
    bool inTaskbar = true;
    bool roundedCorners = true;
};

// A borderless window that draws its own frame, composed by Windows from two layers: the
// interface (drawn here, on demand, only where it changed) above any video pictures.
class Window {
public:
    Window();
    virtual ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    // Creates the window hidden, `width` x `height` DIPs, centred near (centreX, top) in device
    // pixels. Show() then puts it on screen already drawn.
    bool Create(const WindowOptions& options, float width, float height, int left, int top);
    void Show(bool activate = true);
    void ShowMaximized() { startMaximized_ = true; }    // before Show(): it opens maximized
    void Close();                       // asks, like the close button
    void Destroy();
    bool Alive() const { return hwnd_ != nullptr; }

    HWND Handle() const { return hwnd_; }
    float Scale() const { return scale_; }
    float Width() const { return width_; }          // client size in DIPs
    float Height() const { return height_; }
    bool Maximized() const { return IsZoomed(hwnd_) != FALSE; }
    bool Active() const { return active_; }

    // Changes the client size, keeping the top-left corner (DIPs).
    void Resize(float width, float height);
    void SetBorderless(bool borderless);        // square corners and no resizing (fullscreen)
    bool Borderless() const { return borderless_; }
    void SetRect(const RECT& pixels, bool topmost);

    // ---- widgets
    template <class T, class... Arguments>
    T* Add(Arguments&&... arguments) {
        auto widget = std::make_unique<T>(std::forward<Arguments>(arguments)...);
        T* raw = widget.get();
        raw->window_ = this;
        widgets_.push_back(std::move(widget));
        raw->ScaleChanged();
        Invalidate();
        return raw;
    }
    void Remove(Widget* widget);

    void Invalidate();
    void Invalidate(const Rect& area);
    // Draws right away if anything changed (waiting for the screen, at most 100 ms).
    void DrawNow();

    void SetFocus(Widget* widget);
    Widget* FocusedWidget() const { return focus_; }
    Widget* PressedWidget() const { return pressed_; }
    Widget* HoveredWidget() const { return hover_; }
    bool PointerOver(const Widget* widget) const;
    bool PointerInside(const Rect& area) const { return area.Contains(pointerX_, pointerY_); }
    void UpdateCursor();
    void HideTooltip();

    // ---- timers (run on the UI thread, also while the window is being moved)
    unsigned After(int milliseconds, std::function<void()> fn);
    unsigned Every(int milliseconds, std::function<void()> fn);
    void Cancel(unsigned& timer);
    bool Pending(unsigned timer) const { return timers_.count(timer) != 0; }

    // ---- video layers
    // A visual below the interface; give it a swap chain with SetContent and place it with
    // SetOffsetX/Y (device pixels), then Commit.
    ComPtr<IDCompositionVisual> AddVideoVisual();
    void RemoveVideoVisual(IDCompositionVisual* visual);
    void Commit();

    // For tests: sends input as if the user made it.
    void SimulateKey(unsigned key, bool shift = false, bool ctrl = false);
    void SimulateCharacters(const std::wstring& text);

protected:
    // Called after the size or scale changed: place the widgets.
    virtual void Layout() {}
    // Drawn before the widgets, and after them (on top of everything except the tooltip).
    virtual void PaintBackground(Painter& painter) {}
    virtual void PaintOverlay(Painter& painter) {}
    virtual bool KeyDown(const KeyEvent& event) { return false; }
    virtual void Wheel(int delta, float x, float y) {}
    virtual void MouseMoved(float x, float y) {}
    virtual void DoubleClickedBackground(const MouseEvent& event) {}
    virtual void FileDropped(const std::wstring& path) {}
    virtual bool CanClose() { return true; }
    virtual void Destroyed() {}
    virtual void ScaleChanged() {}
    // The window's frame colour (a 1 px line around the content).
    virtual bool DrawFrameLine() const { return !borderless_ && !Maximized(); }
    virtual LRESULT Message(UINT message, WPARAM wParam, LPARAM lParam);

    bool acceptFiles_ = false;

private:
    friend class Widget;
    friend void RunLoop(const std::function<bool()>& done, DWORD maxWait);
    static LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    bool CreateSurface();
    void ResizeSurface();
    void Render();
    void PaintAll(Painter& painter, const Rect& dirty);
    Widget* WidgetAt(float x, float y) const;
    void Hover(Widget* widget);
    void PointerMessage(UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HitTest(LPARAM lParam);
    bool HandleKey(const KeyEvent& event);
    void MoveFocus(bool backwards);
    void ShowTooltip();
    Rect TooltipRect(const std::wstring& text, float x, float y) const;
    bool NeedsFrame() const;

    HWND hwnd_ = nullptr;
    WindowOptions options_;
    float scale_ = 1, width_ = 0, height_ = 0;
    int pixelWidth_ = 0, pixelHeight_ = 0;
    bool borderless_ = false, active_ = false, trackingLeave_ = false;
    bool startMaximized_ = false;
    bool shown_ = false;           // laid out from Show() on, when the widgets exist

    ComPtr<IDXGISwapChain2> chain_;
    ComPtr<ID2D1DeviceContext> context_;
    ComPtr<ID2D1Bitmap1> picture_;              // the whole interface, redrawn only where it changes
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> root_, surface_;
    HANDLE frameReady_ = nullptr;
    bool canPresent_ = false;
    Rect dirty_, lastDirty_;
    bool fullRedraw_ = true;
    ULONGLONG dirtySince_ = 0;

    std::vector<std::unique_ptr<Widget>> widgets_;
    Widget* hover_ = nullptr;
    Widget* pressed_ = nullptr;
    Widget* focus_ = nullptr;
    float pointerX_ = -1, pointerY_ = -1;
    POINT lastScreenPointer_{-100000, -100000};

    std::map<unsigned, std::pair<std::function<void()>, bool>> timers_;     // (callback, repeats)
    unsigned nextTimer_ = 1;

    unsigned tooltipTimer_ = 0;
    std::wstring tooltipText_;
    Rect tooltipRect_;
};

}  // namespace ui
