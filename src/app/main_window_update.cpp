// Updating: the "Auto-update" option, looking for a newer release when the app starts, and
// installing it. core/update.cpp does the work with GitHub and the files.
#include <windows.h>

#include <shellapi.h>

#include "app/dialog.h"
#include "app/main_window.h"
#include "core/settings.h"
#include "res/version.h"

namespace app {
namespace {

constexpr int kAskAgain = 2000;     // milliseconds: when the window is busy with something else

// Runs the app again as administrator to install the zip, and waits for it. False if it failed
// (and said why). Throws Cancelled if the user refuses, or on `cancel`.
bool InstallAsAdministrator(HWND owner, const std::wstring& zip, const core::CancelToken& cancel) {
    const std::wstring exe = core::ExePath();
    const std::wstring arguments = std::wstring(core::update::kInstallArgument) + L" \"" + zip + L"\"";
    SHELLEXECUTEINFOW run{sizeof run};
    run.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    run.hwnd = owner;
    run.lpVerb = L"runas";
    run.lpFile = exe.c_str();
    run.lpParameters = arguments.c_str();
    run.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&run)) {
        if (GetLastError() == ERROR_CANCELLED) throw core::Cancelled{};
        throw core::Error(L"The update needs an administrator, and could not be started as one.");
    }
    HANDLE events[] = {run.hProcess, cancel.Event()};
    const bool finished = WaitForMultipleObjects(2, events, FALSE, INFINITE) == WAIT_OBJECT_0;
    DWORD code = 1;
    GetExitCodeProcess(run.hProcess, &code);
    CloseHandle(run.hProcess);
    if (!finished) throw core::Cancelled{};
    return code == 0;
}

// Starts the app that is now in this one's place, with the video that was open.
void StartAgain(const std::wstring& video) {
    const std::wstring exe = core::ExePath();
    std::wstring command = L"\"" + exe + L"\"";
    if (!video.empty()) command += L" \"" + video + L"\"";
    STARTUPINFOW startup{sizeof startup};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process))
        return;
    AllowSetForegroundWindow(process.dwProcessId);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

}  // namespace

void MainWindow::BuildUpdateOption() {
    autoUpdate_ = Add<ui::CheckBox>(L"Auto-update");
    autoUpdate_->compact = true;
    autoUpdate_->SetChecked(core::Settings::Load().autoUpdate);
    autoUpdate_->onToggle = [this](bool on) { SetAutoUpdate(on); };
    autoUpdate_->tooltip = L"Look for a new version on GitHub when the app starts, and ask before installing it";
}

void MainWindow::SetAutoUpdate(bool on) {
    autoUpdate_->SetChecked(on);
    core::Settings settings = core::Settings::Load();
    if (settings.autoUpdate == on) return;
    settings.autoUpdate = on;
    settings.Save();
}

// Asks GitHub in the background, so the app is not held up, and offers what is newer.
void MainWindow::CheckForUpdate() {
    if (!autoUpdate_->Checked() || core::update::LatestAddress().empty()) return;
    // Not joined: closing the app must not wait for a slow network.
    std::thread([this, alive = std::weak_ptr<bool>(alive_)] {
        const std::optional<core::update::Release> release = core::update::FindNewer();
        if (!release) return;
        core::PostToUi([this, alive, release] {
            auto still = alive.lock();
            if (still && *still && Alive()) OfferUpdate(*release);
        });
    }).detach();
}

void MainWindow::OfferUpdate(const core::update::Release& release) {
    if (!autoUpdate_->Checked()) return;
    // Not in the middle of something, nor on top of another box.
    if (Busy() || IsIconic(Handle()) || !IsWindowEnabled(Handle())) {
        After(kAskAgain, [this, release] { OfferUpdate(release); });
        return;
    }
    HideTooltip();
    bool keepChecking = true;
    std::wstring message = L"Clip Fitter " + release.version + L" is available. You have " + L"" VERSION_TEXT + L".";
    if (!release.notes.empty()) message += L"\n\n" + release.notes;
    const bool update = AskToUpdate(Handle(), message, keepChecking);
    if (!Alive()) return;
    SetAutoUpdate(keepChecking);
    if (update) StartUpdate(release);
}

void MainWindow::StartUpdate(const core::update::Release& release) {
    ClosePlayer();
    updating_ = std::make_unique<Updating>();
    progress_->SetValue(0);
    SetReady();
    Say(L"downloading version " + release.version + L"...", ui::palette::Bright);

    updating_->thread = std::thread([this, release, cancel = updating_->cancel, window = Handle(),
                                     alive = std::weak_ptr<bool>(alive_)] {
        // Runs `fn` on the window's thread, if the window is still there.
        auto post = [this, alive](std::function<void()> fn) {
            core::PostToUi([this, alive, fn] {
                auto still = alive.lock();
                if (still && *still && Alive() && updating_) fn();
            });
        };
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        const std::wstring zip = core::TempFolder() + L"ClipFitter-update-" + core::RandomHex(8) + L".zip";
        UpdateResult result = UpdateResult::Failed;
        std::wstring error;
        bool installing = false;
        try {
            int shown = -1;
            core::update::Download(release, zip, *cancel, [&](double fraction) {
                const int percent = (int)(fraction * 100);
                if (percent == shown) return;
                shown = percent;
                post([this, fraction] { progress_->SetValue(fraction); });
            });
            installing = true;
            post([this] { ShowInstalling(); });
            const std::wstring folder = core::ExeFolder();
            if (core::update::CanWrite(folder)) {
                core::update::Install(zip, folder);
                result = UpdateResult::Installed;
            } else if (InstallAsAdministrator(window, zip, *cancel)) {
                result = UpdateResult::Installed;
            }
        } catch (const core::Cancelled&) {
            result = UpdateResult::Cancelled;
        } catch (const core::Error& e) {
            error = e.message;
        } catch (const std::exception& e) {
            error = core::Wide(e.what());
        }
        // If the window closed while the administrator's copy was at work, the zip is still its.
        if (!(installing && cancel->Cancelled())) DeleteFileW(zip.c_str());
        CoUninitialize();
        post([this, result, error] { FinishUpdate(result, error); });
    });
}

// Downloaded: from here on it cannot be cancelled.
void MainWindow::ShowInstalling() {
    updating_->installing = true;
    progress_->SetValue(1);
    SetReady();
    Say(L"installing the update...", ui::palette::Bright);
}

void MainWindow::FinishUpdate(UpdateResult result, const std::wstring& error) {
    updating_.reset();
    progress_->SetValue(0);
    if (result == UpdateResult::Installed) {
        StartAgain(video_ ? video_->path : L"");
        Destroy();
        return;
    }
    SetReady();
    Say(result == UpdateResult::Cancelled ? L"update cancelled" : L"update failed", ui::palette::Bright);
    // An administrator's copy that failed has already said why.
    if (!error.empty()) ShowError(Handle(), L"Update failed", error);
}

}  // namespace app
