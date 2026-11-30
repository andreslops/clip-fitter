#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "app/preview_files.h"
#include "app/preview_view.h"
#include "core/encoder.h"
#include "ui/text_field.h"
#include "ui/widgets.h"
#include "ui/window.h"

namespace app {

class PlayerWindow;

// What a step button moves by: a number of frames, or whole seconds (+1 / -1).
struct Step {
    int frames = 0, seconds = 0;
};

// The main window. Its code is split by topic:
//   main_window.cpp             frame, layout and sky, opening videos
//   main_window_selection.cpp   start and end frames, previews, timeline, arrow keys
//   main_window_audio.cpp       the audio track list
//   main_window_output.cpp      size limit, file name, encoding, the preview player
class MainWindow : public ui::Window {
public:
    MainWindow();
    ~MainWindow() override;

    // Creates the window and puts it on screen, already drawn.
    bool Open();
    void Load(const std::wstring& path);

    // ---- for the player
    const core::VideoPtr& Video() const { return video_; }
    // What would be encoded right now, or nothing without a video or a size limit.
    std::optional<core::EncodeJob> CurrentJob() const;
    double Master() const { return audio_.master; }
    int AudioTracks() const { return audio_.TrackCount(); }
    // Sets the master volume from the player, keeping this slider in step.
    void SetMaster(double value);
    std::function<void()> masterChanged;        // the slider here moved it
    PreviewFiles& Files() { return files_; }
    void OpenPlayer();

protected:
    void Layout() override;
    void PaintBackground(ui::Painter& painter) override;
    bool KeyDown(const ui::KeyEvent& event) override;
    void Wheel(int delta, float x, float y) override;
    void FileDropped(const std::wstring& path) override;
    bool CanClose() override;
    void Destroyed() override;
    void ScaleChanged() override;

private:
    friend class SelfTest;

    // The START or END panel.
    struct Card {
        ui::AsciiBox* box = nullptr;
        PreviewView* preview = nullptr;
        ui::Label *frameLabel = nullptr, *timeLabel = nullptr, *unitLabel = nullptr;
        ui::TextField *frameField = nullptr, *timeField = nullptr;
        ui::TextButton* steps[6] = {};
        // Text each field was last filled with, to tell typing from what we put there.
        std::wstring shownFrame, shownTime;
    };
    struct TrackRow {
        ui::CheckBox* keep = nullptr;
        ui::AsciiSlider* volume = nullptr;
    };
    // The encode in progress. Destroying it cancels the encode and waits for it to stop.
    struct Encoding {
        std::shared_ptr<core::CancelToken> cancel = std::make_shared<core::CancelToken>();
        std::wstring output;
        // The outcome, set by the thread before it says it is done.
        long long size = 0;
        bool cancelled = false;
        std::wstring error;
        std::thread thread;

        ~Encoding() {
            cancel->Cancel();
            if (thread.joinable()) thread.join();
        }
    };

    static constexpr int kVisibleTracks = 3;        // more than this scrolls

    // ---- frame and layout
    void MeasurePanels(const RECT& workArea, float scale);
    D2D1_SIZE_F WindowSize() const;
    float ListHeight() const;
    void BuildTitleBar();
    void BuildInfo();
    void ShowMenuState();
    void AddToMenu();
    void SetInfo();
    void Say(const std::wstring& text, const ui::Color& colour = ui::palette::Label);
    void SetReady();
    void OpenClicked();
    void ShowVideo(core::VideoPtr video);
    bool Busy() const { return encoding_ != nullptr || loading_; }

    // ---- selection
    void BuildCards();
    void BuildSelection();
    void LayOutCard(int side, const ui::Rect& area);
    void SetFrame(int side, int frame);
    void Refresh(int side);
    std::optional<int> Parse(int side, bool time) const;
    void Typing(int side, bool time);
    void Commit(int side, bool time);
    void ApplyTypedFields();
    void StepBy(int side, Step step);
    bool FieldKey(int side, bool time, const ui::KeyEvent& event);
    void TimelinePressed(double fraction);
    void TimelineDragged(double fraction);
    void StartPreviews();
    void StopPreviews();
    void ShowPreview(int side, int frame);

