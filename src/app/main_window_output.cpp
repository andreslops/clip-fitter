// The OUTPUT column and the actions: size limit, file name, encoding and the preview player.
#include <algorithm>
#include <cmath>

#include "app/clipboard.h"
#include "app/dialog.h"
#include "app/file_dialogs.h"
#include "app/main_window.h"
#include "app/player_window.h"
#include "core/settings.h"

namespace app {
namespace {

constexpr float kTextHeight = 18, kFieldHeight = 30, kNameWidth = 70;

}  // namespace

void MainWindow::BuildOutput() {
    outputTitle_ = Add<ui::Label>(L"OUTPUT", ui::palette::Dim, ui::Font{ui::kSmallSize, DWRITE_FONT_WEIGHT_SEMI_BOLD});
    encoder_ = Add<ui::Label>(L"", ui::palette::Faint, ui::Font{ui::kSmallSize});
    encoder_->alignRight = true;
    sizeLabel_ = Add<ui::Label>(L"size limit", ui::palette::Dim);
    sizeField_ = Add<ui::TextField>();
    mbLabel_ = Add<ui::Label>(L"MB", ui::palette::Dim);
    estimate_ = Add<ui::Label>(L"", ui::palette::Dim);
    estimate_->alignRight = true;
    saveLabel_ = Add<ui::Label>(L"save as", ui::palette::Dim);
    pathField_ = Add<ui::TextField>();
    browseButton_ = Add<ui::TextButton>(L"Browse");
    browseButton_->onClick = [this] { Browse(); };

    RestoreSizeLimit();
    sizeField_->onChange = [this] { UpdateEstimate(); };
    pathField_->onTyped = [this] { outputChosen_ = true; };
    // Remember the size limit for next time once the user is done typing it.
    sizeField_->onFocus = [this](bool focused) {
        if (!focused) SaveSizeLimit();
    };
}

void MainWindow::LayOutOutput(const ui::Rect& area) {
    const float title = std::ceil(outputTitle_->Width());
    outputTitle_->SetBounds({area.x, area.y, title, kTextHeight});
    encoder_->SetBounds({area.x + title + 12, area.y, area.w - title - 12, kTextHeight});

    const float fields = area.x + kNameWidth + 8;
    float y = area.y + 28;
    sizeLabel_->SetBounds({area.x, y + 7, kNameWidth, kTextHeight});
    sizeField_->SetBounds({fields, y + 1, 56, kFieldHeight});
    const float mb = std::ceil(mbLabel_->Width());
    mbLabel_->SetBounds({fields + 56 + 8, y + 7, mb, kTextHeight});
    const float estimate = mbLabel_->Bounds().Right() + 8;
    estimate_->SetBounds({estimate, y + 7, area.Right() - estimate, kTextHeight});

    y += 42;
    saveLabel_->SetBounds({area.x, y + 7, kNameWidth, kTextHeight});
    const float browse = browseButton_->Width();
    browseButton_->SetBounds({area.Right() + 4 - browse, y + 1, browse, kFieldHeight});
    pathField_->SetBounds({fields, y + 1, browseButton_->Bounds().x - 8 - fields, kFieldHeight});
}

// Chooses the encoder once the window is on screen, then says which one is in use: the CPU one
// is noticeably slower. Nothing can be encoded before that.
void MainWindow::CheckEncoder() {
    encoder_->Set(L"checking NVENC compatibility");
    checker_ = std::thread([this, alive = std::weak_ptr<bool>(alive_)] {
        const std::wstring problem = core::CheckEncoder();
        core::PostToUi([this, alive, problem] {
            auto still = alive.lock();
            if (!still || !*still || !Alive()) return;
            if (!problem.empty()) {
                ShowError(Handle(), L"Clip Fitter", problem);
                Destroy();
                ui::Quit(1);
                return;
            }
            encoderChecked_ = true;
            encoder_->Set(core::VideoEncoder() == core::H264Encoder::X264 ? L"x264 H.264 on the CPU (no NVENC)"
                                                                          : L"NVENC H.264");
            SetReady();
            UpdateEstimate();
        });
    });
}

void MainWindow::BuildCopyOption() {
    copyToClipboard_ = Add<ui::CheckBox>(L"Copy to clipboard");
    copyToClipboard_->compact = true;
    copyToClipboard_->SetChecked(core::Settings::Load().copyToClipboard);
    copyToClipboard_->onToggle = [this](bool on) { SetCopyToClipboard(on); };
    copyToClipboard_->tooltip = L"Put each finished copy on the clipboard, ready to paste in a chat";
}

void MainWindow::SetCopyToClipboard(bool on) {
    copyToClipboard_->SetChecked(on);
    core::Settings settings = core::Settings::Load();
    if (settings.copyToClipboard == on) return;
    settings.copyToClipboard = on;
    settings.Save();
}

// The size limit from the last run, if it is still a usable number.
void MainWindow::RestoreSizeLimit() {
    sizeField_->SetText(core::Settings::Load().sizeLimit);
    if (TargetBytes() == 0) sizeField_->SetText(core::Settings{}.sizeLimit);
}

void MainWindow::SaveSizeLimit() {
    if (!sizeField_ || TargetBytes() == 0) return;
    core::Settings settings = core::Settings::Load();
    const std::wstring limit = core::Trim(sizeField_->Text());
    if (settings.sizeLimit == limit) return;
    settings.sizeLimit = limit;
    settings.Save();
}

long long MainWindow::TargetBytes() const { return core::SizeLimitBytes(sizeField_->Text()); }

std::optional<core::EncodeJob> MainWindow::CurrentJob() const {
    const long long target = TargetBytes();
    if (!video_ || target == 0) return std::nullopt;
    return core::EncodeJob{video_, frames_[0], frames_[1], target, audio_, ActiveCrop()};
}

void MainWindow::UpdateEstimate() {
    if (!video_) return;
    const double seconds = video_->EndTime(frames_[1]) - video_->StartTime(frames_[0]);
    selectionText_->Set(core::Format(L"final length: %d frames, %.3f s", frames_[1] - frames_[0] + 1, seconds));

    const std::optional<core::EncodeJob> job = CurrentJob();
    if (!job) {
        estimate_->Set(L"enter a size in MB", ui::palette::Bright);
        return;
    }
    if (!outputChosen_ && !encoding_) pathField_->SetText(DefaultOutput());
    const int bps = core::PlanBitrate(*job).video;
    if (bps < core::kMinVideoBitrate) {
        estimate_->Set(L"too long for this size", ui::palette::Bright);
        return;
    }
    // Bits per pixel per frame: a rough guide to how the copy will look.
    const double pixels = job->crop.Empty() ? video_->width * (double)video_->height
                                            : job->crop.width * (double)job->crop.height;
    const double quality = bps / (pixels * video_->fps);
    estimate_->Set(core::Format(L"video bitrate about %.2f Mbps%ls", bps / 1e6, quality < 0.04 ? L", expect blocking" : L""),
                   quality < 0.04 ? ui::palette::Bright : ui::palette::Dim);
}

std::wstring MainWindow::DefaultOutput() const { return core::OutputPath(video_->path, sizeField_->Text()); }

void MainWindow::Browse() {
    if (auto chosen = ChooseOutput(Handle(), pathField_->Text())) {
        pathField_->SetText(*chosen);
        outputChosen_ = true;
    }
}

// ---- encoding

void MainWindow::CreateCopy() {
    ApplyTypedFields();
    std::wstring output = core::Trim(pathField_->Text());
    const std::optional<core::EncodeJob> job = CurrentJob();
    if (!job || output.empty()) {
        ShowError(Handle(), L"Clip Fitter", L"Set a size limit and a file name.");
        return;
    }
    if (!core::EndsWithIgnoreCase(output, L".mp4")) output += L".mp4";
    const std::wstring full = core::FullPath(output);
    if (full.empty()) {
        ShowError(Handle(), L"Clip Fitter", L"That file name cannot be used.\n\n" + output);
        return;
    }
    if (core::FileExists(full)) {
        if (core::EqualsIgnoreCase(full, job->video->path)) {
            ShowError(Handle(), L"Clip Fitter", L"Choose a different name: that is the original.");
            return;
        }
        if (!Ask(Handle(), L"Clip Fitter", L"Replace the existing file?\n\n" + full)) return;
    }
    pathField_->SetText(full);
    StartEncoding(*job, full);
}

void MainWindow::StartEncoding(const core::EncodeJob& job, const std::wstring& output) {
    if (encoding_) return;
    progress_->SetValue(0);
    Say(L"encoding...");
    if (previews_) previews_->SetQuiet(true);       // leave the machine to the encode

    encoding_ = std::make_unique<Encoding>();
    encoding_->output = output;
    Encoding* encoding = encoding_.get();           // outlives the thread: its destructor waits
    encoding->thread = std::thread([this, encoding, job, output, alive = std::weak_ptr<bool>(alive_)] {
        auto cancel = encoding->cancel;
        auto progress = [this, alive, cancel](double fraction, int attempt) {
            core::PostToUi([this, alive, cancel, fraction, attempt] {
                auto still = alive.lock();
                if (!still || !*still || !encoding_ || cancel->Cancelled()) return;
                progress_->SetValue(fraction);
                Say(attempt > 1 ? core::Format(L"encoding...  (attempt %d: lowering the bitrate to fit)", attempt)
                                : std::wstring(L"encoding..."));
            });
        };
        try {
            encoding->size = core::Encode(job, output, progress, cancel.get());
        } catch (const core::Cancelled&) {
            encoding->cancelled = true;
        } catch (const core::Error& error) {
            encoding->error = error.message;
        } catch (const std::exception& error) {
            encoding->error = core::Wide(error.what());
        }
        core::PostToUi([this, alive] {
            auto still = alive.lock();
            if (still && *still && Alive()) FinishEncoding();
        });
    });
    SetReady();
}

void MainWindow::FinishEncoding() {
    if (!encoding_) return;
    const std::unique_ptr<Encoding> done = std::move(encoding_);
    if (done->thread.joinable()) done->thread.join();
    if (previews_) previews_->SetQuiet(false);
    SetReady();
    if (done->cancelled) {
        progress_->SetValue(0);
        Say(L"cancelled: no file was written");
    } else if (done->error.empty()) {
        progress_->SetValue(1);
        const bool copied = copyToClipboard_->Checked() && CopyFileToClipboard(Handle(), done->output);
        Say(core::Format(L"done: %.2f MB -> %ls%ls", done->size / (double)core::kMB, core::FileName(done->output).c_str(),
                         copied ? L"  (copied to the clipboard)" : L""),
            ui::palette::Bright);
        outputChosen_ = false;
        pathField_->SetText(DefaultOutput());
    } else {
        progress_->SetValue(0);
        Say(L"encoding failed", ui::palette::Bright);
        ShowError(Handle(), L"Encoding failed", done->error);
    }
}

void MainWindow::CancelEncoding() {
    if (encoding_) encoding_->cancel->Cancel();
}

// ---- preview player

void MainWindow::OpenPlayer() {
    if (!video_ || loading_ || updating_ || !encoderChecked_) return;
    ApplyTypedFields();
    if (!player_ || !player_->Alive()) {
        player_ = std::make_unique<PlayerWindow>(*this);
        if (!player_->Open()) {
            player_.reset();
            return;
        }
        player_->onClosed = [this, alive = std::weak_ptr<bool>(alive_)] {
            // Not while the player is still handling its own closing.
            core::PostToUi([this, alive] {
                auto still = alive.lock();
                if (still && *still && player_ && !player_->Alive()) player_.reset();
            });
        };
    } else {
        player_->BringToFront();
    }
    player_->Restart();
}

void MainWindow::ClosePlayer() {
    if (player_) player_->Destroy();
}

}  // namespace app
