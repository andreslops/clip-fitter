#include "ui/text_field.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwctype>

#include "ui/window.h"

namespace ui {
namespace {

const Font kField{kFieldSize, false, Spacing::Display};
constexpr float kTextLeft = 6;          // from the left edge of the box to the text
constexpr float kBaseline = 18;         // from the top of the box

std::wstring ClipboardText(HWND window) {
    std::wstring text;
    if (!OpenClipboard(window)) return text;
    if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
        if (const wchar_t* locked = static_cast<const wchar_t*>(GlobalLock(data))) {
            text = locked;
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return text;
}

}  // namespace

void SetClipboardText(HWND window, const std::wstring& text) {
    if (!OpenClipboard(window)) return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(memory), text.c_str(), bytes);
        GlobalUnlock(memory);
        if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
    }
    CloseClipboard();
}

TextField::TextField() {
    cursor = Cursor::IBeam;
    focusable = true;
}

void TextField::SetText(const std::wstring& text) {
    if (text == text_) return;
    text_ = text;
    caret_ = anchor_ = 0;
    scroll_ = 0;
    typing_ = false;
    undo_.clear();
    redo_.clear();
    Changed();
}

void TextField::SelectAll() {
    anchor_ = 0;
    caret_ = text_.size();
    ScrollToCaret();
    Invalidate();
}

Rect TextField::Content() const {
    const Rect& r = Bounds();
    return {r.x + 4, r.y + 3, r.w - 8, r.h - 6};
}

ComPtr<IDWriteTextLayout> TextField::MakeLayout() const {
    ComPtr<IDWriteTextLayout> layout = Layout(text_, kField, window_ ? window_->Scale() : 1);
    return layout;
}

float TextField::XOf(size_t position) const {
    float x = 0, y = 0;
    DWRITE_HIT_TEST_METRICS metrics{};
    MakeLayout()->HitTestTextPosition((UINT32)position, FALSE, &x, &y, &metrics);
    return x;
}

size_t TextField::PositionAt(float x) const {
    BOOL trailing = FALSE, inside = FALSE;
    DWRITE_HIT_TEST_METRICS metrics{};
    MakeLayout()->HitTestPoint(x - (Bounds().x + kTextLeft) + scroll_, 1, &trailing, &inside, &metrics);
    size_t position = metrics.textPosition + (trailing ? metrics.length : 0);
    return std::min(position, text_.size());
}

// The next start of a word from `from`, going left (-1) or right (+1).
size_t TextField::Word(size_t from, int direction) const {
    auto kind = [this](size_t i) { return iswspace(text_[i]) ? 0 : iswalnum(text_[i]) ? 1 : 2; };
    size_t i = from;
    if (direction < 0) {
        while (i > 0 && iswspace(text_[i - 1])) --i;
        if (i > 0) {
            int k = kind(i - 1);
            while (i > 0 && kind(i - 1) == k) --i;
        }
    } else {
        if (i < text_.size()) {
            int k = kind(i);
            while (i < text_.size() && kind(i) == k) ++i;
        }
        while (i < text_.size() && iswspace(text_[i])) ++i;
    }
    return i;
}

void TextField::MoveTo(size_t position, bool extend) {
    caret_ = std::min(position, text_.size());
    if (!extend) anchor_ = caret_;
    typing_ = false;
    ShowCaret();
    ScrollToCaret();
    Invalidate();
}

void TextField::Replace(const std::wstring& with, bool typing) {
    // Consecutive typing is undone in one go.
    if (!(typing && typing_ && !Selected())) undo_.push_back({text_, caret_, anchor_});
    if (undo_.size() > 100) undo_.erase(undo_.begin());
    redo_.clear();
    size_t start = SelectionStart();
    text_.replace(start, SelectionEnd() - start, with);
    caret_ = anchor_ = start + with.size();
    typing_ = typing;
    Changed();
}

void TextField::Changed() {
    ShowCaret();
    ScrollToCaret();
    Invalidate();
    if (onChange) onChange();
}

void TextField::ShowCaret() {
    caretOn_ = true;
    if (!window_) return;
    window_->Cancel(blink_);
    UINT time = GetCaretBlinkTime();
    if (Focused() && time && time != INFINITE) {
        blink_ = window_->Every(time, [this] {
            caretOn_ = !caretOn_;
            Invalidate();
        });
    }
}

void TextField::ScrollToCaret() {
    float room = Bounds().w - kTextLeft * 2;
    if (room <= 0) return;
    float caret = XOf(caret_);
    float width = XOf(text_.size());
    if (caret - scroll_ > room) scroll_ = caret - room;
    if (caret < scroll_) scroll_ = caret;
    scroll_ = std::max(0.f, std::min(scroll_, std::max(0.f, width - room)));
}

void TextField::Copy() const {
    if (Selected()) SetClipboardText(window_->Handle(), text_.substr(SelectionStart(), SelectionEnd() - SelectionStart()));
}

void TextField::Cut() {
    if (!Selected()) return;
    Copy();
    Replace(L"", false);
}

void TextField::Paste() {
    std::wstring text = ClipboardText(window_->Handle());
    text = text.substr(0, text.find_first_of(L"\r\n"));
    std::replace(text.begin(), text.end(), L'\t', L' ');
    if (!text.empty()) Replace(text, false);
}

