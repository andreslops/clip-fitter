#include "app/preview_files.h"

#include <windows.h>

#include <filesystem>

#include "core/util.h"

namespace app {
namespace {

namespace fs = std::filesystem;

}  // namespace

std::wstring PreviewFiles::NewPath(const wchar_t* extension) {
    if (folder_.empty()) {
        folder_ = core::TempFolder() + kFolderPrefix + core::RandomHex(10);
        CreateDirectoryW(folder_.c_str(), nullptr);
    }
    return core::Join(folder_, std::to_wstring(++counter_) + extension);
}

void PreviewFiles::Track(std::thread work, std::shared_ptr<core::CancelToken> cancel) {
    work_.push_back({std::move(work), std::move(cancel)});
}

void PreviewFiles::Discard(const std::wstring& path) {
    if (!path.empty()) DeleteFileW(path.c_str());
}

void PreviewFiles::Cleanup() {
    for (Work& work : work_) work.cancel->Cancel();
    // Cancelling stops ffmpeg at once, so this does not wait long.
    for (Work& work : work_) work.thread.join();
    work_.clear();
    clip.reset();
    sound.reset();
    pictureKey.clear();
    soundKey.clear();
    size = 0;
    if (!folder_.empty()) {
        std::error_code ignored;
        fs::remove_all(folder_, ignored);
        folder_.clear();
    }
}

void PreviewFiles::RemoveStale() {
    std::error_code error;
    const auto dayAgo = fs::file_time_type::clock::now() - std::chrono::hours(24);
    for (fs::directory_iterator it(core::TempFolder(), fs::directory_options::skip_permission_denied, error), end;
         !error && it != end; it.increment(error)) {
        const std::wstring name = it->path().filename().wstring();
        // "clipfitter-frames-*.bin" files are from versions that cached frames on disk.
        const bool preview = name.starts_with(kFolderPrefix);
        if (!preview && !name.starts_with(L"clipfitter-frames-")) continue;
        std::error_code ignored;
        if (it->last_write_time(ignored) >= dayAgo || ignored) continue;
        fs::remove_all(it->path(), ignored);
    }
}

}  // namespace app
