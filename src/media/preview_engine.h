#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include "core/video_info.h"
#include "media/gpu.h"

struct AVFrame;

namespace media {

class Converter;
class Decoder;

// The pictures for the START and END previews, kept on the graphics card.
//
// Each preview has its own thread and decoder, which always works on the newest frame that
// preview asked for. When that is done it decodes ahead of and behind it, so that stepping with
// the arrow keys finds the next picture already there. A third thread decodes keyframes (those
// need no other frame), which stand in, dimmed, while an exact frame is on its way.
class PreviewEngine {
public:
    // Pictures are `width` x `height` pixels. `ready` is called on the UI thread when the frame
    // a preview is waiting for has arrived, or turned out to be impossible to decode.
    PreviewEngine(core::VideoPtr video, int width, int height, std::function<void(int side)> ready);
    ~PreviewEngine();
    PreviewEngine(const PreviewEngine&) = delete;
    PreviewEngine& operator=(const PreviewEngine&) = delete;

    int Width() const { return width_; }
    int Height() const { return height_; }

    // The frame a preview (0 = start, 1 = end) shows now.
    void Want(int side, int frame);
    // While quiet (during an encode) only the frames asked for are decoded.
    void SetQuiet(bool quiet);

    // Puts a frame's picture into a swap chain of the pictures' size. False if not decoded yet.
    bool Present(int frame, IDXGISwapChain1* chain);
    // Puts the closest picture there is into the chain; returns its frame number, or -1.
    int PresentNearest(int frame, IDXGISwapChain1* chain);
    bool Failed(int frame);

    // How many frames have their exact picture (for tests).
    int ReadyCount();

private:
    struct Slot {
        ComPtr<ID3D11Texture2D> texture;
    };

    void Serve(int side);
    void DecodeKeyFrames();
    // The next frame worth decoding for this preview, or -1 to wait. Called with the lock held.
    int NextGoal(int side, bool& urgent);
    int FirstMissing(int from, int to, int direction) const;
    // Converts a decoded frame into the cache.
    void Keep(Converter& converter, const AVFrame* decoded, int frame, bool standIn);
    ComPtr<ID3D11Texture2D> FreeTexture();          // called with the lock held
    void Notify(int frame);
    void CopyToScreen(ID3D11Texture2D* picture, IDXGISwapChain1* chain);
    bool Missing(int frame) const { return !cache_.count(frame) && !failed_.count(frame); }

    core::VideoPtr video_;
    const int width_, height_;
    std::function<void(int)> ready_;
    RECT place_{};
    int capacity_ = 0;                  // how many pictures the cache holds
    int reach_ = 0;                     // how far ahead and behind to decode

    std::mutex mutex_;
    std::condition_variable wake_;
    std::map<int, Slot> cache_;         // exact pictures, by frame number
    std::map<int, Slot> standIns_;      // keyframes, never evicted
    std::set<int> failed_;
    int wanted_[2] = {-1, -1};
    unsigned version_[2] = {0, 0};      // counts changes of wanted_
    int urgent_ = 0;                    // previews waiting for their frame right now
    bool waiting_[2] = {false, false};  // whether this preview counts in urgent_
    bool quiet_ = false;
    std::atomic<bool> stop_{false};
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);

    std::thread threads_[3];
};

}  // namespace media
