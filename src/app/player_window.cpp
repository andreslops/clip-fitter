#include "app/player_window.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>

#include "app/main_window.h"
#include "media/converter.h"

namespace app {

// ---- the two surfaces

// The black area the video shows through, with the rendering progress at its top.
class PictureSurface : public ui::Widget {
public:
    std::function<void()> onDoubleClick;

    // The part of the surface the video covers (nothing while there is no picture). Called for
    // every frame played, so it repaints only when something changed.
    void SetPicture(const ui::Rect& picture) {
        if (picture.x == picture_.x && picture.y == picture_.y && picture.w == picture_.w && picture.h == picture_.h)
            return;
        picture_ = picture;
        Invalidate();
    }
    void SetMessage(const std::wstring& message) {
        if (message == message_) return;
        message_ = message;
        Invalidate();
    }
    const std::wstring& Message() const { return message_; }

    void Paint(ui::Painter& painter) override {
        painter.Fill(Bounds(), ui::palette::Black);
        if (!picture_.Empty()) painter.Hole(picture_);
        if (message_.empty()) return;
        const ui::Font font{ui::kHeadingSize, true};
        const float width = ui::TextWidth(message_, font, painter.Scale());
        painter.Text(message_, font, std::floor(Bounds().x + (Bounds().w - width) / 2), Bounds().y,
                     ui::palette::Heading);
    }
    void MouseDown(const ui::MouseEvent& event) override {
        if (event.clicks == 2 && onDoubleClick) onDoubleClick();
    }

private:
    ui::Rect picture_;
    std::wstring message_;
};

// The strip along the bottom behind the controls. In fullscreen it covers part of the picture,
// which stays faintly visible through it.
class ControlsPanel : public ui::Widget {
public:
    void SetOverVideo(bool over) {
        if (over == overVideo_) return;
        overVideo_ = over;
        Invalidate();
    }

    void Paint(ui::Painter& painter) override {
        const ui::Rect& r = Bounds();
        const ui::Color colour = ui::Rgb(0x0b1131, 0xee / 255.f);
        if (overVideo_) {
            // Replace what is there, the hole for the video included.
            painter.Context()->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_ALIASED);
            painter.Context()->Clear(colour);
            painter.Context()->PopAxisAlignedClip();
        } else {
            painter.Fill(r, ui::palette::Black);
            painter.Fill(r, colour);
        }
        painter.Fill({r.x, r.y, r.w, 1}, ui::palette::Frame);
    }

private:
    bool overVideo_ = false;
};

namespace {

constexpr float kTitleBar = 32;                 // plus the 1 px frame above it
constexpr float kControls = 83;
constexpr float kLine = 16;
constexpr float kMinWidth = 700, kMinHeight = 380;
constexpr double kJumpSeconds = 10;             // how far the Left and Right arrow keys move
constexpr int kWheelVolumeStep = 5;             // percent for one notch of the mouse wheel
constexpr int kVolumeDelay = 350, kVolumeRetry = 200;
constexpr int kHideAfter = 2500, kHideRetry = 1000;
constexpr int kResizeDelay = 150;
constexpr int kIconResource = 1;

bool Rotated(const core::Video& video) { return video.rotation == 90 || video.rotation == 270; }

}  // namespace

// ---- opening and closing

PlayerWindow::PlayerWindow(MainWindow& main) : main_(main) {}

PlayerWindow::~PlayerWindow() {
    Destroy();                  // here, so that Destroyed() still reaches this class
    *alive_ = false;
}

