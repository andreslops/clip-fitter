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
#include "core/update.h"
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
//   main_window.cpp             title bar, header, layout, opening videos
//   main_window_selection.cpp   start and end frames, previews, timeline, arrow keys
//   main_window_crop.cpp        the crop box and its shapes
//   main_window_audio.cpp       the audio track list
//   main_window_output.cpp      size limit, file name, encoding, the preview player
//   main_window_update.cpp      the auto-update option and installing a new version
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
    // The part of the picture to keep; empty keeps all of it.
    core::Crop ActiveCrop() const;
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

private:
    friend class SelfTest;

    // The START or END column.
    struct Card {
        ui::Label* title = nullptr;
        PreviewView* preview = nullptr;
        ui::Label *frameLabel = nullptr, *timeLabel = nullptr, *unitLabel = nullptr;
        ui::TextField *frameField = nullptr, *timeField = nullptr;
        ui::TextButton* steps[6] = {};
        // Text each field was last filled with, to tell typing from what we put there.
        std::wstring shownFrame, shownTime;
    };
    struct TrackRow {
        ui::CheckBox* keep = nullptr;
        ui::Slider* volume = nullptr;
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

    // The update being downloaded or installed. Destroying it cancels the download and waits.
    struct Updating {
        std::shared_ptr<core::CancelToken> cancel = std::make_shared<core::CancelToken>();
        bool installing = false;
        std::thread thread;

        ~Updating() {
            cancel->Cancel();
            if (thread.joinable()) thread.join();
        }
    };
    enum class UpdateResult { Installed, Cancelled, Failed };

    static constexpr int kVisibleTracks = 3;        // more than this scrolls
    // The choices of the CROP row: these two, then core::kAspectRatios.
    static constexpr int kCropOff = 0, kCropFree = 1, kCropFirstRatio = 2;

    // ---- frame and layout
    float ListHeight() const;
    void BuildHeader();
    void BuildStatus();
    void LayOutStatus();
    void ShowMenuState();
    void AddToMenu();
    void SetInfo();
    void Say(const std::wstring& text, const ui::Color& colour = ui::palette::Faint);
    void SetReady();
    void OpenClicked();
    void ShowVideo(core::VideoPtr video);
    bool Busy() const { return encoding_ != nullptr || updating_ != nullptr || loading_; }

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
    void CreatePreviews();
    SIZE PreviewPixels() const;             // the size the pictures are shown at
    void RefitPreviews();
    void ShowPreview(int side, int frame);

    // ---- crop
    void BuildCrop();
    void LayOutCrop(const ui::Rect& area);
    void ChooseCrop(int choice);
    void CropDragged(const core::DraggedCrop& dragged, bool resized);
    void PlaceCrop(const core::Crop& box);
    void ScrollCrop(int delta);             // the mouse wheel over the box
    void ApplyTypedCropSize();
    void ShowCrop();

    // ---- update
    void BuildUpdateOption();
    void SetAutoUpdate(bool on);
    void BuildCopyOption();
    void SetCopyToClipboard(bool on);
    void CheckForUpdate();
    void OfferUpdate(const core::update::Release& release);
    void StartUpdate(const core::update::Release& release);
    void ShowInstalling();
    void FinishUpdate(UpdateResult result, const std::wstring& error);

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
    void SaveWindowPlace();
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
    float previewWidth_ = 480, previewHeight_ = 270;
    bool stepsBelow_ = false;       // the previews are too narrow for one row under them
    unsigned refitTimer_ = 0;       // makes the previews at their new size once resizing settles

    // Selection.
    int frames_[2] = {0, 0};        // first and last frame, numbered from 0
    int active_ = 0;                // the card the Left and Right keys move
    int dragging_ = -1;             // the timeline handle being dragged
    std::unique_ptr<media::PreviewEngine> previews_;

    // Crop.
    int cropChoice_ = kCropOff;
    core::Crop crop_;               // in the video's pixels as displayed
    // The box as last chosen, dragged or typed, and how much the wheel has scaled it since.
    // Scaling that one, not the last result, keeps rounding from creeping in.
    core::Crop placedCrop_;
    double cropScale_ = 1;
    // Text each size box was last filled with, to tell typing from what we put there.
    std::wstring shownCropWidth_, shownCropHeight_;

    // Audio.
    core::AudioMix audio_;
    std::vector<TrackRow> tracks_;
    float trackScroll_ = 0;
    ui::Rect trackList_;

    // Output.
    bool outputChosen_ = false;     // the user picked or typed a name, so stop suggesting one
    std::unique_ptr<Encoding> encoding_;
    std::unique_ptr<Updating> updating_;
    PreviewFiles files_;
    std::unique_ptr<PlayerWindow> player_;

    // ---- widgets
    ui::Label* titleText_ = nullptr;
    ui::TextButton* menuButton_ = nullptr;
    ui::CheckBox* autoUpdate_ = nullptr;
    ui::CheckBox* copyToClipboard_ = nullptr;
    ui::CaptionButton *minimizeButton_ = nullptr, *maximizeButton_ = nullptr, *closeButton_ = nullptr;
    ui::Label* infoText_ = nullptr;
    ui::TextButton* openButton_ = nullptr;
    ui::Label* statusText_ = nullptr;
    ui::ProgressBar* progress_ = nullptr;
    ui::TextButton *playButton_ = nullptr, *cancelButton_ = nullptr, *createButton_ = nullptr;
    Card cards_[2];
    ui::Label *cropTitle_ = nullptr, *cropBy_ = nullptr;
    ui::TextField *cropWidth_ = nullptr, *cropHeight_ = nullptr;
    std::vector<ui::ChoiceButton*> cropChoices_;
    ui::Label *trimTitle_ = nullptr, *selectionText_ = nullptr;
    ui::Timeline* timeline_ = nullptr;
    ui::Label *audioTitle_ = nullptr, *noTracks_ = nullptr, *masterLabel_ = nullptr;
    ui::ScrollBar* trackBar_ = nullptr;
    ui::Toggle* mixToggle_ = nullptr;
    ui::Slider* masterSlider_ = nullptr;
    ui::Label *outputTitle_ = nullptr, *encoder_ = nullptr;
    ui::Label *sizeLabel_ = nullptr, *mbLabel_ = nullptr, *estimate_ = nullptr, *saveLabel_ = nullptr;
    ui::TextField *sizeField_ = nullptr, *pathField_ = nullptr;
    ui::TextButton* browseButton_ = nullptr;
};

}  // namespace app
