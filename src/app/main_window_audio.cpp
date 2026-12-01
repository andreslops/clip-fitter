// The AUDIO column: keep or remove tracks, their volumes, master volume and mixing.
#include <algorithm>
#include <cmath>

#include "app/main_window.h"

namespace app {
namespace {

constexpr float kTextHeight = 18, kRow = 36, kRowHeight = 26;
constexpr float kTrackWidth = 150;                  // of a volume slider
constexpr float kBesideTrack = 330;                 // what the rest of a column's bottom row needs

}  // namespace

void MainWindow::BuildAudio() {
    audioTitle_ = Add<ui::Label>(L"AUDIO", ui::palette::Dim, ui::Font{ui::kSmallSize, DWRITE_FONT_WEIGHT_SEMI_BOLD});
    noTracks_ = Add<ui::Label>(L"no video loaded", ui::palette::Faint);
    trackBar_ = Add<ui::ScrollBar>();
    trackBar_->onScroll = [this](float offset) { ScrollTracks(offset); };
    mixToggle_ = Add<ui::Toggle>(L"mix audio tracks into one");
    mixToggle_->onToggle = [this](bool mix) {
        audio_.mix = mix;
        UpdateEstimate();
    };
    masterLabel_ = Add<ui::Label>(L"master", ui::palette::Dim);
    masterSlider_ = Add<ui::Slider>(kTrackWidth);
    masterSlider_->onChange = [this](double value) {
        audio_.master = value;
        if (masterChanged) masterChanged();
    };
    ShowTracks();
}

// Sets the master volume from the player, keeping this slider in step.
void MainWindow::SetMaster(double value) {
    audio_.master = value;
    masterSlider_->SetPercent((int)std::lround(value * 100));
}

// Rebuilds the track rows for the open video.
void MainWindow::ShowTracks() {
    for (TrackRow& row : tracks_) {
        Remove(row.keep);
        Remove(row.volume);
    }
    tracks_.clear();
    const int count = video_ ? (int)video_->audio.size() : 0;
    audio_ = core::AudioMix((size_t)count);

    for (int i = 0; i < count; ++i) {
        TrackRow row;
        row.keep = Add<ui::CheckBox>(video_->audio[i].Describe(i + 1));
        row.keep->SetChecked(true);
        row.keep->onToggle = [this, i](bool keep) { SetKeep(i, keep); };
        row.volume = Add<ui::Slider>(kTrackWidth);
        row.volume->onChange = [this, i](double value) { audio_.volume[i] = value; };
        tracks_.push_back(row);
    }
    noTracks_->Set(video_ ? L"no audio tracks" : L"no video loaded");
    noTracks_->SetVisible(count == 0);
    mixToggle_->SetChecked(audio_.mix);
    masterSlider_->SetPercent(100);
    trackScroll_ = 0;
}

void MainWindow::LayOutAudio(const ui::Rect& area) {
    audioTitle_->SetBounds({area.x, area.y, area.w, kTextHeight});
    const float x = area.x, y = area.y + 28, height = ListHeight();
    trackList_ = {x, y, area.w, height};
    noTracks_->SetBounds({x, y + 4, area.w, kTextHeight});

    // Up to three rows show; with more of them the list scrolls.
    const bool scrolls = (int)tracks_.size() > kVisibleTracks;
    const float right = area.Right() - (scrolls ? ui::ScrollBar::kWidth : 0);
    const float track = std::clamp(area.w - kBesideTrack, 80.f, kTrackWidth);
    masterSlider_->SetTrack(track);
    for (TrackRow& row : tracks_) row.volume->SetTrack(track);
    const float slider = masterSlider_->Width();
    for (size_t i = 0; i < tracks_.size(); ++i) {
        const float row = y + i * kRow - trackScroll_;
        const float sliderLeft = right - slider;
        tracks_[i].keep->SetClip(scrolls ? trackList_ : ui::Rect{});
        tracks_[i].keep->SetBounds({x, row, sliderLeft - x - 10, kRowHeight});
        tracks_[i].volume->SetClip(scrolls ? trackList_ : ui::Rect{});
        tracks_[i].volume->SetBounds({sliderLeft, row + 4, slider, ui::Slider::kHeight});
    }
    trackBar_->SetVisible(scrolls);
    trackBar_->SetBounds({area.Right() - ui::ScrollBar::kWidth, y, ui::ScrollBar::kWidth, height});
    trackBar_->Set(tracks_.size() * kRow - 10, height, trackScroll_);

    const float master = y + height + 16;
    masterSlider_->SetBounds({area.Right() - slider, master + 6, slider, ui::Slider::kHeight});
    const float label = std::ceil(masterLabel_->Width());
    masterLabel_->SetBounds({masterSlider_->Bounds().x - 10 - label, master + 6, label, kTextHeight});
    // On narrow screens the switch's words are cut short rather than run into "master".
    const float room = masterLabel_->Bounds().x - 10 - x;
    mixToggle_->SetBounds({x, master, std::min(room, std::ceil(mixToggle_->Width())), 30});
}

void MainWindow::ScrollTracks(float offset) {
    const float most = std::max(0.f, tracks_.size() * kRow - 10 - ListHeight());
    offset = std::round(std::clamp(offset, 0.f, most));
    if (offset == trackScroll_) return;
    trackScroll_ = offset;
    Layout();
}

void MainWindow::SetKeep(int track, bool keep) {
    audio_.keep[track] = keep;
    tracks_[track].keep->SetChecked(keep);
    tracks_[track].volume->SetEnabled(keep && !Busy());
    UpdateEstimate();
}

void MainWindow::SetVolume(int track, double volume) {
    audio_.volume[track] = volume;
    tracks_[track].volume->SetPercent((int)std::lround(volume * 100));
}

void MainWindow::SetMix(bool mix) {
    audio_.mix = mix;
    mixToggle_->SetChecked(mix);
    UpdateEstimate();
}

void MainWindow::SetAudioReady(bool ready) {
    const bool hasAudio = ready && audio_.TrackCount() > 0;
    mixToggle_->SetEnabled(hasAudio);
    masterSlider_->SetEnabled(hasAudio);
    for (size_t i = 0; i < tracks_.size(); ++i) {
        tracks_[i].keep->SetEnabled(ready);
        tracks_[i].volume->SetEnabled(ready && audio_.keep[i]);
    }
}

}  // namespace app
