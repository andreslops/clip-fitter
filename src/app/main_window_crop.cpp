// The crop: the CROP row of shapes, and the box that START and END both show and can drag.
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <optional>

#include "app/main_window.h"

namespace app {
namespace {

constexpr float kTextHeight = 18, kHeadingWidth = 50, kChoiceGap = 6;
constexpr float kFieldHeight = 28, kSizeFieldWidth = 44, kByGap = 8;
constexpr double kWheelScale = 1.05;        // the box's growth for one notch of the mouse wheel up

// A typed number of pixels, or nothing if the text is not one.
std::optional<int> Pixels(const std::wstring& text) {
    if (text.empty() || text.find_first_not_of(L"0123456789") != std::wstring::npos) return std::nullopt;
    return (int)std::min(std::wcstoll(text.c_str(), nullptr, 10), 1'000'000LL);
}

}  // namespace

void MainWindow::BuildCrop() {
    cropTitle_ = Add<ui::Label>(L"CROP", ui::palette::Dim, ui::Font{ui::kSmallSize, DWRITE_FONT_WEIGHT_SEMI_BOLD});
    std::vector<const wchar_t*> names{L"Off", L"Free"};
    for (const core::AspectRatio& ratio : core::kAspectRatios) names.push_back(ratio.name);
    for (int choice = 0; choice < (int)names.size(); ++choice) {
        ui::ChoiceButton* button = Add<ui::ChoiceButton>(names[choice]);
        button->onClick = [this, choice] { ChooseCrop(choice); };
        cropChoices_.push_back(button);
    }
    cropChoices_[kCropOff]->tooltip = L"Keep the whole picture";
    cropChoices_[kCropFree]->tooltip = L"Drag the box on START or END to any shape";
    cropWidth_ = Add<ui::TextField>();
    cropBy_ = Add<ui::Label>(L"\u00d7", ui::palette::Dim);
    cropHeight_ = Add<ui::TextField>();
    for (ui::TextField* field : {cropWidth_, cropHeight_}) {
        field->onFocus = [this](bool focused) {
            if (!focused) ApplyTypedCropSize();
        };
        field->onKey = [this, field](const ui::KeyEvent& event) {
            if (event.key != VK_RETURN) return false;
            ApplyTypedCropSize();
            field->SelectAll();
            return true;
        };
    }
    for (Card& card : cards_)
        card.preview->onCrop = [this](const core::DraggedCrop& dragged, bool resized) { CropDragged(dragged, resized); };
    ShowCrop();
}

// "CROP", the choices, and at the right the size of the box: width and height.
void MainWindow::LayOutCrop(const ui::Rect& area) {
    cropTitle_->SetBounds({area.x, area.y + 6, std::ceil(cropTitle_->Width()), kTextHeight});
    float x = area.x + kHeadingWidth;
    for (ui::ChoiceButton* choice : cropChoices_) {
        choice->SetBounds({x, area.y + 1, choice->Width(), ui::ChoiceButton::kHeight});
        x += choice->Width() + kChoiceGap;
    }
    const float by = std::ceil(cropBy_->Width());
    cropHeight_->SetBounds({area.Right() - kSizeFieldWidth, area.y + 1, kSizeFieldWidth, kFieldHeight});
    cropBy_->SetBounds({cropHeight_->Bounds().x - kByGap - by, area.y + 6, by, kTextHeight});
    cropWidth_->SetBounds({cropBy_->Bounds().x - kByGap - kSizeFieldWidth, area.y + 1, kSizeFieldWidth, kFieldHeight});
}

core::Crop MainWindow::ActiveCrop() const {
    if (!video_ || cropChoice_ == kCropOff) return {};
    // A box around everything needs no cropping.
    if (crop_ == core::Crop{0, 0, video_->ShownWidth(), video_->ShownHeight()}) return {};
    return crop_;
}

void MainWindow::ChooseCrop(int choice) {
    if (!video_ || Busy()) return;
    const int width = video_->ShownWidth(), height = video_->ShownHeight();
    if (choice >= kCropFirstRatio)
        PlaceCrop(core::CentredCrop(core::kAspectRatios[choice - kCropFirstRatio], width, height));
    else if (choice == kCropFree)
        PlaceCrop(cropChoice_ == kCropOff ? core::WholeFrame(width, height) : crop_);
    cropChoice_ = choice;
    ShowCrop();
}

void MainWindow::CropDragged(const core::DraggedCrop& dragged, bool resized) {
    if (!video_ || Busy()) return;
    PlaceCrop(dragged.crop);
    // Moving keeps the shape; resizing lights up the shape the box snapped to, if any.
    if (resized) cropChoice_ = dragged.ratio < 0 ? kCropFree : kCropFirstRatio + dragged.ratio;
    ShowCrop();
}

void MainWindow::PlaceCrop(const core::Crop& box) {
    crop_ = placedCrop_ = box;
    cropScale_ = 1;
}

// A notch up makes the box a little larger, one down smaller; a chosen shape stays exact.
void MainWindow::ScrollCrop(int delta) {
    ApplyTypedCropSize();           // first, so that the wheel does not throw typing away
    if (!video_ || cropChoice_ == kCropOff || Busy()) return;
    double shape = placedCrop_.width / (double)placedCrop_.height;
    if (cropChoice_ >= kCropFirstRatio) {
        const core::AspectRatio& ratio = core::kAspectRatios[cropChoice_ - kCropFirstRatio];
        shape = ratio.width / (double)ratio.height;
    }
    const double factor = cropScale_ * std::pow(kWheelScale, delta / (double)WHEEL_DELTA);
    const core::ScaledCrop scaled =
        core::ScaleCrop(placedCrop_, factor, shape, video_->ShownWidth(), video_->ShownHeight());
    cropScale_ = scaled.factor;     // so that scrolling past a limit is not stored up
    crop_ = scaled.crop;
    ShowCrop();
}

// Applies a size typed in either box. The crop box keeps its middle, and the shape it then has
// lights up.
void MainWindow::ApplyTypedCropSize() {
    if (!video_ || cropChoice_ == kCropOff || Busy()) return;
    const std::wstring widthText = core::Trim(cropWidth_->Text()), heightText = core::Trim(cropHeight_->Text());
    if (widthText == shownCropWidth_ && heightText == shownCropHeight_) return;
    const std::optional<int> width = Pixels(widthText), height = Pixels(heightText);
    if (width && height) {
        PlaceCrop(core::ResizedCrop(crop_, *width, *height, video_->ShownWidth(), video_->ShownHeight()));
        const int shape = core::ShapeOf(crop_.width, crop_.height);
        cropChoice_ = shape < 0 ? kCropFree : kCropFirstRatio + shape;
        if (crop_.width == *width && crop_.height == *height)
            Say(L"ready");
        else
            Say(core::Format(L"crop set to %d \u00d7 %d: sizes are even, from %d up to the video's own", crop_.width,
                             crop_.height, core::kSmallestCrop),
                ui::palette::Bright);
    }
    ShowCrop();                 // also puts the box's size back over anything that is not a number
}

// Brings the row, both previews and what depends on the size up to date.
void MainWindow::ShowCrop() {
    const bool on = video_ && cropChoice_ != kCropOff;
    for (int choice = 0; choice < (int)cropChoices_.size(); ++choice)
        cropChoices_[choice]->SetChosen(video_ && choice == cropChoice_);
    shownCropWidth_ = on ? std::to_wstring(crop_.width) : std::wstring();
    shownCropHeight_ = on ? std::to_wstring(crop_.height) : std::wstring();
    cropWidth_->SetText(shownCropWidth_);
    cropHeight_->SetText(shownCropHeight_);
    // After the texts: hiding a box that has the keyboard applies what it holds.
    cropWidth_->SetVisible(on);
    cropBy_->SetVisible(on);
    cropHeight_->SetVisible(on);
    for (Card& card : cards_)
        card.preview->SetCrop(on ? crop_ : core::Crop{}, on ? video_->ShownWidth() : 0, on ? video_->ShownHeight() : 0);
    UpdateEstimate();
}

}  // namespace app
