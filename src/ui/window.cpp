#include "ui/window.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace ui {
namespace {

constexpr wchar_t kClassName[] = L"ClipFitterWindow";
constexpr float kCornerRadius = 8;          // Windows 10 does not round windows by itself
constexpr int kTooltipDelay = 400;
constexpr float kTooltipMaxWidth = 560;
const UINT kSwapFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

std::vector<Window*> g_windows;
bool g_quit = false;
int g_exitCode = 0;

Rect Union(const Rect& a, const Rect& b) {
    if (a.Empty()) return b;
    if (b.Empty()) return a;
    float x = std::min(a.x, b.x), y = std::min(a.y, b.y);
    return {x, y, std::max(a.Right(), b.Right()) - x, std::max(a.Bottom(), b.Bottom()) - y};
}

Rect Intersect(const Rect& a, const Rect& b) {
    float x = std::max(a.x, b.x), y = std::max(a.y, b.y);
    float right = std::min(a.Right(), b.Right()), bottom = std::min(a.Bottom(), b.Bottom());
    return right > x && bottom > y ? Rect{x, y, right - x, bottom - y} : Rect{};
}

bool Overlap(const Rect& a, const Rect& b) { return !Intersect(a, b).Empty(); }

float ScaleOfMonitor(HMONITOR monitor) {
    UINT x = 96, y = 96;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y);
    return x / 96.f;
}

MONITORINFO InfoOf(HWND window) {
    HMONITOR monitor = window ? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST)
                              : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{sizeof info};
    GetMonitorInfoW(monitor, &info);
    return info;
}

ComPtr<IDWriteTextLayout> TooltipLayout(const std::wstring& text, float maxWidth) {
    ComPtr<IDWriteTextLayout> layout;
    Graphics().write->CreateTextLayout(text.c_str(), (UINT32)text.size(), Format({kSmallSize}), maxWidth, 1000, &layout);
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    return layout;
}

bool IsShiftDown() { return GetKeyState(VK_SHIFT) < 0; }
bool IsCtrlDown() { return GetKeyState(VK_CONTROL) < 0; }

LPCWSTR SystemCursor(Cursor cursor) {
    switch (cursor) {
        case Cursor::Hand: return IDC_HAND;
        case Cursor::IBeam: return IDC_IBEAM;
        case Cursor::Move: return IDC_SIZEALL;
        case Cursor::SizeAcross: return IDC_SIZEWE;
        case Cursor::SizeDown: return IDC_SIZENS;
        case Cursor::SizeFalling: return IDC_SIZENWSE;
        case Cursor::SizeRising: return IDC_SIZENESW;
        default: return IDC_ARROW;
    }
}

}  // namespace

// ---- widgets

void Widget::SetBounds(const Rect& bounds) {
    Invalidate();
    bounds_ = bounds;
    Invalidate();
}

void Widget::SetClip(const Rect& clip) {
    clip_ = {};
    Invalidate();
    clip_ = clip;
    Invalidate();
}

void Widget::SetVisible(bool visible) {
    if (visible == visible_) return;
    visible_ = visible;
    if (window_) window_->Invalidate(PaintBounds());
    if (!visible && window_ && window_->focus_ == this) window_->SetFocus(nullptr);
}

void Widget::SetEnabled(bool enabled) {
    if (enabled == enabled_) return;
    enabled_ = enabled;
    EnabledChanged();
    Invalidate();
    if (!window_) return;
    if (!enabled && window_->focus_ == this) window_->SetFocus(nullptr);
    if (window_->hover_ == this) window_->UpdateCursor();
}

bool Widget::Hovered() const { return window_ && window_->hover_ == this && enabled_; }
bool Widget::Pressed() const { return window_ && window_->pressed_ == this; }
bool Widget::Focused() const {
    return window_ && window_->focus_ == this && (window_->active_ || TestPlacement().neverActivate);
}

void Widget::Invalidate() {
    if (!window_ || !visible_) return;
    Rect area = PaintBounds();
    if (!clip_.Empty()) area = Intersect(area, clip_);
    window_->Invalidate(area);
}

