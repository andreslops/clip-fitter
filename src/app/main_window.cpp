#include "app/main_window.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>

#include "app/dialog.h"
#include "app/file_dialogs.h"
#include "app/player_window.h"
#include "core/settings.h"
#include "core/shell_menu.h"
#include "media/preview_engine.h"

namespace app {
namespace {

// The layout, in DIPs: a header, the START and END columns side by side, the CROP row, the trim
// bar, the AUDIO and OUTPUT columns, and a status line. The columns share the width; the previews take
// the height that is left, up to 16:9.
constexpr float kMargin = 40, kColumnGap = 32;
constexpr float kDefaultWidth = 1072, kDefaultHeight = 820;
constexpr float kMinWidth = 1000, kMinHeight = 732;
constexpr float kRowUnderPreview = 456;         // the narrowest that fits the fields and step buttons
constexpr float kMinPreviewHeight = 150;
constexpr float kHeaderBottom = 78, kInfoTop = 82, kCardsTop = 122;
constexpr float kHeightButPreview = 550;        // the window's height without its previews
constexpr float kTextHeight = 18;
constexpr int kResizeBorder = 6;

float ScaleAt(const RECT& area) {
    const POINT centre{(area.left + area.right) / 2, (area.top + area.bottom) / 2};
    UINT x = 96, y = 96;
    GetDpiForMonitor(MonitorFromPoint(centre, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &x, &y);
    return x / 96.f;
}

// Where the window was when it last closed, if that is still on a screen: moved and cut down
// so that it fits that screen's work area.
std::optional<core::WindowPlace> SavedPlace() {
    if (ui::TestPlacement().workArea) return std::nullopt;
    std::optional<core::WindowPlace> place = core::Settings::Load().window;
    if (!place) return std::nullopt;
    RECT rect{place->left, place->top, place->left + place->width, place->top + place->height};
    MONITORINFO monitor{sizeof monitor};
    if (!GetMonitorInfoW(MonitorFromRect(&rect, MONITOR_DEFAULTTONULL), &monitor)) return std::nullopt;
    const RECT& work = monitor.rcWork;
    const float scale = ScaleAt(rect);
    const int workWidth = work.right - work.left, workHeight = work.bottom - work.top;
    place->width = std::clamp(place->width, std::min((int)(kMinWidth * scale), workWidth), workWidth);
    place->height = std::clamp(place->height, std::min((int)(kMinHeight * scale), workHeight), workHeight);
    place->left = std::clamp(place->left, (int)work.left, (int)work.right - place->width);
    place->top = std::clamp(place->top, (int)work.top, (int)work.bottom - place->height);
    return place;
}

std::wstring SystemMessage(DWORD error) {
    wchar_t* text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                   error, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    std::wstring message = text ? core::Trim(text) : core::Format(L"error %lu", error);
    LocalFree(text);
    return message;
}

}  // namespace

MainWindow::MainWindow() = default;

MainWindow::~MainWindow() {
    *alive_ = false;
    if (loader_.joinable()) loader_.join();
    if (checker_.joinable()) checker_.join();
}

// ---- frame and layout

bool MainWindow::Open() {
    const RECT area = ui::WorkAreaOf(nullptr);
    const float scale = ScaleAt(area);
    // No larger than the screen.
    const float screenWidth = (area.right - area.left) / scale, screenHeight = (area.bottom - area.top) / scale;
    float width = std::min(kDefaultWidth, screenWidth), height = std::min(kDefaultHeight, screenHeight);
    int left = area.left + std::max(0, (int)(area.right - area.left) - (int)std::lround(width * scale)) / 2;
    int top = area.top;
    // Where it was the last time, if there is such a place.
    const std::optional<core::WindowPlace> saved = SavedPlace();
    if (saved) {
        const float savedScale = ScaleAt({saved->left, saved->top, saved->left + saved->width, saved->top + saved->height});
        width = saved->width / savedScale;
        height = saved->height / savedScale;
        left = saved->left;
        top = saved->top;
    }

    ui::WindowOptions options;
    options.title = L"Clip Fitter";
    options.captionHeight = kHeaderBottom;      // the app's name moves the window too
    options.resizeBorder = kResizeBorder;
    options.minWidth = std::min(kMinWidth, screenWidth);
    options.minHeight = std::min(kMinHeight, screenHeight);
    if (!Create(options, width, height, left, top)) return false;
    if (saved && saved->maximized) ShowMaximized();

    BuildHeader();
    BuildCards();
    BuildSelection();
    BuildAudio();
    BuildOutput();
    BuildCrop();                // after OUTPUT, whose estimate it updates
    BuildStatus();
    SetInfo();
    ShowMenuState();
    SetReady();
    acceptFiles_ = true;
    Show();
    // Only now that the window is on screen: what takes a while and can wait.
    CheckEncoder();
    CheckForUpdate();
    return true;
}

float MainWindow::ListHeight() const {
    const int tracks = std::clamp(audio_.TrackCount(), 1, kVisibleTracks);
    return tracks * 36.f - 10;
}

void MainWindow::BuildHeader() {
    minimizeButton_ = Add<ui::CaptionButton>(ui::CaptionButton::Kind::Minimize);
    minimizeButton_->tooltip = L"Minimize";
    minimizeButton_->onClick = [this] { ShowWindow(Handle(), SW_MINIMIZE); };
    // Layout() gives it the picture and name of what it would do now.
    maximizeButton_ = Add<ui::CaptionButton>(ui::CaptionButton::Kind::Maximize);
    maximizeButton_->onClick = [this] { ShowWindow(Handle(), Maximized() ? SW_RESTORE : SW_MAXIMIZE); };
    closeButton_ = Add<ui::CaptionButton>(ui::CaptionButton::Kind::Close);
    closeButton_->tooltip = L"Close";
    closeButton_->onClick = [this] { Close(); };

    titleText_ = Add<ui::Label>(L"Clip Fitter", ui::palette::Title, ui::Font{ui::kTitleSize, DWRITE_FONT_WEIGHT_LIGHT});
    openButton_ = Add<ui::TextButton>(L"Open video");
    openButton_->onClick = [this] { OpenClicked(); };
    playButton_ = Add<ui::TextButton>(L"Play preview");
    playButton_->tooltip = L"Render the real copy and play it, compression and audio changes included";
    playButton_->onClick = [this] { OpenPlayer(); };
    createButton_ = Add<ui::TextButton>(L"Create copy", ui::TextButton::Style::Main);
    createButton_->onClick = [this] { CreateCopy(); };

    infoText_ = Add<ui::Label>(L"", ui::palette::Dim);
}

void MainWindow::BuildStatus() {
    statusText_ = Add<ui::Label>(L"ready", ui::palette::Faint, ui::Font{ui::kSmallSize});
    progress_ = Add<ui::ProgressBar>();
    cancelButton_ = Add<ui::TextButton>(L"Cancel");
    cancelButton_->onClick = [this] {
        if (updating_) updating_->cancel->Cancel();
        else CancelEncoding();
    };
    BuildUpdateOption();
    BuildCopyOption();
    menuButton_ = Add<ui::TextButton>(L"Add to right-click menu", ui::TextButton::Style::Small);
    menuButton_->onClick = [this] { AddToMenu(); };
    menuButton_->tooltipWhenDisabled = true;
}

void MainWindow::Layout() {
    const float width = Width();
    previewWidth_ = std::floor((width - 2 * kMargin - kColumnGap) / 2);
    stepsBelow_ = previewWidth_ < kRowUnderPreview;
    const float room = Height() - kHeightButPreview - (stepsBelow_ ? 32 : 0);
    previewHeight_ = std::floor(std::max(kMinPreviewHeight, std::min(room, previewWidth_ * 9 / 16)));

    // ---- title bar and header
    const float caption = ui::CaptionButton::kWidth;
    closeButton_->SetBounds({width - 1 - caption, 1, caption, 33});
    maximizeButton_->SetBounds({width - 1 - 2 * caption, 1, caption, 33});
    maximizeButton_->SetKind(Maximized() ? ui::CaptionButton::Kind::Restore : ui::CaptionButton::Kind::Maximize);
    maximizeButton_->tooltip = Maximized() ? L"Restore" : L"Maximize";
    minimizeButton_->SetBounds({width - 1 - 3 * caption, 1, caption, 33});

    const float create = createButton_->Width();
    createButton_->SetBounds({width - kMargin - create, 39, create, createButton_->Height()});
    const float play = playButton_->Width();
    playButton_->SetBounds({createButton_->Bounds().x - 20 - play, 41, play, playButton_->Height()});
    const float open = openButton_->Width();
    openButton_->SetBounds({playButton_->Bounds().x - 20 - open, 41, open, openButton_->Height()});
    titleText_->SetBounds({kMargin, 36, std::ceil(titleText_->Width()), 40});
    infoText_->SetBounds({kMargin, kInfoTop, width - 2 * kMargin, kTextHeight});

    // ---- START and END
    const float cardsHeight = 26 + previewHeight_ + 10 + 34 + (stepsBelow_ ? 32 : 0);
    LayOutCard(0, {kMargin, kCardsTop, previewWidth_, cardsHeight});
    LayOutCard(1, {kMargin + previewWidth_ + kColumnGap, kCardsTop, previewWidth_, cardsHeight});

    // ---- crop and trim
    const float content = 2 * previewWidth_ + kColumnGap;
    LayOutCrop({kMargin, kCardsTop + cardsHeight + 13, content, 30});
    const float trim = kCardsTop + cardsHeight + 64;
    trimTitle_->SetBounds({kMargin, trim, std::ceil(trimTitle_->Width()), kTextHeight});
    selectionText_->SetBounds({kMargin + content / 2, trim, content / 2, kTextHeight});
    timeline_->SetBounds({kMargin, trim + 26, content, ui::Timeline::kHeight});

    // ---- audio and output
    const float bottom = trim + 70;
    LayOutAudio({kMargin, bottom, previewWidth_, 172});
    LayOutOutput({kMargin + previewWidth_ + kColumnGap, bottom, previewWidth_, 172});

    LayOutStatus();

    // The pictures on screen are stretched to fit meanwhile; decoding at the new size waits
    // until the resizing settles.
    Cancel(refitTimer_);
    const SIZE pixels = PreviewPixels();
    if (previews_ && (previews_->Width() != pixels.cx || previews_->Height() != pixels.cy))
        refitTimer_ = After(150, [this] { RefitPreviews(); });
}

// The line along the bottom; while encoding or updating it also holds the progress and Cancel.
void MainWindow::LayOutStatus() {
    const float top = Height() - 45;
    const float menu = menuButton_->Width();
    menuButton_->SetBounds({Width() - kMargin + 4 - menu, top + 7, menu, 30});
    const float update = autoUpdate_->Width();
    autoUpdate_->SetBounds({menuButton_->Bounds().x - 20 - update, top + 7, update, 30});
    const float copy = copyToClipboard_->Width();
    copyToClipboard_->SetBounds({autoUpdate_->Bounds().x - 20 - copy, top + 7, copy, 30});
    float right = copyToClipboard_->Bounds().x - 20;
    const bool working = encoding_ != nullptr || updating_ != nullptr;
    progress_->SetVisible(working);
    cancelButton_->SetVisible(working);
    if (working) {
        const float cancel = cancelButton_->Width();
        cancelButton_->SetBounds({right - cancel, top + 7, cancel, 30});
        progress_->SetBounds({cancelButton_->Bounds().x - 16 - 260, top + 13, 260, kTextHeight});
        right = progress_->Bounds().x - 16;
    }
    statusText_->SetBounds({kMargin, top + 14, std::max(0.f, right - kMargin), kTextHeight});
}

void MainWindow::PaintBackground(ui::Painter& painter) { painter.Fill({0, 0, Width(), Height()}, ui::palette::Black); }

// ---- the right-click menu button

void MainWindow::ShowMenuState() {
    const bool added = core::shell_menu::IsAdded();
    menuButton_->SetEnabled(!added);
    menuButton_->SetLabel(added ? L"In right-click menu" : L"Add to right-click menu");
    menuButton_->tooltip =
        added ? L"\"Open\" and \"Compress with Clip Fitter\" are already in the right-click menu of .mp4, .mkv and .mov files"
              : L"Adds \"Open\" and \"Compress with Clip Fitter\" to the right-click menu of .mp4, .mkv and .mov files (this user only)";
    LayOutStatus();
}

void MainWindow::AddToMenu() {
    HideTooltip();
    if (core::shell_menu::Add())
        Say(L"added Clip Fitter's entries to the right-click menu of video files", ui::palette::Bright);
    else
        ShowError(Handle(), L"Clip Fitter", L"The right-click menu entry could not be added.\n\n" + SystemMessage(GetLastError()));
    ShowMenuState();
}

// ---- information and status

void MainWindow::SetInfo() {
    if (!video_) {
        infoText_->SetSpans({{L"no video loaded", ui::palette::Dim}});
        return;
    }
    const std::wstring details =
        core::Format(L"    %dx%d @ %ls fps · %.3f s · %.1f MB", video_->width, video_->height,
                     core::Trimmed(video_->fps, 2).c_str(), video_->duration, video_->size / (double)core::kMB);
    infoText_->SetSpans({{core::FileName(video_->path), ui::palette::Text}, {details, ui::palette::Dim}});
}

void MainWindow::Say(const std::wstring& text, const ui::Color& colour) { statusText_->Set(text, colour); }

// Enables what can be used right now.
void MainWindow::SetReady() {
    const bool busy = Busy();
    const bool ready = video_ && !busy;
    openButton_->SetEnabled(!busy);
    createButton_->SetEnabled(ready && encoderChecked_);
    browseButton_->SetEnabled(ready);
    cancelButton_->SetEnabled(encoding_ != nullptr || (updating_ && !updating_->installing));
    playButton_->SetEnabled(video_ && !loading_ && !updating_ && encoderChecked_);
    for (Card& card : cards_) {
        for (ui::TextButton* step : card.steps) step->SetEnabled(ready);
        card.frameField->SetEnabled(ready);
        card.timeField->SetEnabled(ready);
    }
    for (ui::ChoiceButton* choice : cropChoices_) choice->SetEnabled(ready);
    for (Card& card : cards_) card.preview->SetCropLocked(!ready);
    cropWidth_->SetEnabled(ready);
    cropHeight_->SetEnabled(ready);
    sizeField_->SetEnabled(!busy);
    pathField_->SetEnabled(ready);
    SetAudioReady(ready);
    LayOutStatus();
}

// ---- opening

void MainWindow::OpenClicked() {
    if (auto path = ChooseVideo(Handle())) Load(*path);
}

void MainWindow::FileDropped(const std::wstring& path) {
    if (Busy()) {
        Say(L"busy: drop the video again when this finishes", ui::palette::Bright);
        return;
    }
    SetForegroundWindow(Handle());
    Load(path);
}

void MainWindow::Load(const std::wstring& path) {
    if (Busy()) return;
    if (loader_.joinable()) loader_.join();
    loading_ = true;
    SetReady();
    Say(L"reading video...");
    loader_ = std::thread([this, path, alive = std::weak_ptr<bool>(alive_)] {
        core::VideoPtr video;
        std::wstring error;
        try {
            video = core::Video::Open(path);
        } catch (const core::Error& e) {
            error = e.message;
        } catch (const std::exception& e) {
            error = core::Wide(e.what());
        }
        core::PostToUi([this, alive, video, error] {
            auto still = alive.lock();
            if (!still || !*still || !Alive()) return;
            loading_ = false;
            if (video) {
                ShowVideo(video);
                return;
            }
            SetReady();
            Say(L"could not open that file", ui::palette::Bright);
            ShowError(Handle(), L"Could not open video", core::Tail(error, 900));
        });
    });
}

void MainWindow::ShowVideo(core::VideoPtr video) {
    ClosePlayer();
    files_.Cleanup();
    video_ = std::move(video);
    StartPreviews();
    frames_[0] = 0;
    frames_[1] = video_->Count() - 1;
    cropChoice_ = kCropOff;         // a box drawn for one video means nothing on another
    PlaceCrop({});
    outputChosen_ = false;
    progress_->SetValue(0);
    ShowTracks();
    SetReady();
    SetInfo();
    pathField_->SetText(DefaultOutput());
    Refresh(0);
    Refresh(1);
    ShowCrop();
    Layout();                   // the new track rows
    if (video_->hdr) Say(L"HDR source: the H.264 copy may look washed out", ui::palette::Bright);
    else Say(L"ready");
}

// ---- keys, wheel and closing

bool MainWindow::KeyDown(const ui::KeyEvent& event) {
    // Left and Right move the active end by one frame, unless a text box needs them.
    if ((event.key != VK_LEFT && event.key != VK_RIGHT) || dynamic_cast<ui::TextField*>(FocusedWidget())) return false;
    StepBy(active_, {event.key == VK_RIGHT ? 1 : -1, 0});
    return true;
}

// Over the crop box the wheel resizes it; over the track list it scrolls.
void MainWindow::Wheel(int delta, float x, float y) {
    for (const Card& card : cards_) {
        if (!card.preview->InCrop(x, y)) continue;
        if (!PressedWidget()) ScrollCrop(delta);        // not in the middle of a drag
        return;
    }
    if (trackList_.Contains(x, y)) ScrollTracks(trackScroll_ - delta / (float)WHEEL_DELTA * 40);
}

bool MainWindow::CanClose() {
    if (!encoding_) return true;
    if (!Ask(Handle(), L"Clip Fitter", L"Stop encoding and quit?")) return false;
    CancelEncoding();
    return true;
}

// Remembers the window's place for next time: where it is when not maximized, and whether it is.
void MainWindow::SaveWindowPlace() {
    WINDOWPLACEMENT placement{sizeof placement};
    MONITORINFO monitor{sizeof monitor};
    if (!GetWindowPlacement(Handle(), &placement) ||
        !GetMonitorInfoW(MonitorFromWindow(Handle(), MONITOR_DEFAULTTONEAREST), &monitor))
        return;
    // The placement is in work-area coordinates, which differ from the screen's by the taskbar.
    RECT rect = placement.rcNormalPosition;
    OffsetRect(&rect, monitor.rcWork.left - monitor.rcMonitor.left, monitor.rcWork.top - monitor.rcMonitor.top);
    core::Settings settings = core::Settings::Load();
    settings.window = core::WindowPlace{rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                                        placement.showCmd == SW_SHOWMAXIMIZED || (placement.flags & WPF_RESTORETOMAXIMIZED) != 0};
    settings.Save();
}

void MainWindow::Destroyed() {
    SaveWindowPlace();
    SaveSizeLimit();
    encoding_.reset();              // waits for a cancelled encode to stop
    updating_.reset();              // and for an update to stop, or finish replacing files
    ClosePlayer();
    player_.reset();
    files_.Cleanup();
    StopPreviews();
    ui::Quit(ui::ExitCode());
}

}  // namespace app