// Opens at about the video's size, at most 960x540, centred near the top of the screen.
bool PlayerWindow::Open() {
    const core::Video& video = *main_.Video();
    const double videoWidth = Rotated(video) ? video.height : video.width;
    const double videoHeight = Rotated(video) ? video.width : video.height;

    const RECT area = ui::WorkAreaOf(nullptr);
    const POINT centre{(area.left + area.right) / 2, (area.top + area.bottom) / 2};
    UINT dpi = 96, unused = 96;
    GetDpiForMonitor(MonitorFromPoint(centre, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dpi, &unused);
    const float scale = dpi / 96.f;
    const double areaWidth = (area.right - area.left) / scale, areaHeight = (area.bottom - area.top) / scale;

    const double zoom = std::min(1.0, std::min(std::min(960.0, areaWidth - 120) / videoWidth,
                                               std::min(540.0, areaHeight - 280) / videoHeight));
    const float width = std::round((float)std::max(videoWidth * zoom, 760.0)) + 2;
    const float height = std::round((float)(videoHeight * zoom)) + kControls + kTitleBar + 2;
    const int left = area.left + std::max(0, (int)((area.right - area.left) - std::lround(width * scale))) / 2;

    ui::WindowOptions options;
    options.title = L"Clip Fitter - preview";
    options.captionHeight = kTitleBar;
    options.resizeBorder = 6;
    options.minWidth = kMinWidth;
    options.minHeight = kMinHeight;
    if (!Create(options, width, height, left, area.top + (int)std::lround(20 * scale))) return false;

    engine_ = std::make_unique<media::PlayerEngine>([this] { EngineChanged(); });
    BuildWidgets();
    main_.masterChanged = [this] { volume_->SetPercent((int)std::lround(main_.Master() * 100)); };
    idleTimer_ = Every(100, [this] { CheckSettings(); });
    DrawPosition();
    Show();
    UpdateArea();
    return true;
}

void PlayerWindow::BuildWidgets() {
    picture_ = Add<PictureSurface>();
    picture_->onDoubleClick = [this] { ToggleFullscreen(); };
    controls_ = Add<ControlsPanel>();

    icon_ = Add<ui::Image>(kIconResource);
    title_ = Add<ui::Label>(L"PREVIEW", ui::palette::Heading, ui::Font{ui::kBodySize, true});
    minimize_ = Add<ui::CaptionButton>(L"_");
    minimize_->tooltip = L"Minimize";
    minimize_->onClick = [this] { ShowWindow(Handle(), SW_MINIMIZE); };
    fullscreenCaption_ = Add<ui::CaptionButton>(L"[]");
    fullscreenCaption_->tooltip = L"Fullscreen (F)";
    fullscreenCaption_->onClick = [this] { ToggleFullscreen(); };
    close_ = Add<ui::CaptionButton>(L"x", true);
    close_->tooltip = L"Close (Esc)";
    close_->onClick = [this] { Close(); };

    seek_ = Add<ui::ScrubBar>();
    seek_->tooltip = L"Click or drag to seek. Left/Right: 10 seconds, comma/period: 1 frame";
    seek_->onScrub = [this](double fraction, bool done) { Scrub(fraction, done); };
    toggle_ = Add<ui::IconButton>(ui::Icon::Play, ui::palette::Heading);
    toggle_->onClick = [this] { Toggle(); };
    restart_ = Add<ui::IconButton>(ui::Icon::Start);
    restart_->onClick = [this] { Restart(); };
    back_ = Add<ui::IconButton>(ui::Icon::BackFrame);
    back_->onClick = [this] { StepFrames(-1); };
    next_ = Add<ui::IconButton>(ui::Icon::NextFrame);
    next_->onClick = [this] { StepFrames(1); };
    full_ = Add<ui::IconButton>(ui::Icon::Fullscreen);
    full_->onClick = [this] { ToggleFullscreen(); };
    clock_ = Add<ui::Label>(L"", ui::palette::Text);
    masterLabel_ = Add<ui::Label>(L"master", ui::palette::Label);
    volume_ = Add<ui::AsciiSlider>();
    volume_->tooltip = L"The copy's own master volume, shared with the main window. Mouse wheel: 5%";
    volume_->SetPercent((int)std::lround(main_.Master() * 100));
    volume_->SetEnabled(main_.AudioTracks() > 0);
    volume_->onChange = [this](double value) { VolumeChanged(value); };
    note_ = Add<ui::Label>(L"", ui::palette::Label);
}

void PlayerWindow::BringToFront() {
    if (!Alive()) return;
    if (IsIconic(Handle())) ShowWindow(Handle(), SW_RESTORE);
    if (!ui::TestPlacement().neverActivate) SetForegroundWindow(Handle());
}

void PlayerWindow::Destroyed() {
    *alive_ = false;
    if (renderCancel_) renderCancel_->Cancel();
    engine_.reset();                // stops the sound and the pictures
    visual_.Reset();
    main_.masterChanged = nullptr;
    if (onClosed) onClosed();
}

// ---- layout

void PlayerWindow::Layout() {
    const float width = Width(), height = Height(), scale = Scale();
    const bool windowed = !fullscreen_;

    for (ui::Widget* widget : {(ui::Widget*)icon_, (ui::Widget*)title_, (ui::Widget*)minimize_,
                               (ui::Widget*)fullscreenCaption_, (ui::Widget*)close_})
        widget->SetVisible(windowed);
    icon_->SetBounds({11, 8, 16, 16});
    title_->SetBounds({37, 8, std::ceil(title_->Width(scale)), kLine});
    const float button = ui::CaptionButton::kWidth;
    close_->SetBounds({width - 1 - button, 1, button, kTitleBar - 1});
    fullscreenCaption_->SetBounds({width - 1 - 2 * button, 1, button, kTitleBar - 1});
    minimize_->SetBounds({width - 1 - 3 * button, 1, button, kTitleBar - 1});

    const ui::Rect content = windowed ? ui::Rect{1, 1 + kTitleBar, width - 2, height - 2 - kTitleBar}
                                      : ui::Rect{0, 0, width, height};
    const ui::Rect controls{content.x, content.Bottom() - kControls, content.w, kControls};
    picture_->SetBounds(windowed ? ui::Rect{content.x, content.y, content.w, content.h - kControls} : content);
    controls_->SetBounds(controls);

    const float x = controls.x, y = controls.y;
    seek_->SetBounds({x + 12, y + 9, controls.w - 22, ui::ScrubBar::kHeight});
    const float row = y + 31;
    toggle_->SetBounds({x + 12, row, ui::IconButton::kWidth, ui::IconButton::kHeight});
    restart_->SetBounds({x + 50, row, ui::IconButton::kWidth, ui::IconButton::kHeight});
    back_->SetBounds({x + 88, row, ui::IconButton::kWidth, ui::IconButton::kHeight});
    next_->SetBounds({x + 126, row, ui::IconButton::kWidth, ui::IconButton::kHeight});
    full_->SetBounds({x + controls.w - 42, row, ui::IconButton::kWidth, ui::IconButton::kHeight});
    clock_->SetBounds({x + 172, y + 35, controls.w - 172 - 50, kLine});

    const float label = std::ceil(masterLabel_->Width(scale));
    masterLabel_->SetBounds({x + 12, y + 59, label, kLine});
    const float slider = ui::AsciiSlider::Width();
    volume_->SetBounds({x + 20 + label, y + 59, slider, kLine});
    const float note = x + 34 + label + slider;
    note_->SetBounds({note, y + 59, std::max(0.f, controls.Right() - 10 - note), kLine});

    PlaceVideo();
    // The engine is told the new size once the resizing settles.
    Cancel(resizeTimer_);
    if (!(WantedArea() == area_)) resizeTimer_ = After(kResizeDelay, [this] { ApplySize(); });
}

void PlayerWindow::PaintBackground(ui::Painter& painter) {
    painter.Fill({0, 0, Width(), Height()}, ui::palette::Black);
    if (fullscreen_) return;
    painter.Fill({1, 1, Width() - 2, kTitleBar - 1}, ui::palette::TitleBar);
    painter.Fill({1, kTitleBar, Width() - 2, 1}, ui::palette::Frame);
}

ui::Rect PlayerWindow::SurfaceBounds() const { return picture_->Bounds(); }

// Where the video goes, in pixels: above the controls in a window, the whole screen in
// fullscreen (where it is also enlarged to fill it).
PlayerWindow::Area PlayerWindow::WantedArea() const {
    const float scale = Scale();
    const ui::Rect& area = picture_->Bounds();
    return {(int)std::lround(area.w * scale), (int)std::lround(area.h * scale), fullscreen_};
}

// Tells the engine where the video goes. False if it already knows.
bool PlayerWindow::UpdateArea() {
    if (!engine_) return false;
    const Area area = WantedArea();
    if (area == area_) return false;
    area_ = area;
    engine_->SetArea(area.width, area.height, area.enlarge);
    return true;
}

// Lines up the video layer with the area, and cuts the hole in the interface that shows it.
void PlayerWindow::PlaceVideo() {
    const bool shown = visual_ && videoShown_ && engine_;
    controls_->SetOverVideo(shown && fullscreen_);
    if (!shown) {
        picture_->SetPicture({});
        return;
    }
    const float scale = Scale();
    const ui::Rect& area = picture_->Bounds();
    const float left = std::round(area.x * scale), top = std::round(area.y * scale);
    if (left != visualAt_.x || top != visualAt_.y) {
        visualAt_ = {left, top};
        visual_->SetOffsetX(left);
        visual_->SetOffsetY(top);
        Commit();
    }
    // Until the engine has resized, the layer is smaller or larger than the area.
    const SIZE chain = engine_->ChainSize();
    const float width = std::min(std::round(area.w * scale), (float)chain.cx);
    const float height = std::min(std::round(area.h * scale), (float)chain.cy);
    picture_->SetPicture({left / scale, top / scale, width / scale, height / scale});
}

void PlayerWindow::SetMessage(const std::wstring& message) {
    picture_->SetMessage(message);
    if (message.empty()) return;
    videoShown_ = false;            // the message goes on plain black
    if (visual_) {
        visual_->SetContent(nullptr);
        Commit();
    }
    PlaceVideo();
}

// After resizing: the pictures are made again at the new size.
void PlayerWindow::ApplySize() {
    resizeTimer_ = 0;
    if (!UpdateArea() || stateShown_.empty() || rendering_) return;
    const Mode mode = CurrentMode();
    Seek(offset_, mode == Mode::Playing || mode == Mode::Buffering);
}

// ---- what to render

PlayerWindow::Mode PlayerWindow::CurrentMode() const {
    if (rendering_) return Mode::Rendering;
    switch (engine_ ? engine_->Mode() : media::PlayerEngine::State::Stopped) {
        case media::PlayerEngine::State::Buffering: return Mode::Buffering;
        case media::PlayerEngine::State::Playing: return Mode::Playing;
        case media::PlayerEngine::State::Still: return Mode::Still;
        default: return Mode::Stopped;
    }
}

// The job to render now and keys for its picture and sound, or nothing without a size limit.
std::optional<PlayerWindow::Wanted> PlayerWindow::WhatIsWanted() const {
    const std::optional<core::EncodeJob> job = main_.CurrentJob();
    if (!job) return std::nullopt;
    const core::BitratePlan plan = core::PlanBitrate(*job);
    return Wanted{*job,
                  core::Format(L"%p|%d|%d|%lld|%d|%d|%d", job->video.get(), job->first, job->last, job->targetBytes,
                               plan.video, plan.audioEach, job->audio.OutputTracks()),
                  job->audio.Key()};
}

// Plays from the current position, rendering first if the settings changed.
void PlayerWindow::Play() {
    const std::optional<Wanted> wanted = WhatIsWanted();
    if (!wanted) {
        Say(L"enter a size limit in the main window first", ui::palette::End);
        return;
    }
    Halt();
    const PreviewFiles& files = main_.Files();
    if (wanted->picture != files.pictureKey || wanted->sound != files.soundKey || !files.clip) {
        Render(*wanted);
        return;
    }
    if (stateShown_ != wanted->picture + wanted->sound) {
        // An earlier window rendered this, or the settings went back to what they were.
        LoadRender();
        stateShown_ = wanted->picture + wanted->sound;
    }
    Begin(Mode::Buffering);
}

// Hands the rendered copy (or only its new sound) to the engine.
void PlayerWindow::LoadRender() {
    const PreviewFiles& files = main_.Files();
    if (loaded_ == files.clip) {
        engine_->SetSound(files.sound);
    } else {
        engine_->Load(files.clip, files.sound);
        loaded_ = files.clip;
    }
    Say(L"");                       // done rendering: clear the progress message
}

// Encodes in the background; when only the audio changed, only the audio is encoded again.
void PlayerWindow::Render(const Wanted& wanted) {
    PreviewFiles& files = main_.Files();
    const bool pictureToo = wanted.picture != files.pictureKey || !files.clip;
    if (pictureToo) offset_ = 0;
    if (renderCancel_) renderCancel_->Cancel();
    renderCancel_ = std::make_shared<core::CancelToken>();
    const int number = ++renderJob_;
    const std::wstring clipPath = pictureToo ? files.NewPath(L".mp4") : std::wstring();
    const std::wstring soundPath = pictureToo ? std::wstring() : files.NewPath(L".m4a");
    const double copyDuration = pictureToo ? 0 : files.clip->duration;

    rendering_ = true;
    resumeAfterRender_ = true;
    ShowToggle(true);
    Say(pictureToo ? L"rendering the real copy..." : L"updating the sound...");
    engine_->SetSound(nullptr);
    if (pictureToo) {
        engine_->Load(nullptr, nullptr);
        loaded_.reset();
        stateShown_.clear();
        SetMessage(L"[ RENDERING  0% ]");
        DrawPosition();
    }

    const std::weak_ptr<bool> alive = alive_;
    std::thread work([this, alive, wanted, number, clipPath, soundPath, copyDuration, pictureToo,
                      cancel = renderCancel_] {
        // Runs `fn` on the window's thread, if the window is still there.
        auto post = [alive](std::function<void()> fn) {
            core::PostToUi([alive, fn] {
                auto still = alive.lock();
                if (still && *still) fn();
            });
        };
        try {
            core::VideoPtr clip;
            long long size = 0;
            std::shared_ptr<const media::Sound> sound;
            const bool audible = !wanted.job.audio.Kept().empty();
            if (pictureToo) {
                size = core::Encode(
                    wanted.job, clipPath,
                    [&](double fraction, int attempt) {
                        post([this, number, fraction, attempt] { RenderProgress(number, fraction, attempt); });
                    },
                    cancel.get());
                clip = core::Video::Open(clipPath);
                if (audible) sound = media::DecodeSound(clipPath, clip->pts[0], clip->duration, cancel.get());
            } else if (audible) {
                core::EncodeSoundOnly(wanted.job, core::PlanBitrate(wanted.job).audioEach, soundPath, cancel.get());
                sound = media::DecodeSound(soundPath, 0, copyDuration, cancel.get());
            }
            if (!cancel->Cancelled())
                post([this, number, wanted, clip, size, sound] { Rendered(number, wanted, clip, size, sound); });
        } catch (const core::Cancelled&) {
        } catch (const core::Error& error) {
            if (!cancel->Cancelled()) post([this, number, message = error.message] { RenderFailed(number, message); });
        } catch (const std::exception& error) {
            if (!cancel->Cancelled())
                post([this, number, message = core::Wide(error.what())] { RenderFailed(number, message); });
        }
        PreviewFiles::Discard(soundPath);
    });
    files.Track(std::move(work), renderCancel_);
}

void PlayerWindow::RenderProgress(int job, double fraction, int attempt) {
    if (job != renderJob_ || !rendering_) return;
    std::wstring text = core::Format(L"[ RENDERING %3.0f%%", fraction * 100);
    if (attempt > 1) text += core::Format(L", attempt %d", attempt);
    if (picture_->Message().empty()) return;        // only the sound is being updated
    picture_->SetMessage(text + L" ]");
}

void PlayerWindow::RenderFailed(int job, const std::wstring& error) {
    if (job != renderJob_) return;
    rendering_ = false;
    SetMessage(L"");
    Pause();
    std::wstring last = core::Trim(error);
    const size_t line = last.find_last_of(L'\n');
    if (line != std::wstring::npos) last = core::Trim(last.substr(line + 1));
    Say(L"render failed: " + last.substr(0, 90), ui::palette::End);
}

void PlayerWindow::Rendered(int job, const Wanted& wanted, core::VideoPtr clip, long long size,
                            std::shared_ptr<const media::Sound> sound) {
    if (job != renderJob_) return;
    PreviewFiles& files = main_.Files();
    rendering_ = false;
    if (clip) {
        if (files.clip) PreviewFiles::Discard(files.clip->path);
        files.clip = std::move(clip);
        files.size = size;
    }
    files.pictureKey = wanted.picture;
    files.soundKey = wanted.sound;
    files.sound = std::move(sound);
    SetMessage(L"");
    LoadRender();
    stateShown_ = wanted.picture + wanted.sound;
    Begin(resumeAfterRender_ ? Mode::Buffering : Mode::Still);
}

// Notices settings changed in the main window, and stops showing an outdated render.
void PlayerWindow::CheckSettings() {
    const Mode mode = CurrentMode();
    if ((mode != Mode::Playing && mode != Mode::Stopped) || stateShown_.empty() || Pending(volumeTimer_)) return;
    const std::optional<Wanted> wanted = WhatIsWanted();
    if (!wanted || wanted->picture + wanted->sound == stateShown_) return;
    Pause();
    stateShown_.clear();
    Say(L"settings changed: press PLAY to render the new version", ui::palette::Warn);
}

// ---- controls

void PlayerWindow::Say(const std::wstring& text, const ui::Color& colour) { note_->Set(text, colour); }

bool PlayerWindow::KeyDown(const ui::KeyEvent& event) {
    switch (event.key) {
        case VK_SPACE: Toggle(); break;
        case 'F': ToggleFullscreen(); break;
        case VK_ESCAPE:
            if (fullscreen_) ToggleFullscreen();
            else Close();
            break;
        case VK_LEFT: Jump(-kJumpSeconds); break;
        case VK_RIGHT: Jump(kJumpSeconds); break;
        case VK_OEM_COMMA: StepFrames(-1); break;
        case VK_OEM_PERIOD: StepFrames(1); break;
        default: return false;
    }
    return true;
}

void PlayerWindow::Toggle() {
    const Mode mode = CurrentMode();
    if (mode == Mode::Playing || mode == Mode::Buffering) {
        Pause();
    } else if (mode == Mode::Rendering) {
        resumeAfterRender_ = !resumeAfterRender_;
        ShowToggle(resumeAfterRender_);
    } else {
        Play();
    }
}

void PlayerWindow::Restart() {
    offset_ = 0;
    if (rendering_) {
        resumeAfterRender_ = true;
        ShowToggle(true);
    } else {
        Play();
    }
}

void PlayerWindow::Pause() {
    Halt();
    lastMode_ = CurrentMode();
    ShowToggle(false);
    WakeControls();
}

// Stops sound and decoding without forgetting the position.
void PlayerWindow::Halt() {
    if (engine_) engine_->Stop();
}

// The play button shows what pressing it does: pause while playing, otherwise play.
void PlayerWindow::ShowToggle(bool playing) { toggle_->SetIcon(playing ? ui::Icon::Pause : ui::Icon::Play); }

void PlayerWindow::Begin(Mode next) {
    offset_ = main_.Files().clip->Clamp(offset_);
    UpdateArea();
    if (next == Mode::Still) engine_->Show(offset_);
    else engine_->Play(offset_);
    lastMode_ = next;
    ShowToggle(next != Mode::Still);
    DrawPosition();
}

void PlayerWindow::Seek(int frame, bool resume) {
    if (stateShown_.empty() || rendering_) return;
    offset_ = main_.Files().clip->Clamp(frame);
    Begin(resume ? Mode::Buffering : Mode::Still);
}

void PlayerWindow::Jump(double seconds) {
    const core::VideoPtr& clip = main_.Files().clip;
    if (!clip) return;
    const Mode mode = CurrentMode();
    Seek(offset_ + (int)std::lround(seconds * clip->fps), mode == Mode::Playing || mode == Mode::Buffering);
}

void PlayerWindow::Scrub(double fraction, bool done) {
    if (stateShown_.empty() || rendering_) return;
    if (!scrubbing_) {
        const Mode mode = CurrentMode();
        scrubResume_ = mode == Mode::Playing || mode == Mode::Buffering;
        Pause();
        scrubbing_ = true;
    }
    offset_ = main_.Files().clip->Clamp((int)std::lround(fraction * (main_.Files().clip->Count() - 1)));
    DrawPosition();
    if (done) {
        scrubbing_ = false;
        Seek(offset_, scrubResume_);
    } else {
        engine_->Show(offset_, true);       // the picture under the pointer
    }
}

// The master volume of the copy itself, shared with the main window.
void PlayerWindow::VolumeChanged(double value) {
    main_.SetMaster(value);
    VolumeSoon(kVolumeDelay);
}

void PlayerWindow::VolumeSoon(int milliseconds) {
    Cancel(volumeTimer_);
    volumeTimer_ = After(milliseconds, [this] { ApplyVolume(); });
}

void PlayerWindow::ApplyVolume() {
    volumeTimer_ = 0;
    if (rendering_) {
        VolumeSoon(kVolumeRetry);
        return;
    }
    const Mode mode = CurrentMode();
    const bool resume = mode == Mode::Playing || mode == Mode::Buffering;
    Play();
    if (rendering_) {
        resumeAfterRender_ = resume;
        ShowToggle(resume);
    } else if (!resume) {
        Seek(offset_, false);
    }
}

// The wheel changes the volume anywhere in the window.
void PlayerWindow::Wheel(int delta, float, float) {
    wheelRemainder_ += delta;
    const int notches = wheelRemainder_ / WHEEL_DELTA;
    if (notches == 0) return;                   // touchpads send small amounts
    wheelRemainder_ -= notches * WHEEL_DELTA;
    if (volume_->Enabled()) volume_->Nudge(notches * kWheelVolumeStep);
    WakeControls();                             // show the new volume, in fullscreen too
}

// ---- fullscreen and the controls

void PlayerWindow::ToggleFullscreen() {
    fullscreen_ = !fullscreen_;
    HideTooltip();
    if (fullscreen_) {
        GetWindowRect(Handle(), &windowed_);
        SetBorderless(true);
        SetRect(ui::MonitorAreaOf(Handle()), true);
    } else {
        SetBorderless(false);
        SetRect(windowed_, false);
    }
    full_->SetIcon(fullscreen_ ? ui::Icon::ExitFullscreen : ui::Icon::Fullscreen);
    ShowControls(true);
    Layout();                       // also when the size did not change
    Invalidate();
    WakeControls();
    if (!ui::TestPlacement().neverActivate) SetForegroundWindow(Handle());
}

void PlayerWindow::MouseMoved(float, float) { WakeControls(); }

// Shows the controls; in fullscreen they hide again after a while of playing.
void PlayerWindow::WakeControls() {
    if (!Alive() || !controls_) return;
    ShowControls(true);
    Cancel(hideTimer_);
    if (fullscreen_) hideTimer_ = After(kHideAfter, [this] { HideControls(); });
}

void PlayerWindow::HideControls() {
    hideTimer_ = 0;
    if (!fullscreen_) return;
    if (CurrentMode() == Mode::Playing && !PointerInside(controls_->Bounds())) ShowControls(false);
    else hideTimer_ = After(kHideRetry, [this] { HideControls(); });
}

void PlayerWindow::ShowControls(bool show) {
    if (show == controlsShown_) return;
    controlsShown_ = show;
    for (ui::Widget* widget : {(ui::Widget*)controls_, (ui::Widget*)seek_, (ui::Widget*)toggle_, (ui::Widget*)restart_,
                               (ui::Widget*)back_, (ui::Widget*)next_, (ui::Widget*)full_, (ui::Widget*)clock_,
                               (ui::Widget*)masterLabel_, (ui::Widget*)volume_, (ui::Widget*)note_})
        widget->SetVisible(show);
    picture_->cursor = show ? ui::Cursor::Arrow : ui::Cursor::None;
    UpdateCursor();
}

// ---- following the engine

void PlayerWindow::EngineChanged() {
    if (!engine_) return;

    // Put the video on screen once there is something in it.
    if (!videoShown_ && engine_->Presented() && picture_->Message().empty() && engine_->Chain()) {
        if (!visual_) visual_ = AddVideoVisual();
        if (visual_) {
            visual_->SetContent(engine_->Chain());
            Commit();
            videoShown_ = true;
        }
    }
    PlaceVideo();

    const Mode mode = CurrentMode();
    const bool ended = engine_->TakeEnded();
    const int frame = engine_->Frame();
    if ((mode == Mode::Playing || ended) && !scrubbing_ && frame >= 0) {
        offset_ = frame;
        DrawPosition();
    }
    if (ended) {
        Pause();
        offset_ = 0;                // PLAY starts again from the beginning
    } else if (mode == Mode::Playing && lastMode_ != Mode::Playing) {
        WakeControls();
        const std::wstring problem = engine_->SoundProblem();
        if (!problem.empty() && main_.Files().sound) Say(L"no sound: " + problem, ui::palette::Warn);
        lastMode_ = mode;
    } else {
        lastMode_ = mode;
    }
}

void PlayerWindow::DrawPosition() {
    const core::VideoPtr& clip = main_.Files().clip;
    if (!clip || stateShown_.empty()) {
        seek_->SetValue(0);
        clock_->Set(L"");
        return;
    }
    const int frame = clip->Clamp(offset_);
    seek_->SetValue(frame / (double)std::max(1, clip->Count() - 1));
    clock_->Set(core::Format(L"%.2f / %.2f s", clip->times[frame], clip->duration));
}

}  // namespace app
