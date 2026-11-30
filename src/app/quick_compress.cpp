#include "app/quick_compress.h"

#include <windows.h>

#include "app/dialog.h"
#include "core/encoder.h"
#include "core/settings.h"
#include "core/util.h"

namespace app {
namespace {

// Explorer starts the app once per selected file. They take turns: the GPU only allows a few
// encodes at a time, and two copies must not pick the same name.
class Turn {
public:
    Turn() : mutex_(CreateMutexW(nullptr, FALSE, L"Local\\ClipFitter.Compress")) {
        // An abandoned mutex (the one before was closed halfway) makes it our turn all the same.
        if (mutex_) WaitForSingleObject(mutex_, INFINITE);
    }
    ~Turn() {
        if (!mutex_) return;
        ReleaseMutex(mutex_);
        CloseHandle(mutex_);
    }
    Turn(const Turn&) = delete;
    Turn& operator=(const Turn&) = delete;

private:
    HANDLE mutex_;
};

void Compress(const std::wstring& source) {
    const std::wstring problem = core::CheckEncoder();
    if (!problem.empty()) throw core::Error(problem);

    std::wstring limit = core::Settings::Load().sizeLimit;
    if (core::SizeLimitBytes(limit) == 0) limit = core::Settings{}.sizeLimit;

    const core::VideoPtr video = core::Video::Open(source);
    const core::EncodeJob job{video, 0, video->Count() - 1, core::SizeLimitBytes(limit),
                              core::AudioMix(video->audio.size())};
    core::Encode(job, core::OutputPath(video->path, limit), [](double, int) {}, nullptr);
}

}  // namespace

int QuickCompress(const std::wstring& source) {
    std::wstring failure;
    {
        const Turn turn;
        try {
            Compress(source);
        } catch (const core::Error& error) {
            failure = error.message;
        } catch (const std::exception& error) {
            failure = core::Wide(error.what());
        }
    }
    if (failure.empty()) return 0;
    // Whatever went wrong, say so: there is no window to show it.
    ShowError(nullptr, L"Compression failed", core::FileName(source) + L"\n\n" + failure);
    return 1;
}

}  // namespace app
