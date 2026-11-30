#pragma once
#include <functional>
#include <string>
#include <vector>

#include "ui/gfx.h"
#include "ui/view.h"

namespace ui {

void SetClipboardText(HWND window, const std::wstring& text);

// A one-line text box: caret, selection, clipboard, undo and the usual keys.
class TextField : public Widget {
public:
    TextField();

    std::function<void()> onChange;             // the text changed, for whatever reason
    std::function<void()> onTyped;              // the user typed a character
    std::function<void(bool)> onFocus;          // got or lost the keyboard
    std::function<bool(const KeyEvent&)> onKey; // first look at keys; true = handled

    const std::wstring& Text() const { return text_; }
    void SetText(const std::wstring& text);
    void SelectAll();

    static constexpr float kHeight = 26;

    void Paint(Painter& painter) override;
    void MouseDown(const MouseEvent& event) override;
    void MouseDrag(const MouseEvent& event) override;
    bool KeyDown(const KeyEvent& event) override;
    void Character(wchar_t c) override;
    void ContextMenu(float x, float y) override;
    void FocusChanged(bool focused) override;

private:
    struct State {
        std::wstring text;
        size_t caret, anchor;
    };

    Rect Content() const;
    ComPtr<IDWriteTextLayout> MakeLayout() const;
    float XOf(size_t position) const;       // within the text, before scrolling
    size_t PositionAt(float x) const;
    size_t Word(size_t from, int direction) const;
    void MoveTo(size_t position, bool extend);
    void Replace(const std::wstring& with, bool typing);
    void Changed();
    void ShowCaret();
    void ScrollToCaret();
    void Copy() const;
    void Cut();
    void Paste();
    void Undo(std::vector<State>& from, std::vector<State>& to);
    bool Selected() const { return caret_ != anchor_; }
    size_t SelectionStart() const { return caret_ < anchor_ ? caret_ : anchor_; }
    size_t SelectionEnd() const { return caret_ < anchor_ ? anchor_ : caret_; }

    std::wstring text_;
    size_t caret_ = 0, anchor_ = 0;
    float scroll_ = 0;
    bool caretOn_ = false, typing_ = false;
    unsigned blink_ = 0;
    std::vector<State> undo_, redo_;
};

}  // namespace ui
