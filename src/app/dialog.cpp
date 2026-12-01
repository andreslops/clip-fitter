#include "app/dialog.h"

#include <algorithm>
#include <cmath>

#include "ui/text_field.h"
#include "ui/widgets.h"
#include "ui/window.h"

namespace app {
namespace {

constexpr float kCaption = 52;                  // the strip with the title, which moves the box
constexpr float kPadding = 24, kTextTop = 57, kButtonHeight = 34;
constexpr float kMaxTextWidth = 620, kMaxTextHeight = 420, kMinTextWidth = 320;
constexpr float kWidthWithOption = 440;         // room for the tick box beside the buttons

// What a box shows.
struct Contents {
    std::wstring title, message;
    const wchar_t* yes = L"OK";
    const wchar_t* no = nullptr;            // null: there is only one button
    const wchar_t* option = nullptr;        // a tick box beside the buttons, if not null
    bool* ticked = nullptr;                 // its state, which the user can change
};

// The message: wrapped, scrolled if long, and selectable so that it can be copied.
class MessageText : public ui::Widget {
public:
    explicit MessageText(const std::wstring& text) : text_(text) {
        cursor = ui::Cursor::IBeam;
        focusable = true;
        ui::Graphics().write->CreateTextLayout(text_.c_str(), (UINT32)text_.size(), ui::Format({ui::kBodySize}),
                                               kMaxTextWidth, 100000, &layout_);
        layout_->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
    }

    // The size it would like: as wide as the longest line, within limits.
    D2D1_SIZE_F Measure() {
        DWRITE_TEXT_METRICS metrics{};
        layout_->GetMetrics(&metrics);
        float width = std::clamp(std::ceil(metrics.widthIncludingTrailingWhitespace) + 4, kMinTextWidth, kMaxTextWidth);
        layout_->SetMaxWidth(width - 4);
        layout_->GetMetrics(&metrics);
        height_ = std::ceil(metrics.height);
        return {width, std::min(kMaxTextHeight, height_)};
    }

    void Scroll(float by) {
        float next = std::clamp(scroll_ + by, 0.f, std::max(0.f, height_ - Bounds().h));
        if (next == scroll_) return;
        scroll_ = next;
        Invalidate();
    }

    void Paint(ui::Painter& painter) override {
        const ui::Rect& r = Bounds();
        painter.PushClip(r);
        if (anchor_ != caret_) {
            UINT32 start = std::min(anchor_, caret_), length = std::max(anchor_, caret_) - start, count = 0;
            DWRITE_HIT_TEST_METRICS boxes[64];
            if (SUCCEEDED(layout_->HitTestTextRange(start, length, r.x + 2, r.y - scroll_, boxes, 64, &count))) {
                const ui::Color highlight = ui::Rgb(0xffffff, 0.2f);
                for (UINT32 i = 0; i < count; ++i)
                    painter.Fill({boxes[i].left, boxes[i].top, boxes[i].width, boxes[i].height}, highlight);
            }
        }
        painter.Context()->DrawTextLayout(D2D1::Point2F(r.x + 2, r.y - scroll_), layout_.Get(), painter.Brush(ui::palette::Dim));
        painter.PopClip();
    }

    void MouseDown(const ui::MouseEvent& event) override {
        anchor_ = caret_ = PositionAt(event);
        Invalidate();
    }

    void MouseDrag(const ui::MouseEvent& event) override {
        caret_ = PositionAt(event);
        Invalidate();
    }

    // Ctrl+C copies the selected part, or the whole message.
    void Copy(HWND window) const {
        UINT32 start = std::min(anchor_, caret_), length = std::max(anchor_, caret_) - start;
        ui::SetClipboardText(window, length ? text_.substr(start, length) : text_);
    }

private:
    UINT32 PositionAt(const ui::MouseEvent& event) const {
        BOOL trailing = FALSE, inside = FALSE;
        DWRITE_HIT_TEST_METRICS metrics{};
        layout_->HitTestPoint(event.x - Bounds().x - 2, event.y - Bounds().y + scroll_, &trailing, &inside, &metrics);
        return std::min((UINT32)text_.size(), metrics.textPosition + (trailing ? metrics.length : 0));
    }

