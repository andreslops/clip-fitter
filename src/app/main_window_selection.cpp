// The selection: which frames the copy starts and ends on, how they are chosen and previewed.
#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cwchar>

#include "app/main_window.h"
#include "media/converter.h"

namespace app {
namespace {

constexpr float kLine = 16, kFieldHeight = 26, kStepHeight = 20;
constexpr float kFrameFieldWidth = 80, kTimeFieldWidth = 104;
const wchar_t* const kStepNames[6] = {L"-1s", L"-10", L"-1", L"+1", L"+10", L"+1s"};
const Step kSteps[6] = {{0, -1}, {-10, 0}, {-1, 0}, {1, 0}, {10, 0}, {0, 1}};

}  // namespace

void MainWindow::BuildCards() {
    for (int side = 0; side < 2; ++side) {
        Card& card = cards_[side];
        const ui::Color accent = side == 0 ? ui::palette::Start : ui::palette::End;
        card.box = Add<ui::AsciiBox>(side == 0 ? L"START" : L"END", accent);
        card.preview = Add<PreviewView>(side, accent);
        card.preview->onPick = [this, side] { active_ = side; };

        const ui::Font field{ui::kBodySize};
        card.frameLabel = Add<ui::Label>(L"frame", ui::palette::Label, field);
        card.frameField = Add<ui::TextField>();
        card.timeLabel = Add<ui::Label>(side == 0 ? L"starts at" : L"ends at", ui::palette::Label, field);
        card.timeField = Add<ui::TextField>();
        card.unitLabel = Add<ui::Label>(L"s", ui::palette::Label, field);
        for (const bool time : {false, true}) {
            ui::TextField* box = time ? card.timeField : card.frameField;
            box->onChange = [this, side, time] { Typing(side, time); };
            box->onFocus = [this, side, time](bool focused) {
                if (focused) active_ = side;
                else Commit(side, time);
            };
            box->onKey = [this, side, time](const ui::KeyEvent& event) { return FieldKey(side, time, event); };
        }
        for (int i = 0; i < 6; ++i) {
            card.steps[i] = Add<ui::TextButton>(kStepNames[i]);
            card.steps[i]->onClick = [this, side, i] { StepBy(side, kSteps[i]); };
        }
    }
}

void MainWindow::BuildSelection() {
    trimBox_ = Add<ui::AsciiBox>(L"TRIM");
    selectionText_ = Add<ui::Label>(L"no selection", ui::palette::Text);
    timeline_ = Add<ui::Timeline>();
    timeline_->onPress = [this](double fraction) { TimelinePressed(fraction); };
    timeline_->onDrag = [this](double fraction) { TimelineDragged(fraction); };
}

void MainWindow::LayOutCard(int side, const ui::Rect& area) {
    Card& card = cards_[side];
    const float scale = Scale();
    card.box->SetBounds(area);
    const float x = area.x + side_, top = area.y + top_;
    card.preview->SetBounds({x, top, previewWidth_, previewHeight_});
    card.preview->Place();

    // "frame [...]   starts at [...] s", centred.
    const float frame = std::ceil(card.frameLabel->Width(scale));
    const float time = std::ceil(card.timeLabel->Width(scale));
    const float unit = std::ceil(card.unitLabel->Width(scale));
    const float total = frame + 8 + kFrameFieldWidth + 18 + time + 8 + kTimeFieldWidth + 6 + unit;
    float at = std::floor(x + (previewWidth_ - total) / 2 + 0.5f);
    float y = top + previewHeight_ + 10;
    card.frameLabel->SetBounds({at, y + 5, frame, kLine});
    at += frame + 8;
    card.frameField->SetBounds({at, y, kFrameFieldWidth, kFieldHeight});
    at += kFrameFieldWidth + 18;
    card.timeLabel->SetBounds({at, y + 5, time, kLine});
    at += time + 8;
    card.timeField->SetBounds({at, y, kTimeFieldWidth, kFieldHeight});
    at += kTimeFieldWidth + 6;
    card.unitLabel->SetBounds({at, y + 5, unit, kLine});

    // The step buttons, 2 apart, centred.
    float widths[6], sum = 12;
    for (int i = 0; i < 6; ++i) sum += widths[i] = std::ceil(card.steps[i]->Width(scale));
    at = std::floor(x + (previewWidth_ - sum) / 2 + 0.5f) + 1;
    y += kFieldHeight + 6;
    for (int i = 0; i < 6; ++i) {
        card.steps[i]->SetBounds({at, y, widths[i], kStepHeight});
        at += widths[i] + 2;
    }
}

// ---- choosing frames

// Moves one end of the selection; the other end follows if they would cross.
void MainWindow::SetFrame(int side, int frame) {
    if (!video_) return;
    frame = video_->Clamp(frame);
    frames_[side] = frame;
    const bool crossed = frames_[0] > frames_[1];
    if (crossed) frames_[1 - side] = frame;
    Refresh(side);
    if (crossed) Refresh(1 - side);
}

// Fills in a card's fields and preview, and the timeline, from the selection.
void MainWindow::Refresh(int side) {
    const int frame = frames_[side];
    const double time = side == 0 ? video_->StartTime(frame) : video_->EndTime(frame);
    Card& card = cards_[side];
    card.shownFrame = std::to_wstring(frame + 1);
    card.frameField->SetText(card.shownFrame);
    card.shownTime = core::Format(L"%.3f", time);
    card.timeField->SetText(card.shownTime);
    ShowPreview(side, frame);
    timeline_->Show(video_->StartTime(frames_[0]) / video_->duration, video_->EndTime(frames_[1]) / video_->duration);
    UpdateEstimate();
}

// The frame typed in a field, or nothing while it is not a new, usable number.
std::optional<int> MainWindow::Parse(int side, bool time) const {
    const Card& card = cards_[side];
    std::wstring text = core::Trim((time ? card.timeField : card.frameField)->Text());
    std::replace(text.begin(), text.end(), L',', L'.');
    if (!video_ || text.empty() || (time ? card.shownTime : card.shownFrame) == text) return std::nullopt;
    wchar_t* end = nullptr;
    if (!time) {
        errno = 0;
        const long long number = std::wcstoll(text.c_str(), &end, 10);
        if (*end != 0 || errno == ERANGE || number < INT_MIN || number > INT_MAX) return std::nullopt;
        return video_->Clamp((int)std::max(0LL, number - 1));
    }
    const double seconds = std::wcstod(text.c_str(), &end);
    if (*end != 0 || !std::isfinite(seconds)) return std::nullopt;
    return video_->Clamp(side == 0 ? video_->FrameAtStart(seconds) : video_->FrameAtEnd(seconds));
}

// Previews what is being typed without moving the selection until Enter.
void MainWindow::Typing(int side, bool time) {
    const std::optional<int> frame = Parse(side, time);
    if (!frame) return;
    ShowPreview(side, *frame);
    Say(core::Format(L"preview: the copy would %ls on frame %d. Press Enter to apply.", side == 0 ? L"start" : L"end",
                     *frame + 1));
}

void MainWindow::Commit(int side, bool time) {
    if (!video_ || Busy()) return;
    if (const std::optional<int> frame = Parse(side, time)) {
        SetFrame(side, *frame);
        Say(L"ready");
    } else {
        Refresh(side);          // put back the text for the current frame
    }
}

// Applies anything typed in the frame and time fields but not confirmed yet.
void MainWindow::ApplyTypedFields() {
    for (int side = 0; side < 2; ++side)
        for (const bool time : {false, true})
            if (const std::optional<int> frame = Parse(side, time)) SetFrame(side, *frame);
}

void MainWindow::StepBy(int side, Step step) {
    if (!video_ || Busy()) return;
    active_ = side;
    const int amount = step.frames + step.seconds * (int)std::nearbyint(video_->fps);
    SetFrame(side, frames_[side] + amount);
}

bool MainWindow::FieldKey(int side, bool time, const ui::KeyEvent& event) {
    Card& card = cards_[side];
    ui::TextField* field = time ? card.timeField : card.frameField;
    switch (event.key) {
        case VK_RETURN:
            Commit(side, time);
            field->SelectAll();
            return true;
        case VK_UP:
        case VK_DOWN:
            StepBy(side, {event.key == VK_UP ? 1 : -1, 0});
            return true;
        case VK_LEFT:
        case VK_RIGHT:
            // With nothing half typed, the arrows step frames; otherwise they move the cursor.
            active_ = side;
            if ((time ? card.shownTime : card.shownFrame) != core::Trim(field->Text())) return false;
            StepBy(side, {event.key == VK_RIGHT ? 1 : -1, 0});
            return true;
        default:
            return false;
    }
}

// ---- timeline

void MainWindow::TimelinePressed(double fraction) {
    if (!video_ || Busy()) return;
    // The nearer handle; when they overlap, the side of the click decides.
    const double first = video_->StartTime(frames_[0]) / video_->duration;
    const double last = video_->EndTime(frames_[1]) / video_->duration;
    if (std::fabs(timeline_->XOf(first) - timeline_->XOf(last)) < 2)
        dragging_ = fraction < first ? 0 : 1;
    else
        dragging_ = std::fabs(fraction - first) <= std::fabs(fraction - last) ? 0 : 1;
    active_ = dragging_;
    TimelineDragged(fraction);
}

void MainWindow::TimelineDragged(double fraction) {
    if (dragging_ < 0 || !video_ || Busy()) return;
    const double time = fraction * video_->duration;
    SetFrame(dragging_, dragging_ == 0 ? video_->FrameAtStart(time) : video_->FrameAtEnd(time));
}

// ---- previews

void MainWindow::StartPreviews() {
    StopPreviews();
    if (!video_) return;
    const float scale = Scale();
    const RECT fit = media::FitInside(video_->width, video_->height, video_->rotation,
                                      (int)std::lround(previewWidth_ * scale), (int)std::lround(previewHeight_ * scale));
    previews_ = std::make_unique<media::PreviewEngine>(video_, fit.right - fit.left, fit.bottom - fit.top,
                                                       [this](int side) { cards_[side].preview->FrameArrived(); });
    previews_->SetQuiet(encoding_ != nullptr);
    for (Card& card : cards_) card.preview->SetEngine(previews_.get());
}

void MainWindow::StopPreviews() {
    for (Card& card : cards_)
        if (card.preview) card.preview->SetEngine(nullptr);
    previews_.reset();
}

void MainWindow::ShowPreview(int side, int frame) {
    if (!previews_ || !video_) return;
    cards_[side].preview->ShowFrame(frame, core::Format(L"frame %d @ %.3fs", frame + 1, video_->StartTime(frame)));
}

}  // namespace app