// ---- globals

Placement& TestPlacement() {
    static Placement placement;
    return placement;
}

RECT WorkAreaOf(HWND window) {
    RECT area = InfoOf(window).rcWork;
    return TestPlacement().workArea ? TestPlacement().workArea(area) : area;
}

RECT MonitorAreaOf(HWND window) { return InfoOf(window).rcMonitor; }

void Quit(int code) {
    g_quit = true;
    g_exitCode = code;
    PostQuitMessage(code);
}

int ExitCode() { return g_exitCode; }

void RunLoop(const std::function<bool()>& done, DWORD maxWait) {
    while (!g_quit && !(done && done())) {
        // Wait for input, or for the screen to be ready for a window that has changed.
        std::vector<HANDLE> handles;
        std::vector<Window*> waiting;
        DWORD timeout = maxWait;
        for (Window* window : g_windows) {
            if (!window->NeedsFrame()) continue;
            if (window->canPresent_) {
                timeout = 0;
            } else if (window->frameReady_) {
                handles.push_back(window->frameReady_);
                waiting.push_back(window);
                timeout = std::min<DWORD>(timeout, 100);
            }
        }
        DWORD result = MsgWaitForMultipleObjectsEx((DWORD)handles.size(), handles.data(), timeout, QS_ALLINPUT,
                                                   MWMO_INPUTAVAILABLE);
        if (result < WAIT_OBJECT_0 + handles.size()) waiting[result - WAIT_OBJECT_0]->canPresent_ = true;

        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                g_quit = true;
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
            if (done && done()) break;
        }
        // Rendering can open nothing and close nothing, so the list is stable here.
        for (size_t i = 0; i < g_windows.size(); ++i) g_windows[i]->Render();
    }
}

// ---- window

Window::Window() = default;

Window::~Window() {
    // Destroy() must have run already if a derived class needs Destroyed(); this is a backstop.
    if (hwnd_) {
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    g_windows.erase(std::remove(g_windows.begin(), g_windows.end(), this), g_windows.end());
    if (frameReady_) CloseHandle(frameReady_);
}

bool Window::Create(const WindowOptions& options, float width, float height, int left, int top) {
    options_ = options;
    static const ATOM registered = [] {
        WNDCLASSEXW windowClass{sizeof windowClass};
        windowClass.style = CS_DBLCLKS;
        windowClass.lpfnWndProc = Procedure;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.hIcon = LoadIconW(windowClass.hInstance, MAKEINTRESOURCEW(1));
        windowClass.hCursor = nullptr;
        windowClass.lpszClassName = kClassName;
        return RegisterClassExW(&windowClass);
    }();
    if (!registered) return false;

    scale_ = ScaleOfMonitor(MonitorFromPoint({left, top}, MONITOR_DEFAULTTONEAREST));
    width_ = width;
    height_ = height;
    pixelWidth_ = (int)std::lround(width * scale_);
    pixelHeight_ = (int)std::lround(height * scale_);

    DWORD style = WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_CLIPCHILDREN;
    if (!options.owner) style |= WS_MINIMIZEBOX;
    // A pop-up window maximizes over the taskbar; one that can be resized is an ordinary window
    // with a caption instead (never drawn: WM_NCCALCSIZE leaves it no room).
    if (options.resizeBorder > 0) style = (style & ~WS_POPUP) | WS_CAPTION | WS_MAXIMIZEBOX;
    // No redirection surface: everything on screen comes from the composition layers.
    HWND hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, kClassName, options.title.c_str(), style, left, top,
                                pixelWidth_, pixelHeight_, options.owner, nullptr, GetModuleHandleW(nullptr), this);
    if (!hwnd) return false;

    scale_ = GetDpiForWindow(hwnd) / 96.f;
    SetWindowPos(hwnd, nullptr, left, top, (int)std::lround(width * scale_), (int)std::lround(height * scale_),
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    RECT client;
    GetClientRect(hwnd, &client);
    pixelWidth_ = client.right;
    pixelHeight_ = client.bottom;
    width_ = pixelWidth_ / scale_;
    height_ = pixelHeight_ / scale_;

    // A 1 px glass frame gets Windows to give the window its shadow. It has to be along the top:
    // along the bottom, Windows fills the pixels outside the rounded corners with white.
    MARGINS margins{0, 0, 1, 0};        // left, right, top, bottom
    DwmExtendFrameIntoClientArea(hwnd, &margins);
    g_windows.push_back(this);
    return CreateSurface();
}

bool Window::CreateSurface() {
    Gfx& gfx = Graphics();
    DXGI_SWAP_CHAIN_DESC1 description{};
    description.Width = std::max(1, pixelWidth_);
    description.Height = std::max(1, pixelHeight_);
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 2;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    description.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    description.Flags = kSwapFlags;
    ComPtr<IDXGISwapChain1> chain;
    if (FAILED(gfx.factory->CreateSwapChainForComposition(gfx.d3d.Get(), &description, nullptr, &chain)) ||
        FAILED(chain.As(&chain_)))
        return false;
    chain_->SetMaximumFrameLatency(1);
    frameReady_ = chain_->GetFrameLatencyWaitableObject();
    if (FAILED(gfx.device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context_))) return false;

    if (FAILED(gfx.composition->CreateTargetForHwnd(hwnd_, TRUE, &target_)) ||
        FAILED(gfx.composition->CreateVisual(&root_)) || FAILED(gfx.composition->CreateVisual(&surface_)))
        return false;
    surface_->SetContent(chain_.Get());
    root_->AddVisual(surface_.Get(), TRUE, nullptr);
    target_->SetRoot(root_.Get());
    fullRedraw_ = true;
    return SUCCEEDED(gfx.composition->Commit());
}

