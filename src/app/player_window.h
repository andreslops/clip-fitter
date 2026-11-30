#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "core/encoder.h"
#include "media/player_engine.h"
#include "ui/widgets.h"
#include "ui/window.h"

namespace app {

class MainWindow;
class PictureSurface;
class ControlsPanel;

// The preview player. It renders the copy exactly as CREATE COPY would, into a temporary
// folder, and plays that file, so compression artifacts and audio changes can be judged before
// saving. The playing itself happens in media::PlayerEngine.
class PlayerWindow : public ui::Window {
public:
    explicit PlayerWindow(MainWindow& main);
    ~PlayerWindow() override;

    bool Open();
    void BringToFront();
    std::function<void()> onClosed;

    // Plays from the beginning of the copy.
    void Restart();

protected:
    void Layout() override;
    void PaintBackground(ui::Painter& painter) override;
    bool KeyDown(const ui::KeyEvent& event) override;
    void Wheel(int delta, float x, float y) override;
    void MouseMoved(float x, float y) override;
    void Destroyed() override;

private:
    friend class SelfTest;

    // What the player is doing; apart from Rendering, the engine's own state.
    enum class Mode { Stopped, Rendering, Buffering, Playing, Still };
    struct Wanted {
        core::EncodeJob job;
        std::wstring picture, sound;        // change whenever those would
    };
    // The room for the video, in pixels.
    struct Area {
        int width = 0, height = 0;
        bool enlarge = false;
        bool operator==(const Area&) const = default;
    };

    Mode CurrentMode() const;
    void BuildWidgets();
    std::optional<Wanted> WhatIsWanted() const;
    void Play();
    void LoadRender();
    void Render(const Wanted& wanted);
    void RenderProgress(int job, double fraction, int attempt);
    void RenderFailed(int job, const std::wstring& error);
    void Rendered(int job, const Wanted& wanted, core::VideoPtr clip, long long size,
                  std::shared_ptr<const media::Sound> sound);
    void CheckSettings();
    void EngineChanged();

    void Say(const std::wstring& text, const ui::Color& colour = ui::palette::Label);
    void Toggle();
    void Pause();
    void Halt();
    void ShowToggle(bool playing);
    void Seek(int frame, bool resume);
    void StepFrames(int frames) { Seek(offset_ + frames, false); }
    void Jump(double seconds);
    void Scrub(double fraction, bool done);
    void VolumeChanged(double value);
    void ApplyVolume();
    void VolumeSoon(int milliseconds);

    void ToggleFullscreen();
    void WakeControls();
    void HideControls();
    void ShowControls(bool show);

    Area WantedArea() const;
    ui::Rect SurfaceBounds() const;         // where the video is shown, in DIPs
    bool UpdateArea();
    void ApplySize();
    void Begin(Mode next);
    void DrawPosition();
    void SetMessage(const std::wstring& message);
    void PlaceVideo();

    MainWindow& main_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    std::unique_ptr<media::PlayerEngine> engine_;
    ui::ComPtr<IDCompositionVisual> visual_;
    bool videoShown_ = false;
    D2D1_POINT_2F visualAt_{-1, -1};
    Area area_;                             // what the engine was last told
    core::VideoPtr loaded_;                 // the clip the engine has

    bool rendering_ = false;
    bool resumeAfterRender_ = true;
    int renderJob_ = 0;
    std::shared_ptr<core::CancelToken> renderCancel_;
    std::wstring stateShown_;               // keys of the render being shown; empty when outdated
    int offset_ = 0;                        // frame within the rendered copy
    Mode lastMode_ = Mode::Stopped;
    bool fullscreen_ = false, scrubbing_ = false, scrubResume_ = false, controlsShown_ = true;
    RECT windowed_{};
    int wheelRemainder_ = 0;
    unsigned idleTimer_ = 0, hideTimer_ = 0, volumeTimer_ = 0, resizeTimer_ = 0;

    ui::Image* icon_ = nullptr;
    ui::Label* title_ = nullptr;
    ui::CaptionButton *minimize_ = nullptr, *fullscreenCaption_ = nullptr, *close_ = nullptr;
    PictureSurface* picture_ = nullptr;
    ControlsPanel* controls_ = nullptr;
    ui::ScrubBar* seek_ = nullptr;
    ui::IconButton *toggle_ = nullptr, *restart_ = nullptr, *back_ = nullptr, *next_ = nullptr, *full_ = nullptr;
    ui::Label *clock_ = nullptr, *masterLabel_ = nullptr, *note_ = nullptr;
    ui::AsciiSlider* volume_ = nullptr;
};

}  // namespace app
