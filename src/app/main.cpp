#include <objbase.h>
#include <shellapi.h>
#include <windows.h>

#include <string>
#include <thread>
#include <vector>

#include "app/dialog.h"
#include "app/main_window.h"
#include "app/preview_files.h"
#include "app/quick_compress.h"
#include "core/process.h"
#include "core/shell_menu.h"
#include "core/update.h"
#include "core/util.h"
#include "media/gpu.h"

#ifdef SELFTEST
#include "app/selftest.h"
#endif

namespace {

std::vector<std::wstring> Arguments() {
    int count = 0;
    wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    std::vector<std::wstring> result;
    for (int i = 1; arguments && i < count; ++i) result.push_back(arguments[i]);
    LocalFree(arguments);
    return result;
}

// The administrator's half of an update, for a folder others may not write to.
int InstallUpdate(const std::wstring& zip) {
    try {
        core::update::Install(zip, core::ExeFolder());
        return 0;
    } catch (const core::Error& error) {
        app::ShowError(nullptr, L"Update failed", error.message);
        return 1;
    }
}

int Run(const std::vector<std::wstring>& arguments) {
    if (arguments.size() == 2 && arguments[0] == core::update::kInstallArgument) return InstallUpdate(arguments[1]);

    // The right-click "Compress" entry: no window is shown unless it fails.
    if (arguments.size() == 2 && arguments[0] == core::shell_menu::kCompressArgument)
        return app::QuickCompress(arguments[1]);

    if (core::Ffmpeg().empty()) {
        app::ShowError(nullptr, L"Clip Fitter", L"ffmpeg.exe was not found on PATH or in C:\\ffmpeg\\bin.");
        return 1;
    }
#ifdef SELFTEST
    if (arguments.size() >= 3 && arguments[0] == L"--selftest")
        return app::RunSelfTest(arguments[1], arguments[2], arguments.size() > 3 && arguments[3] == L"--only-screen");
#endif
    std::thread([] {
        app::PreviewFiles::RemoveStale();
        core::update::RemovePrevious(core::ExeFolder());
    }).detach();

    app::MainWindow window;
    if (!window.Open()) {
        MessageBoxW(nullptr, L"The window could not be created.", L"Clip Fitter", MB_ICONERROR);
        return 1;
    }
    media::WarmGpu();               // only now, so that it does not delay the window
    if (!arguments.empty()) window.Load(arguments[0]);      // a video dropped onto the exe
    ui::RunLoop();
    return ui::ExitCode();
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    core::InitUiThread();
    const int code = Run(Arguments());
    core::ShutdownUiThread();
    CoUninitialize();
    return code;
}