void Window::ResizeSurface() {
    if (!chain_) return;
    context_->SetTarget(nullptr);
    picture_.Reset();
    chain_->ResizeBuffers(0, std::max(1, pixelWidth_), std::max(1, pixelHeight_), DXGI_FORMAT_UNKNOWN, kSwapFlags);
    fullRedraw_ = true;
}

void Window::Show(bool activate) {
    if (!hwnd_) return;
    if (TestPlacement().neverActivate) activate = false;
    if (acceptFiles_) DragAcceptFiles(hwnd_, TRUE);
    shown_ = true;
    Layout();
    Invalidate();
    DrawNow();                  // so the window appears already finished
    ShowWindow(hwnd_, !activate ? SW_SHOWNOACTIVATE : startMaximized_ ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    if (activate) SetForegroundWindow(hwnd_);
    if (TestPlacement().topmost)
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void Window::Close() {
    if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
}

void Window::Destroy() {
    if (hwnd_) DestroyWindow(hwnd_);
}

void Window::Resize(float width, float height) {
    if (!hwnd_) return;
    SetWindowPos(hwnd_, nullptr, 0, 0, (int)std::lround(width * scale_), (int)std::lround(height * scale_),
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Window::SetBorderless(bool borderless) {
    borderless_ = borderless;
    fullRedraw_ = true;
    Invalidate();
}

void Window::SetRect(const RECT& pixels, bool topmost) {
    if (!hwnd_) return;
    SetWindowPos(hwnd_, topmost || TestPlacement().topmost ? HWND_TOPMOST : HWND_NOTOPMOST, pixels.left, pixels.top, pixels.right - pixels.left,
                 pixels.bottom - pixels.top, SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void Window::Remove(Widget* widget) {
    if (hover_ == widget) hover_ = nullptr;
    if (pressed_ == widget) {
        pressed_ = nullptr;
        ReleaseCapture();
    }
    if (focus_ == widget) focus_ = nullptr;
    Invalidate(widget->PaintBounds());
    widgets_.erase(std::remove_if(widgets_.begin(), widgets_.end(),
                                  [widget](const std::unique_ptr<Widget>& w) { return w.get() == widget; }),
                   widgets_.end());
}

void Window::Invalidate() { Invalidate(Rect{0, 0, width_, height_}); }

void Window::Invalidate(const Rect& area) {
    Rect clipped = Intersect(area, {0, 0, width_, height_});
    if (clipped.Empty()) return;
    if (dirty_.Empty()) dirtySince_ = GetTickCount64();
    dirty_ = Union(dirty_, clipped);
}

bool Window::NeedsFrame() const {
    return hwnd_ && chain_ && (!dirty_.Empty() || fullRedraw_) && !IsIconic(hwnd_);
}

void Window::DrawNow() {
    if (!NeedsFrame()) return;
    if (!canPresent_) {
        WaitForSingleObjectEx(frameReady_, 100, FALSE);
        canPresent_ = true;
    }
    Render();
}

void Window::Render() {
    if (!NeedsFrame()) return;
    if (!canPresent_) {
        // A screen that never answers must not freeze the window.
        if (WaitForSingleObjectEx(frameReady_, 0, FALSE) != WAIT_OBJECT_0 && GetTickCount64() - dirtySince_ < 200) return;
        canPresent_ = true;
    }
    const Rect everything{0, 0, width_, height_};
    if (!picture_) {
        auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                                                  D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                                  96, 96);
        if (FAILED(context_->CreateBitmap(D2D1::SizeU(std::max(1, pixelWidth_), std::max(1, pixelHeight_)), nullptr, 0,
                                          &properties, &picture_)))
            return;
        fullRedraw_ = true;
    }
    // Whole pixels, so that partial redraws match full ones exactly.
    auto pixels = [this](const Rect& r) {
        RECT out{std::max(0, (int)std::floor(r.x * scale_)), std::max(0, (int)std::floor(r.y * scale_)),
                 std::min(pixelWidth_, (int)std::ceil(r.Right() * scale_)),
                 std::min(pixelHeight_, (int)std::ceil(r.Bottom() * scale_))};
        return out;
    };
    Rect area = fullRedraw_ ? everything : dirty_;
    RECT changed = pixels(area);
    area = {changed.left / scale_, changed.top / scale_, (changed.right - changed.left) / scale_,
            (changed.bottom - changed.top) / scale_};

    context_->SetTarget(picture_.Get());
    context_->SetDpi(96 * scale_, 96 * scale_);
    context_->BeginDraw();
    context_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    context_->PushAxisAlignedClip(area, D2D1_ANTIALIAS_MODE_ALIASED);
    {
        Painter painter(context_.Get(), scale_);
        PaintAll(painter, area);
    }
    context_->PopAxisAlignedClip();
    HRESULT drawn = context_->EndDraw();
    context_->SetTarget(nullptr);
    if (FAILED(drawn)) {
        picture_.Reset();
        return;
    }

    // The buffer being drawn to holds the frame before last, so it needs this change and the last.
    Rect copy = fullRedraw_ ? everything : Union(area, lastDirty_);
    RECT source = pixels(copy);
    ComPtr<IDXGISurface> buffer;
    ComPtr<ID2D1Bitmap1> back;
    auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                              D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (FAILED(chain_->GetBuffer(0, IID_PPV_ARGS(&buffer))) ||
        FAILED(context_->CreateBitmapFromDxgiSurface(buffer.Get(), &properties, &back)))
        return;
    D2D1_POINT_2U at = D2D1::Point2U(source.left, source.top);
    D2D1_RECT_U from = D2D1::RectU(source.left, source.top, source.right, source.bottom);
    back->CopyFromBitmap(&at, picture_.Get(), &from);

    if (fullRedraw_) {
        chain_->Present(1, 0);
        lastDirty_ = everything;      // the other buffer has nothing yet
        fullRedraw_ = false;
    } else {
        DXGI_PRESENT_PARAMETERS present{1, &source, nullptr, nullptr};
        chain_->Present1(1, 0, &present);
        lastDirty_ = area;
    }
    canPresent_ = false;
    dirty_ = {};
}

void Window::PaintAll(Painter& painter, const Rect& dirty) {
    ID2D1DeviceContext* context = painter.Context();
    context->Clear(D2D1::ColorF(0, 0));

    const bool rounded = options_.roundedCorners && !borderless_ && !Maximized();
    // Clipping to the rounded shape costs a layer, needed only when a corner is being redrawn.
    const float r = kCornerRadius + 1;
    const bool corners = rounded && (Overlap(dirty, {0, 0, r, r}) || Overlap(dirty, {width_ - r, 0, r, r}) ||
                                     Overlap(dirty, {0, height_ - r, r, r}) || Overlap(dirty, {width_ - r, height_ - r, r, r}));
    if (corners) {
        ComPtr<ID2D1RoundedRectangleGeometry> shape;
        Graphics().d2d->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(D2D1::RectF(0, 0, width_, height_), kCornerRadius, kCornerRadius), &shape);
        context->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), shape.Get()), nullptr);
    }

    PaintBackground(painter);
    for (const std::unique_ptr<Widget>& widget : widgets_) {
        if (!widget->visible_) continue;
        Rect area = widget->PaintBounds();
        if (!widget->clip_.Empty()) area = Intersect(area, widget->clip_);
        if (!Overlap(area, dirty)) continue;
        if (!widget->clip_.Empty()) painter.PushClip(widget->clip_);
        widget->Paint(painter);
        if (!widget->clip_.Empty()) painter.PopClip();
    }
    PaintOverlay(painter);

    if (!tooltipText_.empty() && Overlap(tooltipRect_, dirty)) {
        painter.FillRounded(tooltipRect_, 6, palette::Black);
        painter.Border(tooltipRect_, Rgb(0xffffff, 0.24f), 1, 6);
        // The same width the box was measured with, so that the text wraps the same way.
        ComPtr<IDWriteTextLayout> layout = TooltipLayout(tooltipText_, std::min(kTooltipMaxWidth, width_ - 24));
        context->DrawTextLayout(D2D1::Point2F(tooltipRect_.x + 8, tooltipRect_.y + 5), layout.Get(),
                                painter.Brush(palette::Text));
    }

    if (DrawFrameLine())
        painter.Border({0, 0, width_, height_}, palette::Edge, 1, rounded ? kCornerRadius - 0.5f : 0);
    if (corners) context->PopLayer();
}

Widget* Window::WidgetAt(float x, float y) const {
    for (auto it = widgets_.rbegin(); it != widgets_.rend(); ++it) {
        const Widget& widget = **it;
        if (!widget.visible_ || !widget.hittable || !widget.bounds_.Contains(x, y)) continue;
        if (!widget.clip_.Empty() && !widget.clip_.Contains(x, y)) continue;
        return it->get();
    }
    return nullptr;
}

bool Window::PointerOver(const Widget* widget) const {
    return widget && widget->bounds_.Contains(pointerX_, pointerY_) && WidgetAt(pointerX_, pointerY_) == widget;
}

void Window::Hover(Widget* widget) {
    if (widget == hover_) return;
    Widget* old = hover_;
    hover_ = widget;
    if (old) old->Invalidate();
    if (widget) widget->Invalidate();
    HideTooltip();
    if (widget && !widget->tooltip.empty() && (widget->enabled_ || widget->tooltipWhenDisabled) && !pressed_)
        tooltipTimer_ = After(kTooltipDelay, [this] { ShowTooltip(); });
}

void Window::ShowTooltip() {
    tooltipTimer_ = 0;
    if (!hover_ || hover_->tooltip.empty()) return;
    tooltipText_ = hover_->tooltip;
    tooltipRect_ = TooltipRect(tooltipText_, pointerX_, pointerY_);
    Invalidate(tooltipRect_);
}

Rect Window::TooltipRect(const std::wstring& text, float x, float y) const {
    ComPtr<IDWriteTextLayout> layout = TooltipLayout(text, std::min(kTooltipMaxWidth, width_ - 24));
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    Rect box{x, y + 20, std::ceil(metrics.width) + 16, std::ceil(metrics.height) + 10};
    box.x = std::max(4.f, std::min(box.x, width_ - box.w - 4));
    if (box.Bottom() > height_ - 4) box.y = y - box.h - 6;
    box.x = std::floor(box.x);
    box.y = std::floor(box.y);
    return box;
}

void Window::HideTooltip() {
    Cancel(tooltipTimer_);
    if (tooltipText_.empty()) return;
    tooltipText_.clear();
    Invalidate(tooltipRect_);
}

void Window::SetFocus(Widget* widget) {
    if (widget == focus_) return;
    Widget* old = focus_;
    focus_ = widget;
    if (old) old->FocusChanged(false);
    if (widget && focus_ == widget) widget->FocusChanged(true);
}

void Window::MoveFocus(bool backwards) {
    std::vector<Widget*> order;
    for (const std::unique_ptr<Widget>& widget : widgets_)
        if (widget->focusable && widget->visible_ && widget->enabled_) order.push_back(widget.get());
    if (order.empty()) return;
    auto at = std::find(order.begin(), order.end(), focus_);
    size_t index;
    if (at == order.end())
        index = backwards ? order.size() - 1 : 0;
    else
        index = (at - order.begin() + order.size() + (backwards ? -1 : 1)) % order.size();
    SetFocus(order[index]);
}

bool Window::HandleKey(const KeyEvent& event) {
    if (KeyDown(event)) return true;
    if (focus_ && focus_->enabled_ && focus_->KeyDown(event)) return true;
    if (event.key == VK_TAB && !event.ctrl) {
        MoveFocus(event.shift);
        return true;
    }
    return false;
}

void Window::SimulateKey(unsigned key, bool shift, bool ctrl) { HandleKey({key, shift, ctrl, false}); }

void Window::SimulateCharacters(const std::wstring& text) {
    for (wchar_t c : text)
        if (focus_) focus_->Character(c);
}

void Window::UpdateCursor() {
    if (!hwnd_) return;
    POINT point;
    GetCursorPos(&point);
    if (WindowFromPoint(point) == hwnd_) SendMessageW(hwnd_, WM_SETCURSOR, (WPARAM)hwnd_, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
}

unsigned Window::After(int milliseconds, std::function<void()> fn) {
    if (!hwnd_) return 0;
    unsigned id = nextTimer_++;
    timers_[id] = {std::move(fn), false};
    SetTimer(hwnd_, id, milliseconds, nullptr);
    return id;
}

unsigned Window::Every(int milliseconds, std::function<void()> fn) {
    unsigned id = After(milliseconds, std::move(fn));
    if (id) timers_[id].second = true;
    return id;
}

void Window::Cancel(unsigned& timer) {
    if (!timer) return;
    if (hwnd_) KillTimer(hwnd_, timer);
    timers_.erase(timer);
    timer = 0;
}

ComPtr<IDCompositionVisual> Window::AddVideoVisual() {
    ComPtr<IDCompositionVisual> visual;
    if (root_ && SUCCEEDED(Graphics().composition->CreateVisual(&visual)))
        root_->AddVisual(visual.Get(), FALSE, surface_.Get());      // behind the interface
    return visual;
}

void Window::RemoveVideoVisual(IDCompositionVisual* visual) {
    if (root_ && visual) root_->RemoveVisual(visual);
}

void Window::Commit() {
    if (root_) Graphics().composition->Commit();
}

LRESULT Window::HitTest(LPARAM lParam) {
    POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    ScreenToClient(hwnd_, &point);
    float x = point.x / scale_, y = point.y / scale_;
    if (options_.resizeBorder > 0 && !borderless_ && !Maximized()) {
        float edge = options_.resizeBorder;
        bool left = x < edge, right = x >= width_ - edge, top = y < edge, bottom = y >= height_ - edge;
        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
    }
    if (!borderless_ && y < options_.captionHeight && !WidgetAt(x, y)) return HTCAPTION;
    return HTCLIENT;
}

void Window::PointerMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    MouseEvent event;
    event.x = GET_X_LPARAM(lParam) / scale_;
    event.y = GET_Y_LPARAM(lParam) / scale_;
    event.shift = (wParam & MK_SHIFT) != 0;

    // Windows also reports a move when the pointer stays put and the window under it changes.
    if (message == WM_MOUSEMOVE) {
        POINT screen{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ClientToScreen(hwnd_, &screen);
        bool moved = screen.x != lastScreenPointer_.x || screen.y != lastScreenPointer_.y;
        lastScreenPointer_ = screen;
        pointerX_ = event.x;
        pointerY_ = event.y;
        if (!trackingLeave_) {
            TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, hwnd_, 0};
            trackingLeave_ = TrackMouseEvent(&track) != FALSE;
        }
        if (pressed_) {
            Hover(WidgetAt(event.x, event.y) == pressed_ ? pressed_ : nullptr);
            if (moved) pressed_->MouseDrag(event);
        } else {
            Hover(WidgetAt(event.x, event.y));
        }
        if (moved) MouseMoved(event.x, event.y);
        return;
    }

    pointerX_ = event.x;
    pointerY_ = event.y;
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
        // Count clicks ourselves, to tell triple clicks too.
        static DWORD lastTime = 0;
        static POINT lastAt{};
        static int count = 0;
        DWORD now = (DWORD)GetMessageTime();
        POINT at{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        bool again = now - lastTime <= GetDoubleClickTime() &&
                     std::abs(at.x - lastAt.x) <= GetSystemMetrics(SM_CXDOUBLECLK) &&
                     std::abs(at.y - lastAt.y) <= GetSystemMetrics(SM_CYDOUBLECLK);
        count = again ? count % 3 + 1 : 1;
        lastTime = now;
        lastAt = at;
        event.clicks = count;

        HideTooltip();
        Widget* widget = WidgetAt(event.x, event.y);
        if (!widget) {
            DoubleClickedBackground(event);
            return;
        }
        if (!widget->enabled_) return;
        pressed_ = widget;
        SetCapture(hwnd_);
        if (widget->focusable) SetFocus(widget);
        widget->Invalidate();
        if (pressed_ == widget) widget->MouseDown(event);
        return;
    }
    if (message == WM_LBUTTONUP) {
        Widget* widget = pressed_;
        if (!widget) return;
        pressed_ = nullptr;
        ReleaseCapture();
        widget->Invalidate();
        Hover(WidgetAt(event.x, event.y));
        widget->MouseUp(event);          // may close the window: nothing may follow
        return;
    }
    if (message == WM_RBUTTONUP) {
        Widget* widget = WidgetAt(event.x, event.y);
        if (!widget || !widget->enabled_) return;
        HideTooltip();
        if (widget->focusable) SetFocus(widget);
        widget->ContextMenu(event.x, event.y);
    }
}

LRESULT CALLBACK Window::Procedure(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    Window* window = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        window = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        window->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
    }
    if (!window) return DefWindowProcW(hwnd, message, wParam, lParam);
    return window->Message(message, wParam, lParam);
}