void TextField::Undo(std::vector<State>& from, std::vector<State>& to) {
    if (from.empty()) return;
    to.push_back({text_, caret_, anchor_});
    State state = from.back();
    from.pop_back();
    text_ = state.text;
    caret_ = state.caret;
    anchor_ = state.anchor;
    typing_ = false;
    Changed();
}

void TextField::Paint(Painter& painter) {
    const Rect& r = Bounds();
    Color border = !Enabled() ? palette::Disabled : Focused() ? palette::Accent : Hovered() ? palette::Label : palette::FieldBorder;
    if (Enabled()) painter.FillRounded(r, 2, palette::Field);
    painter.Border(r, border, 1, 2);

    Rect content = Content();
    painter.PushClip(content);
    float x = r.x + kTextLeft - scroll_;
    float top = r.y + kBaseline - std::floor(CellOf(kField).baseline + 0.5f);
    if (Focused() && Selected()) {
        float from = XOf(SelectionStart()), to = XOf(SelectionEnd());
        Color highlight = palette::Accent;
        highlight.a = 0.45f;
        painter.Fill({x + from, content.y + 1, to - from, content.h - 2}, highlight);
    }
    if (!text_.empty()) painter.Text(text_, kField, x, top, Enabled() ? palette::Text : palette::Disabled);
    if (Focused() && caretOn_)
        painter.Fill({std::floor(x + XOf(caret_)), content.y + 1, 1, content.h - 2}, palette::Accent);
    painter.PopClip();
}

void TextField::MouseDown(const MouseEvent& event) {
    size_t position = PositionAt(event.x);
    if (event.clicks == 3) {
        SelectAll();
    } else if (event.clicks == 2) {
        // The word under the pointer.
        size_t start = position, end = position;
        while (start > 0 && !iswspace(text_[start - 1]) && !wcschr(L"\\/.", text_[start - 1])) --start;
        while (end < text_.size() && !iswspace(text_[end]) && !wcschr(L"\\/.", text_[end])) ++end;
        anchor_ = start;
        MoveTo(end, true);
    } else {
        MoveTo(position, event.shift);
    }
}

void TextField::MouseDrag(const MouseEvent& event) { MoveTo(PositionAt(event.x), true); }

bool TextField::KeyDown(const KeyEvent& event) {
    if (onKey && onKey(event)) return true;
    switch (event.key) {
        case VK_LEFT:
            if (Selected() && !event.shift) MoveTo(SelectionStart(), false);
            else if (caret_ > 0) MoveTo(event.ctrl ? Word(caret_, -1) : caret_ - 1, event.shift);
            else MoveTo(0, event.shift);
            return true;
        case VK_RIGHT:
            if (Selected() && !event.shift) MoveTo(SelectionEnd(), false);
            else MoveTo(event.ctrl ? Word(caret_, 1) : caret_ + 1, event.shift);
            return true;
        case VK_HOME: MoveTo(0, event.shift); return true;
        case VK_END: MoveTo(text_.size(), event.shift); return true;
        case VK_BACK:
            if (!Selected()) {
                if (caret_ == 0) return true;
                anchor_ = event.ctrl ? Word(caret_, -1) : caret_ - 1;
            }
            Replace(L"", false);
            return true;
        case VK_DELETE:
            if (event.shift) {
                Cut();
                return true;
            }
            if (!Selected()) {
                if (caret_ >= text_.size()) return true;
                anchor_ = event.ctrl ? Word(caret_, 1) : caret_ + 1;
            }
            Replace(L"", false);
            return true;
        case VK_INSERT:
            if (event.ctrl) Copy();
            else if (event.shift) Paste();
            return true;
        default: break;
    }
    if (!event.ctrl) return false;
    switch (event.key) {
        case 'A': SelectAll(); return true;
        case 'C': Copy(); return true;
        case 'X': Cut(); return true;
        case 'V': Paste(); return true;
        case 'Z': Undo(undo_, redo_); return true;
        case 'Y': Undo(redo_, undo_); return true;
        default: return false;
    }
}

void TextField::Character(wchar_t c) {
    if (c < 32 || c == 127) return;     // control characters arrive as keys
    Replace(std::wstring(1, c), true);
    if (onTyped) onTyped();
}

void TextField::ContextMenu(float, float) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, Selected() ? MF_STRING : MF_STRING | MF_GRAYED, 1, L"Cut");
    AppendMenuW(menu, Selected() ? MF_STRING : MF_STRING | MF_GRAYED, 2, L"Copy");
    AppendMenuW(menu, IsClipboardFormatAvailable(CF_UNICODETEXT) ? MF_STRING : MF_STRING | MF_GRAYED, 3, L"Paste");
    POINT point;
    GetCursorPos(&point);
    int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window_->Handle(), nullptr);
    DestroyMenu(menu);
    if (chosen == 1) Cut();
    if (chosen == 2) Copy();
    if (chosen == 3) Paste();
}

void TextField::FocusChanged(bool focused) {
    if (focused) {
        ShowCaret();
    } else {
        if (window_) window_->Cancel(blink_);
        caretOn_ = false;
        typing_ = false;
    }
    Invalidate();
    if (onFocus) onFocus(focused);
}

}  // namespace ui
