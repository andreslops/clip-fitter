#include "app/main_window.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>

#include "app/dialog.h"
#include "app/file_dialogs.h"
#include "app/player_window.h"
#include "core/shell_menu.h"
#include "ui/night_sky.h"

namespace app {
namespace {

// Fixed heights and gaps of the layout, in DIPs.
constexpr float kTitleBar = 34;                 // plus the 1 px frame above it
constexpr float kStageTop = 1 + kTitleBar;      // where the sky starts
constexpr float kBigTitle = 50, kInfoHeight = 32, kActionHeight = 51, kGap = 12, kCardGap = 12;
constexpr float kFieldHeight = 26, kButtonHeight = 20, kTimelineBlock = 16 + 4 + 25, kOutputBlock = 26 + 8 + 26;
constexpr float kLine = 16;
constexpr int kIconResource = 1;

float ScaleAt(const RECT& area) {
    const POINT centre{(area.left + area.right) / 2, (area.top + area.bottom) / 2};
    UINT x = 96, y = 96;
    GetDpiForMonitor(MonitorFromPoint(centre, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &x, &y);
    return x / 96.f;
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
    MeasurePanels(area, scale);
    const D2D1_SIZE_F size = WindowSize();
    const int width = (int)std::lround(size.width * scale);
    const int left = area.left + std::max(0, (int)(area.right - area.left) - width) / 2;

    ui::WindowOptions options;
    options.title = L"Clip Fitter";
    options.captionHeight = kTitleBar;
    if (!Create(options, size.width, size.height, left, area.top)) return false;

    BuildTitleBar();
    BuildInfo();
    BuildCards();
    BuildSelection();
    BuildAudio();
    BuildOutput();
    SetInfo();
    ShowMenuState();
    SetReady();
    acceptFiles_ = true;
    Show();
    // Only now that the window is on screen: what takes a while and can wait.
    CheckEncoder();
    return true;
}

// Sizes the panels, leaving sky around them on wide screens, and smaller previews on small
// screens so that the whole window stays visible.
void MainWindow::MeasurePanels(const RECT& workArea, float scale) {
    const float width = (workArea.right - workArea.left) / scale, height = (workArea.bottom - workArea.top) / scale;
    const float zoom = std::clamp((height - 800) / 270, 0.6f, 1.f);
    previewWidth_ = std::round(480 * zoom);
    previewHeight_ = std::round(270 * zoom);
    side_ = std::round(ui::AsciiBox::SideInset());
    top_ = std::round(ui::AsciiBox::TopInset());
    bottom_ = std::round(ui::AsciiBox::BottomInset());
    cardWidth_ = previewWidth_ + 2 * side_;
    contentWidth_ = 2 * cardWidth_ + kCardGap;
    margin_ = std::floor(std::clamp((width - contentWidth_ - 40) / 2, 16.f, 200.f));
}

float MainWindow::ListHeight() const {
    const int tracks = audio_.TrackCount();
    return tracks == 0 ? kLine : std::min(tracks, kVisibleTracks) * 20.f;
}

D2D1_SIZE_F MainWindow::WindowSize() const {
    const float card = top_ + previewHeight_ + 10 + kFieldHeight + 6 + kButtonHeight + bottom_;
    const float height = kStageTop + 10 + kBigTitle + 8 + kInfoHeight + kGap + kActionHeight + kGap + card + kGap +
                         (top_ + kTimelineBlock + bottom_) + kGap + (top_ + ListHeight() + 6 + 18 + bottom_) + kGap +
                         (top_ + kOutputBlock + bottom_) + 14 + 1;
    return {contentWidth_ + 2 * margin_ + 2, height};
}

void MainWindow::BuildTitleBar() {
    icon_ = Add<ui::Image>(kIconResource);
    titleText_ = Add<ui::Label>(L"CLIP FITTER", ui::palette::Heading, ui::Font{ui::kBodySize, true});
    menuButton_ = Add<ui::TextButton>(L"ADD TO RIGHT-CLICK MENU");
    menuButton_->onClick = [this] { AddToMenu(); };
    menuButton_->tooltipWhenDisabled = true;
    minimizeButton_ = Add<ui::CaptionButton>(L"_");
    minimizeButton_->tooltip = L"Minimize";
    minimizeButton_->onClick = [this] { ShowWindow(Handle(), SW_MINIMIZE); };
    closeButton_ = Add<ui::CaptionButton>(L"x", true);
    closeButton_->tooltip = L"Close";
    closeButton_->onClick = [this] { Close(); };
}

void MainWindow::BuildInfo() {
    infoText_ = Add<ui::Label>(L"", ui::palette::Label);
    openButton_ = Add<ui::TextButton>(L"OPEN VIDEO", true);
    openButton_->onClick = [this] { OpenClicked(); };

    statusText_ = Add<ui::Label>(L"> ready", ui::palette::Label);
    progress_ = Add<ui::AsciiBar>();
    playButton_ = Add<ui::TextButton>(L"PLAY PREVIEW", true);
    playButton_->tooltip = L"Render the real copy and play it, compression and audio changes included";
    playButton_->onClick = [this] { OpenPlayer(); };
    cancelButton_ = Add<ui::TextButton>(L"CANCEL");
    cancelButton_->onClick = [this] { CancelEncoding(); };
    createButton_ = Add<ui::CallToActionButton>(L"CREATE COPY");
    createButton_->onClick = [this] { CreateCopy(); };
}

void MainWindow::Layout() {
    const float width = Width(), scale = Scale();

    // ---- title bar
    icon_->SetBounds({11, 9, 18, 18});
    titleText_->SetBounds({39, 10, std::ceil(titleText_->Width(scale)), kLine});
    closeButton_->SetBounds({width - 1 - ui::CaptionButton::kWidth, 1, ui::CaptionButton::kWidth, kTitleBar - 1});
    minimizeButton_->SetBounds({width - 1 - 2 * ui::CaptionButton::kWidth, 1, ui::CaptionButton::kWidth, kTitleBar - 1});
    const float menu = std::ceil(menuButton_->Width(scale));
    menuButton_->SetBounds({width - 1 - 2 * ui::CaptionButton::kWidth - 8 - menu, 7, menu, kButtonHeight});

    // ---- the panels, top to bottom
    const float left = 1 + margin_;
    float y = kStageTop + 10;
    titleArea_ = {left + 2, y + 4, contentWidth_ - 2, 46};
    y += kBigTitle + 8;

    const ui::Rect info{left, y, contentWidth_, kInfoHeight};
    const float open = std::ceil(openButton_->Width(scale));
    openButton_->SetBounds({info.Right() - 6 - open, y + 6, open, kButtonHeight});
    infoText_->SetBounds({left + 12, y + 8, openButton_->Bounds().x - left - 12, kLine});
    y += kInfoHeight + kGap;

    const ui::Rect action{left, y, contentWidth_, kActionHeight};
    headerTop_ = y;
    const float create = std::ceil(createButton_->Width(scale));
    createButton_->SetBounds({action.Right() - 8 - create, y + 8, create, 35});
    const float cancel = std::ceil(cancelButton_->Width(scale));
    cancelButton_->SetBounds({createButton_->Bounds().x - 10 - cancel, y + 8, cancel, 35});
    const float play = std::ceil(playButton_->Width(scale));
    playButton_->SetBounds({cancelButton_->Bounds().x - 10 - play, y + 8, play, 35});
    const float status = playButton_->Bounds().x - 16 - (left + 12);
    statusText_->SetBounds({left + 12, y + 8, status, kLine});
    progress_->SetBounds({left + 12, y + 8 + kLine + 3, status, kLine});
    y += kActionHeight + kGap;

    const float cardHeight = top_ + previewHeight_ + 10 + kFieldHeight + 6 + kButtonHeight + bottom_;
    const ui::Rect start{left, y, cardWidth_, cardHeight};
    const ui::Rect end{left + cardWidth_ + kCardGap, y, cardWidth_, cardHeight};
    LayOutCard(0, start);
    LayOutCard(1, end);
    y += cardHeight + kGap;

    const ui::Rect trim{left, y, contentWidth_, top_ + kTimelineBlock + bottom_};
    trimBox_->SetBounds(trim);
    selectionText_->SetBounds({left + side_, y + top_, contentWidth_ - 2 * side_, kLine});
    timeline_->SetBounds({left + side_, y + top_ + kLine + 4, contentWidth_ - 2 * side_, ui::Timeline::kHeight});
    y += trim.h + kGap;

    const ui::Rect audio{left, y, contentWidth_, top_ + ListHeight() + 6 + 18 + bottom_};
    LayOutAudio(audio);
    y += audio.h + kGap;

    const ui::Rect output{left, y, contentWidth_, top_ + kOutputBlock + bottom_};
    LayOutOutput(output);

    // ---- the sky behind them, painted again only when something moved
    glass_ = {info, action, start, end, trim, audio, output};
    const std::wstring key = core::Format(L"%.1fx%.1f@%.3f|%.1f|%.1f", width, Height(), scale, margin_, audio.h);
    if (key == skyKey_) return;
    skyKey_ = key;
    ui::SkyLayout sky;
    sky.width = width - 2;
    sky.height = Height() - kStageTop - 1;
    sky.scale = scale;
    sky.margin = margin_;
    sky.header = headerTop_ - kStageTop;
    for (ui::Rect panel : glass_) {
        panel.x -= 1;
        panel.y -= kStageTop;
        sky.panels.push_back(panel);
    }
    sky.title = {titleArea_.x - 1, titleArea_.y - kStageTop, titleArea_.w, titleArea_.h};
    sky_ = ui::PaintSky(sky);
    Invalidate();
}

void MainWindow::PaintBackground(ui::Painter& painter) {
    const float width = Width();
    painter.Fill({0, 0, width, Height()}, ui::palette::Panel);
    if (sky_) {
        const float scale = painter.Scale();
        const D2D1_SIZE_U size = sky_->GetPixelSize();
        const D2D1_RECT_F to{1, kStageTop, 1 + size.width / scale, kStageTop + size.height / scale};
        painter.PushClip({1, kStageTop, width - 2, Height() - kStageTop - 1});
        painter.Context()->DrawBitmap(sky_.Get(), to, 1, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        painter.PopClip();
    }
    painter.Fill({1, 1, width - 2, kTitleBar - 1}, ui::palette::TitleBar);
    painter.Fill({1, kTitleBar, width - 2, 1}, ui::palette::Frame);
}

void MainWindow::ScaleChanged() {
    MeasurePanels(ui::WorkAreaOf(Handle()), Scale());
    skyKey_.clear();
    // Windows resizes the window next; give it the exact size afterwards.
    core::PostToUi([this, alive = std::weak_ptr<bool>(alive_)] {
        auto still = alive.lock();
        if (!still || !*still || !Alive()) return;
        const D2D1_SIZE_F size = WindowSize();
        Resize(size.width, size.height);
        Layout();
        if (video_) {
            StartPreviews();
            Refresh(0);
            Refresh(1);
        }
    });
}

// ---- the right-click menu button

void MainWindow::ShowMenuState() {
    const bool added = core::shell_menu::IsAdded();
    menuButton_->SetEnabled(!added);
    menuButton_->SetLabel(added ? L"IN RIGHT-CLICK MENU" : L"ADD TO RIGHT-CLICK MENU");
    menuButton_->tooltip =
        added ? L"\"Open\" and \"Compress with Clip Fitter\" are already in the right-click menu of .mp4, .mkv and .mov files"
              : L"Adds \"Open\" and \"Compress with Clip Fitter\" to the right-click menu of .mp4, .mkv and .mov files (this user only)";
    const ui::Rect before = menuButton_->Bounds();
    const float width = std::ceil(menuButton_->Width(Scale()));
    menuButton_->SetBounds({before.Right() - width, before.y, width, before.h});
}

void MainWindow::AddToMenu() {
    HideTooltip();
    if (core::shell_menu::Add())
        Say(L"added Clip Fitter's entries to the right-click menu of video files", ui::palette::Start);
    else
        ShowError(Handle(), L"Clip Fitter", L"The right-click menu entry could not be added.\n\n" + SystemMessage(GetLastError()));
    ShowMenuState();
}

// ---- information and status

void MainWindow::SetInfo() {
    if (!video_) {
        infoText_->SetSpans({{L"> no video loaded.", ui::palette::Label}});
        return;
    }
    const std::wstring details = core::Format(L"   %dx%d@%lsfps | %.3fs %.1f MB", video_->width, video_->height,
                                              core::Trimmed(video_->fps, 2).c_str(), video_->duration,
                                              video_->size / (double)core::kMB);
    infoText_->SetSpans({{L"> ", ui::palette::Label},
                         {core::FileName(video_->path), ui::palette::Text, true},
                         {details, ui::palette::Label}});
}

void MainWindow::Say(const std::wstring& text, const ui::Color& colour) { statusText_->Set(L"> " + text, colour); }

// Enables what can be used right now.
void MainWindow::SetReady() {
    const bool busy = Busy();
    const bool ready = video_ && !busy;
    openButton_->SetEnabled(!busy);
    createButton_->SetEnabled(ready && encoderChecked_);
    browseButton_->SetEnabled(ready);
    cancelButton_->SetEnabled(encoding_ != nullptr);
    playButton_->SetEnabled(video_ && !loading_ && encoderChecked_);
    for (Card& card : cards_) {
        for (ui::TextButton* step : card.steps) step->SetEnabled(ready);
        card.frameField->SetEnabled(ready);
        card.timeField->SetEnabled(ready);
    }
    sizeField_->SetEnabled(!busy);
    pathField_->SetEnabled(ready);
    SetAudioReady(ready);
}

// ---- opening

void MainWindow::OpenClicked() {
    if (auto path = ChooseVideo(Handle())) Load(*path);
}

void MainWindow::FileDropped(const std::wstring& path) {
    if (Busy()) {
        Say(L"busy: drop the video again when this finishes", ui::palette::Warn);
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
            Say(L"could not open that file", ui::palette::End);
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
    outputChosen_ = false;
    progress_->SetValue(0);
    ShowTracks();
    SetReady();
    SetInfo();
    pathField_->SetText(DefaultOutput());
    Refresh(0);
    Refresh(1);
    // The audio panel grows with the number of tracks.
    const D2D1_SIZE_F size = WindowSize();
    Resize(size.width, size.height);
    Layout();
    if (video_->hdr) Say(L"HDR source: the H.264 copy may look washed out", ui::palette::Warn);
    else Say(L"ready");
}

// ---- keys, wheel and closing

bool MainWindow::KeyDown(const ui::KeyEvent& event) {
    // Left and Right move the active end by one frame, unless a text box needs them.
    if ((event.key != VK_LEFT && event.key != VK_RIGHT) || dynamic_cast<ui::TextField*>(FocusedWidget())) return false;
    StepBy(active_, {event.key == VK_RIGHT ? 1 : -1, 0});
    return true;
}

void MainWindow::Wheel(int delta, float x, float y) {
    if (trackList_.Contains(x, y)) ScrollTracks(trackScroll_ - delta / (float)WHEEL_DELTA * 40);
}

bool MainWindow::CanClose() {
    if (!encoding_) return true;
    if (!Ask(Handle(), L"Clip Fitter", L"Stop encoding and quit?")) return false;
    CancelEncoding();
    return true;
}

void MainWindow::Destroyed() {
    SaveSizeLimit();
    encoding_.reset();              // waits for a cancelled encode to stop
    ClosePlayer();
    player_.reset();
    files_.Cleanup();
    StopPreviews();
    ui::Quit(ui::ExitCode());
}

}  // namespace app
