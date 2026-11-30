// The AUDIO panel: keep or remove tracks, their volumes, master volume and mixing.
#include <algorithm>
#include <cmath>

#include "app/main_window.h"

namespace app {
namespace {

constexpr float kLine = 16, kRow = 20, kToggleHeight = 18;

}  // namespace

void MainWindow::BuildAudio() {
    audioBox_ = Add<ui::AsciiBox>(L"AUDIO");
    noTracks_ = Add<ui::Label>(L"no video loaded", ui::palette::Label);
    trackBar_ = Add<ui::ScrollBar>();
    trackBar_->onScroll = [this](float offset) { ScrollTracks(offset); };
    mixToggle_ = Add<ui::CheckBox>(L"mix audio tracks into one");
    mixToggle_->onToggle = [this](bool mix) {
        audio_.mix = mix;
        UpdateEstimate();
    };
    masterLabel_ = Add<ui::Label>(L"master", ui::palette::Label);
    masterSlider_ = Add<ui::AsciiSlider>();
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
        row.volume = Add<ui::AsciiSlider>();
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
    audioBox_->SetBounds(area);
    const float x = area.x + side_, width = contentWidth_ - 2 * side_;
    const float y = area.y + top_, height = ListHeight();
    trackList_ = {x, y, width, height};
    noTracks_->SetBounds({x, y, width, kLine});

    // Up to three rows show; with more of them the list scrolls.
    const bool scrolls = (int)tracks_.size() > kVisibleTracks;
    const float right = x + width - (scrolls ? ui::ScrollBar::kWidth : 0);
    const float slider = ui::AsciiSlider::Width();
    for (size_t i = 0; i < tracks_.size(); ++i) {
        const float row = y + i * kRow - trackScroll_;
        const float sliderLeft = right - 4 - slider;
        tracks_[i].keep->SetClip(scrolls ? trackList_ : ui::Rect{});
        tracks_[i].keep->SetBounds({x, row + 1, sliderLeft - x, kToggleHeight});
        tracks_[i].volume->SetClip(scrolls ? trackList_ : ui::Rect{});
        tracks_[i].volume->SetBounds({sliderLeft, row + 2, slider, kLine});
    }
    trackBar_->SetVisible(scrolls);
    trackBar_->SetBounds({x + width - ui::ScrollBar::kWidth, y, ui::ScrollBar::kWidth, height});
    trackBar_->Set(tracks_.size() * kRow, height, trackScroll_);

    const float master = y + height + 6;
    mixToggle_->SetBounds({x, master, std::ceil(mixToggle_->Width(Scale())), kToggleHeight});
    masterSlider_->SetBounds({x + width - slider, master + 1, slider, kLine});
    const float label = std::ceil(masterLabel_->Width(Scale()));
    masterLabel_->SetBounds({masterSlider_->Bounds().x - 8 - label, master + 1, label, kLine});
}

void MainWindow::ScrollTracks(float offset) {
    const float most = std::max(0.f, tracks_.size() * kRow - ListHeight());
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