    std::wstring text_;
    ui::ComPtr<IDWriteTextLayout> layout_;
    float height_ = 0, scroll_ = 0;
    UINT32 anchor_ = 0, caret_ = 0;
};

class Dialog : public ui::Window {
public:
    bool Run(HWND owner, const Contents& contents) {
        title_ = contents.title;
        const std::wstring& message = contents.message;

        ui::WindowOptions options;
        options.title = title_;
        options.owner = owner;
        options.captionHeight = kCaption;

        // Measure first, then open in the middle of the owner or of the screen.
        auto text = std::make_unique<MessageText>(message);
        D2D1_SIZE_F size = text->Measure();
        const float titleWidth = std::ceil(ui::TextWidth(title_, kTitle));
        float width = std::max(size.width, titleWidth) + 2 * kPadding;
        if (contents.option) width = std::max(width, kWidthWithOption);
        float height = kTextTop + size.height + 20 + kButtonHeight + 19;

        RECT around;
        if (owner)
            GetWindowRect(owner, &around);
        else
            around = ui::WorkAreaOf(nullptr);
        UINT dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
        int pixelWidth = (int)(width * dpi / 96), pixelHeight = (int)(height * dpi / 96);
        int left = (around.left + around.right - pixelWidth) / 2;
        int top = (around.top + around.bottom - pixelHeight) / 2;
        if (!Create(options, width, height, left, top)) {
            MessageBoxW(owner, message.c_str(), title_.c_str(), contents.no ? MB_YESNO : MB_OK);
            return false;
        }

        message_ = Add<MessageText>(message);
        message_->Measure();
        message_->SetBounds({kPadding - 2, kTextTop, size.width, size.height});
        float buttonTop = height - 19 - kButtonHeight;
        float right = width - kPadding;
        auto button = [&](const wchar_t* label, ui::TextButton::Style style, bool result) {
            auto* made = Add<ui::TextButton>(label, style);
            float w = std::max(made->Width(), 72.f);
            made->SetBounds({right - w, buttonTop, w, kButtonHeight});
            right -= w + 12;
            made->onClick = [this, result] { Answer(result); };
        };
        button(contents.yes, ui::TextButton::Style::Main, true);
        if (contents.no) button(contents.no, ui::TextButton::Style::Link, false);
        if (contents.option) {
            auto* option = Add<ui::CheckBox>(contents.option);
            option->compact = true;
            option->SetChecked(*contents.ticked);
            option->onToggle = [ticked = contents.ticked](bool on) { *ticked = on; };
            option->SetBounds({kPadding, buttonTop, option->Width(), kButtonHeight});
        }

        BOOL disabled = FALSE;
        if (owner) {
            disabled = !IsWindowEnabled(owner);
            EnableWindow(owner, FALSE);
        }
        Show();
        ui::RunLoop([this] { return !Alive(); });
        if (owner && !disabled) {
            EnableWindow(owner, TRUE);
            if (!ui::TestPlacement().neverActivate) SetForegroundWindow(owner);
        }
        return answer_;
    }

protected:
    void PaintBackground(ui::Painter& painter) override {
        painter.Fill({0, 0, Width(), Height()}, ui::palette::Black);
        painter.Text(title_, kTitle, kPadding, 20, ui::palette::Title);
    }

    bool KeyDown(const ui::KeyEvent& event) override {
        if (event.key == VK_RETURN) Answer(true);
        else if (event.key == VK_ESCAPE) Answer(false);
        else if (event.key == 'C' && event.ctrl) message_->Copy(Handle());
        else return false;
        return true;
    }

    void Wheel(int delta, float, float) override { message_->Scroll(-delta / 120.f * 48); }

private:
    void Answer(bool answer) {
        answer_ = answer;
        Destroy();
    }

    const ui::Font kTitle{ui::kHeadingSize, DWRITE_FONT_WEIGHT_SEMI_BOLD};
    std::wstring title_;
    MessageText* message_ = nullptr;
    bool answer_ = false;
};

}  // namespace

void ShowError(HWND owner, const std::wstring& title, const std::wstring& message) {
    Dialog().Run(owner, {title, message});
}

bool Ask(HWND owner, const std::wstring& title, const std::wstring& message) {
    return Dialog().Run(owner, {title, message, L"Yes", L"No"});
}

bool AskToUpdate(HWND owner, const std::wstring& message, bool& autoUpdate) {
    return Dialog().Run(owner,
                        {L"Update available", message, L"Update and restart", L"Not now", L"Auto-update", &autoUpdate});
}

}  // namespace app
