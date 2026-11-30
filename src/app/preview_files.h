#pragma once
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "core/process.h"
#include "core/video_info.h"
#include "media/audio.h"

namespace app {

// The temporary folder holding the rendered preview copy, and what is known about it. It is
// deleted when another video is opened and when the app closes; folders left by a crash are
// deleted on a later start.
class PreviewFiles {
public:
    static constexpr const wchar_t* kFolderPrefix = L"clipfitter-preview-";

    ~PreviewFiles() { Cleanup(); }

    // What the rendered picture and sound were made from; empty when nothing is rendered.
    std::wstring pictureKey, soundKey;
    core::VideoPtr clip;                            // the rendered copy, probed
    long long size = 0;                             // its size in bytes
    std::shared_ptr<const media::Sound> sound;      // all its audio mixed; null when silent

    const std::wstring& Folder() const { return folder_; }
    // A new file name in the folder, which is created if need be.
    std::wstring NewPath(const wchar_t* extension);

    // Background work that writes in the folder: cancelled and waited for before it is deleted.
    void Track(std::thread work, std::shared_ptr<core::CancelToken> cancel);

    // Deletes a file if it can; anything still open goes with the folder.
    static void Discard(const std::wstring& path);

    // Stops all work, deletes the folder and forgets the render.
    void Cleanup();

    // Deletes preview folders (and frame caches of older versions) that a crash left behind.
    static void RemoveStale();

private:
    struct Work {
        std::thread thread;
        std::shared_ptr<core::CancelToken> cancel;
    };
    std::wstring folder_;
    int counter_ = 0;
    std::vector<Work> work_;
};

}  // namespace app