LRESULT Window::Message(UINT message, WPARAM wParam, LPARAM lParam) {
    HWND hwnd = hwnd_;
    switch (message) {
        case WM_NCCALCSIZE:
            if (!wParam) break;
            if (IsZoomed(hwnd)) {
                // A maximized window reaches past the screen by its (unseen) frame.
                auto* sizes = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                UINT dpi = GetDpiForWindow(hwnd);
                int frame = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                InflateRect(&sizes->rgrc[0], -frame, -frame);
            }
            return 0;           // the whole window is client area: no system frame
        // Windows must never paint a frame of its own over or around the window's.
        case WM_NCACTIVATE:
            return TRUE;
        case WM_NCPAINT:
            return 0;
        case WM_NCHITTEST:
            return HitTest(lParam);
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
            if (options_.resizeBorder > 0 && !borderless_) {
                info->ptMinTrackSize = {(LONG)(options_.minWidth * scale_), (LONG)(options_.minHeight * scale_)};
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            ValidateRect(hwnd, nullptr);        // composition keeps what was presented
            return 0;
        case WM_SIZE: {
            if (wParam == SIZE_MINIMIZED) return 0;
            int width = LOWORD(lParam), height = HIWORD(lParam);
            if (width == pixelWidth_ && height == pixelHeight_ && wParam != SIZE_MAXIMIZED && wParam != SIZE_RESTORED) return 0;
            bool changed = width != pixelWidth_ || height != pixelHeight_;
            pixelWidth_ = width;
            pixelHeight_ = height;
            width_ = width / scale_;
            height_ = height / scale_;
            if (changed) ResizeSurface();
            fullRedraw_ = true;
            if (shown_) Layout();
            Invalidate();
            if (IsWindowVisible(hwnd)) DrawNow();
            return 0;
        }
        case WM_DPICHANGED: {
            scale_ = HIWORD(wParam) / 96.f;
            for (const std::unique_ptr<Widget>& widget : widgets_) widget->ScaleChanged();
            ScaleChanged();
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            width_ = pixelWidth_ / scale_;
            height_ = pixelHeight_ / scale_;
            ResizeSurface();
            if (shown_) Layout();
            Invalidate();
            return 0;
        }
        case WM_ACTIVATE: {
            bool active = LOWORD(wParam) != WA_INACTIVE;
            if (active != active_) {
                active_ = active;
                HideTooltip();
                if (focus_) focus_->FocusChanged(active);
            }
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                POINT point;
                GetCursorPos(&point);
                ScreenToClient(hwnd, &point);
                Widget* widget = pressed_ ? pressed_ : WidgetAt(point.x / scale_, point.y / scale_);
                const bool usable = widget && widget->enabled_;
                const Cursor cursor = usable ? widget->CursorAt(point.x / scale_, point.y / scale_) : Cursor::Arrow;
                SetCursor(cursor == Cursor::None ? nullptr : LoadCursorW(nullptr, SystemCursor(cursor)));
                return TRUE;
            }
            break;
        case WM_MOUSEMOVE:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
            PointerMessage(message, wParam, lParam);
            return 0;
        case WM_MOUSELEAVE:
            trackingLeave_ = false;
            pointerX_ = pointerY_ = -1;
            if (!pressed_) Hover(nullptr);
            return 0;
        case WM_NCMOUSEMOVE:
            if (!pressed_) Hover(nullptr);
            break;
        case WM_CAPTURECHANGED:
            if (pressed_ && reinterpret_cast<HWND>(lParam) != hwnd) {
                Widget* widget = pressed_;
                pressed_ = nullptr;
                widget->Invalidate();
            }
            return 0;
        case WM_MOUSEWHEEL: {
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &point);
            Wheel(GET_WHEEL_DELTA_WPARAM(wParam), point.x / scale_, point.y / scale_);
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            KeyEvent event{(unsigned)wParam, IsShiftDown(), IsCtrlDown(), (lParam & (1 << 30)) != 0};
            if (HandleKey(event)) return 0;
            break;
        }
        case WM_CHAR:
            if (focus_ && focus_->enabled_) focus_->Character((wchar_t)wParam);
            return 0;
        case WM_TIMER: {
            auto found = timers_.find((unsigned)wParam);
            if (found == timers_.end()) {
                KillTimer(hwnd, wParam);
                return 0;
            }
            std::function<void()> fn = found->second.first;
            if (!found->second.second) {
                KillTimer(hwnd, wParam);
                timers_.erase(found);
            }
            fn();
            return 0;
        }
        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wParam);
            UINT length = DragQueryFileW(drop, 0, nullptr, 0);
            std::wstring path(length, L'\0');
            DragQueryFileW(drop, 0, path.data(), length + 1);
            DragFinish(drop);
            if (!path.empty()) FileDropped(path);
            return 0;
        }
        case WM_CLOSE:
            if (CanClose()) Destroy();
            return 0;
        case WM_DESTROY:
            timers_.clear();
            Destroyed();
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            g_windows.erase(std::remove(g_windows.begin(), g_windows.end(), this), g_windows.end());
            target_.Reset();
            root_.Reset();
            surface_.Reset();
            picture_.Reset();
            context_.Reset();
            chain_.Reset();
            if (frameReady_) CloseHandle(frameReady_);
            frameReady_ = nullptr;
            hwnd_ = nullptr;
            break;
        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

}  // namespace ui