    // ---- audio
    void BuildAudio();
    void ShowTracks();
    void LayOutAudio(const ui::Rect& area);
    void ScrollTracks(float offset);
    void SetKeep(int track, bool keep);
    void SetVolume(int track, double volume);
    void SetMix(bool mix);
    void SetAudioReady(bool ready);

    // ---- output
    void BuildOutput();
    void LayOutOutput(const ui::Rect& area);
    void CheckEncoder();
    void RestoreSizeLimit();
    void SaveSizeLimit();
    long long TargetBytes() const;          // 0 while the field holds no usable number
    void UpdateEstimate();
    std::wstring DefaultOutput() const;
    void Browse();
    void CreateCopy();
    void StartEncoding(const core::EncodeJob& job, const std::wstring& output);
    void FinishEncoding();
    void CancelEncoding();
    void ClosePlayer();

    // ---- state
    core::VideoPtr video_;
    bool loading_ = false;
    bool encoderChecked_ = false;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    std::thread loader_, checker_;

    // Layout, in DIPs.
    float margin_ = 200, previewWidth_ = 427, previewHeight_ = 240;
    float side_ = 16, top_ = 23, bottom_ = 14;          // space inside a framed panel
    float cardWidth_ = 459, contentWidth_ = 930;
    std::vector<ui::Rect> glass_;
    ui::Rect titleArea_;
    float headerTop_ = 147;
    ui::ComPtr<ID2D1Bitmap1> sky_;
    std::wstring skyKey_;

    // Selection.
    int frames_[2] = {0, 0};        // first and last frame, numbered from 0
    int active_ = 0;                // the card the Left and Right keys move
    int dragging_ = -1;             // the timeline handle being dragged
    std::unique_ptr<media::PreviewEngine> previews_;

    // Audio.
    core::AudioMix audio_;
    std::vector<TrackRow> tracks_;
    float trackScroll_ = 0;
    ui::Rect trackList_;

    // Output.
    bool outputChosen_ = false;     // the user picked or typed a name, so stop suggesting one
    std::unique_ptr<Encoding> encoding_;
    PreviewFiles files_;
    std::unique_ptr<PlayerWindow> player_;

    // ---- widgets
    ui::Image* icon_ = nullptr;
    ui::Label* titleText_ = nullptr;
    ui::TextButton* menuButton_ = nullptr;
    ui::CaptionButton *minimizeButton_ = nullptr, *closeButton_ = nullptr;
    ui::Label* infoText_ = nullptr;
    ui::TextButton* openButton_ = nullptr;
    ui::Label* statusText_ = nullptr;
    ui::AsciiBar* progress_ = nullptr;
    ui::TextButton *playButton_ = nullptr, *cancelButton_ = nullptr;
    ui::CallToActionButton* createButton_ = nullptr;
    Card cards_[2];
    ui::AsciiBox* trimBox_ = nullptr;
    ui::Label* selectionText_ = nullptr;
    ui::Timeline* timeline_ = nullptr;
    ui::AsciiBox* audioBox_ = nullptr;
    ui::Label *noTracks_ = nullptr, *masterLabel_ = nullptr;
    ui::ScrollBar* trackBar_ = nullptr;
    ui::CheckBox* mixToggle_ = nullptr;
    ui::AsciiSlider* masterSlider_ = nullptr;
    ui::AsciiBox* outputBox_ = nullptr;
    ui::Label *sizeLabel_ = nullptr, *mbLabel_ = nullptr, *estimate_ = nullptr, *saveLabel_ = nullptr;
    ui::TextField *sizeField_ = nullptr, *pathField_ = nullptr;
    ui::TextButton* browseButton_ = nullptr;
};

}  // namespace app
