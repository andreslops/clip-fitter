#pragma once
#include <string>

#include "ui/gfx.h"

namespace ui {

class Window;

enum class Cursor {
    Arrow, Hand, IBeam, None,
    Move,                           // all four ways
    SizeAcross, SizeDown,           // resizing left-right, up-down
    SizeFalling, SizeRising,        // resizing along a diagonal: like "\", like "/"
};

struct MouseEvent {
    float x = 0, y = 0;         // window coordinates, in device-independent pixels
    int clicks = 1;             // 2 for the second press of a double-click
    bool shift = false;
};

struct KeyEvent {
    unsigned key = 0;           // virtual key code
    bool shift = false, ctrl = false;
    bool repeat = false;
};

// Something in a window: it draws itself and reacts to the mouse and keyboard. A window keeps
// its widgets in a list, back to front, and places them itself.
class Widget {
public:
    virtual ~Widget() = default;

    const Rect& Bounds() const { return bounds_; }
    void SetBounds(const Rect& bounds);
    // Where this widget draws; larger than its bounds if it glows or casts a shadow.
    virtual Rect PaintBounds() const { return bounds_; }
    // If not empty, drawing and the mouse are limited to this (for scrolled lists).
    void SetClip(const Rect& clip);
    const Rect& Clip() const { return clip_; }

    bool Visible() const { return visible_; }
    void SetVisible(bool visible);
    bool Enabled() const { return enabled_; }
    void SetEnabled(bool enabled);

    bool Hovered() const;
    bool Pressed() const;
    bool Focused() const;
    void Invalidate();

    Cursor cursor = Cursor::Arrow;
    std::wstring tooltip;
    bool tooltipWhenDisabled = false;
    bool hittable = true;           // false for decoration the mouse goes through
    bool focusable = false;

    virtual void Paint(Painter& painter) {}
    // The cursor with the pointer at (x, y).
    virtual Cursor CursorAt(float x, float y) const { return cursor; }
    virtual void MouseDown(const MouseEvent& event) {}
    virtual void MouseDrag(const MouseEvent& event) {}     // moved while pressed
    virtual void MouseUp(const MouseEvent& event) {}
    virtual bool KeyDown(const KeyEvent& event) { return false; }
    virtual void Character(wchar_t c) {}
    virtual void ContextMenu(float x, float y) {}
    virtual void FocusChanged(bool focused) { Invalidate(); }
    virtual void EnabledChanged() {}
    // The window's pixels per DIP changed, or the widget was just added.
    virtual void ScaleChanged() {}

protected:
    Window* window_ = nullptr;

private:
    friend class Window;
    Rect bounds_, clip_;
    bool visible_ = true, enabled_ = true;
};

}  // namespace ui
