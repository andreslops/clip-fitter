#include "media/preview_engine.h"

#include <algorithm>
#include <climits>
#include <cstdlib>

#include "core/util.h"
#include "media/converter.h"
#include "media/decoder.h"

extern "C" {
#include <libavutil/frame.h>
}

namespace media {
namespace {

constexpr long long kCacheBytes = 160'000'000;      // graphics memory for exact pictures
// A large window's pictures may take up to twice that, to still hold enough of them to step
// through without waiting.
constexpr long long kEnoughPictures = 150, kLargeCacheBytes = 2 * kCacheBytes;
constexpr long long kStandInBytes = 40'000'000;     // and for the keyframe stand-ins
constexpr int kMostAhead = 90;                      // frames to decode ahead of and behind a preview

struct Frame {
    AVFrame* frame = av_frame_alloc();
    ~Frame() { av_frame_free(&frame); }
};

}  // namespace

PreviewEngine::PreviewEngine(core::VideoPtr video, int width, int height, std::function<void(int side)> ready)
    : video_(std::move(video)), width_(std::max(1, width)), height_(std::max(1, height)), ready_(std::move(ready)) {
    place_ = {0, 0, width_, height_};
    const long long bytes = 4LL * width_ * height_;
    const long long fits = std::max(kCacheBytes / bytes, std::min(kEnoughPictures, kLargeCacheBytes / bytes));
    capacity_ = (int)std::clamp<long long>(fits, 40, 600);
    reach_ = std::min(kMostAhead, capacity_ / 5);       // two previews, ahead and behind, plus room
    threads_[0] = std::thread([this] { Serve(0); });
    threads_[1] = std::thread([this] { Serve(1); });
    threads_[2] = std::thread([this] { DecodeKeyFrames(); });
}

PreviewEngine::~PreviewEngine() {
    *alive_ = false;
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    for (std::thread& thread : threads_) thread.join();
}

void PreviewEngine::Want(int side, int frame) {
    {
        std::lock_guard lock(mutex_);
        frame = video_->Clamp(frame);
        if (wanted_[side] == frame) return;
        wanted_[side] = frame;
        ++version_[side];
    }
    wake_.notify_all();
}

void PreviewEngine::SetQuiet(bool quiet) {
    {
        std::lock_guard lock(mutex_);
        quiet_ = quiet;
    }
    wake_.notify_all();
}

// ---- showing pictures (UI thread)

void PreviewEngine::CopyToScreen(ID3D11Texture2D* picture, IDXGISwapChain1* chain) {
    Gpu& gpu = GetGpu();
    GpuLock lock(gpu.mutex);
    ComPtr<ID3D11Texture2D> back;
    if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&back)))) return;
    gpu.context->CopyResource(back.Get(), picture);
    chain->Present(0, 0);
}

bool PreviewEngine::Present(int frame, IDXGISwapChain1* chain) {
    std::lock_guard lock(mutex_);
    auto found = cache_.find(frame);
    if (found == cache_.end()) return false;
    CopyToScreen(found->second.texture.Get(), chain);
    return true;
}

int PreviewEngine::PresentNearest(int frame, IDXGISwapChain1* chain) {
    std::lock_guard lock(mutex_);
    int best = -1, distance = INT_MAX;
    ID3D11Texture2D* picture = nullptr;
    for (const std::map<int, Slot>* pictures : {&cache_, &standIns_}) {
        auto after = pictures->lower_bound(frame);
        auto consider = [&](std::map<int, Slot>::const_iterator at) {
            if (std::abs(at->first - frame) >= distance) return;
            best = at->first;
            distance = std::abs(at->first - frame);
            picture = at->second.texture.Get();
        };
        if (after != pictures->end()) consider(after);
        if (after != pictures->begin()) consider(std::prev(after));
    }
    if (picture) CopyToScreen(picture, chain);
    return best;
}

bool PreviewEngine::Failed(int frame) {
    std::lock_guard lock(mutex_);
    return failed_.count(frame) != 0;
}

int PreviewEngine::ReadyCount() {
    std::lock_guard lock(mutex_);
    return (int)cache_.size();
}

// ---- deciding what to decode

int PreviewEngine::FirstMissing(int from, int to, int direction) const {
    for (int i = from; direction > 0 ? i <= to : i >= to; i += direction)
        if (Missing(i)) return i;
    return -1;
}

int PreviewEngine::NextGoal(int side, bool& urgent) {
    const int wanted = wanted_[side];
    urgent = wanted >= 0 && Missing(wanted);
    if (waiting_[side] != urgent) {
        waiting_[side] = urgent;
        urgent_ += urgent ? 1 : -1;
        if (urgent_ == 0) wake_.notify_all();       // the others may carry on
    }
    if (urgent) return wanted;
    // Decoding ahead waits while a preview is waiting for its frame.
    if (wanted < 0 || quiet_ || urgent_ > 0) return -1;

    // Ahead first: decoding simply carries on.
    const int last = video_->Count() - 1;
    if (wanted < last) {
        int ahead = FirstMissing(wanted + 1, std::min(last, wanted + reach_), 1);
        if (ahead >= 0) return ahead;
    }
    // Behind means going back to a keyframe, so only once the pictures there run low, and then
    // all of them at once.
    if (wanted > 0) {
        const int first = std::max(0, wanted - reach_);
        const int nearest = FirstMissing(wanted - 1, first, -1);
        if (nearest >= 0 && wanted - nearest <= reach_ / 2) return FirstMissing(first, wanted - 1, 1);
    }
    return -1;
}

// ---- decoding

void PreviewEngine::Notify(int frame) {
    bool sides[2];
    {
        std::lock_guard lock(mutex_);
        sides[0] = wanted_[0] == frame;
        sides[1] = wanted_[1] == frame;
    }
    for (int side = 0; side < 2; ++side) {
        if (!sides[side]) continue;
        core::PostToUi([this, side, alive = std::weak_ptr<bool>(alive_)] {
            auto still = alive.lock();
            if (still && *still) ready_(side);
        });
    }
}

void PreviewEngine::Keep(Converter& converter, const AVFrame* decoded, int frame, bool standIn) {
    ComPtr<ID3D11Texture2D> texture;
    {
        std::lock_guard lock(mutex_);
        if ((standIn ? standIns_ : cache_).count(frame)) return;
        if (!standIn && (int)cache_.size() >= capacity_) {
            // Make room by dropping the picture furthest from both previews.
            auto distance = [this](int f) {
                int a = wanted_[0] < 0 ? INT_MAX : std::abs(f - wanted_[0]);
                int b = wanted_[1] < 0 ? INT_MAX : std::abs(f - wanted_[1]);
                return std::min(a, b);
            };
            auto furthest = std::max_element(cache_.begin(), cache_.end(), [&](const auto& x, const auto& y) {
                return distance(x.first) < distance(y.first);
            });
            if (distance(furthest->first) <= distance(frame)) return;
            texture = furthest->second.texture;
            cache_.erase(furthest);
        }
    }
    if (!texture) texture = CreatePictureTexture(width_, height_);
    {
        GpuLock lock(GetGpu().mutex);
        if (!converter.Draw(decoded, video_->rotation, texture.Get(), place_)) return;
    }
    {
        std::lock_guard lock(mutex_);
        (standIn ? standIns_ : cache_)[frame] = Slot{texture};
    }
    if (!standIn) Notify(frame);
}

void PreviewEngine::Serve(int side) {
    Decoder::Options options;
    options.extraFrames = 2;
    Decoder decoder(video_, options);
    Converter converter;
    Pace pace;
    Frame decoded;
    bool opened = false, usable = false;
    int goal = -1;
    bool retried = false;       // started further back because decoding went past the goal

    while (!stop_) {
        bool urgent = false;
        int next;
        {
            std::unique_lock lock(mutex_);
            next = NextGoal(side, urgent);
            if (next < 0) {
                if (!stop_) wake_.wait(lock);
                continue;
            }
        }
        if (!opened) {
            opened = true;
            usable = decoder.Open();
        }
        auto giveUp = [this](int frame) {
            {
                std::lock_guard lock(mutex_);
                failed_.insert(frame);
            }
            Notify(frame);
        };
        if (!usable) {
            giveUp(next);
            continue;
        }
        if (next != goal) {
            goal = next;
            retried = false;
        }
        if (!retried && !decoder.CanReach(goal)) decoder.Seek(goal);

        const int frame = decoder.Next(decoded.frame);
        if (frame >= 0) {
            bool useful;
            {
                std::lock_guard lock(mutex_);
                useful = frame == goal || (wanted_[0] >= 0 && std::abs(frame - wanted_[0]) <= reach_) ||
                         (wanted_[1] >= 0 && std::abs(frame - wanted_[1]) <= reach_);
            }
            if (useful) Keep(converter, decoded.frame, frame, false);
            pace.FrameSubmitted(urgent ? Pace::kWaitedFor : Pace::kBackground);
        }
        bool missed;
        {
            std::lock_guard lock(mutex_);
            missed = (frame < 0 || frame >= goal) && Missing(goal);
        }
        if (!missed) {
            if (frame >= goal) retried = false;
            continue;
        }
        // The decoder went past the goal: try once from the keyframe before. (If it reached the
        // goal and there is still no picture, the graphics card could not draw it.)
        if (!retried && frame != goal && video_->KeyFrameBefore(goal) > 0) {
            retried = true;
            decoder.Seek(video_->KeyFrameBefore(goal) - 1);
            continue;
        }
        retried = false;
        giveUp(goal);
    }
}

void PreviewEngine::DecodeKeyFrames() {
    const std::vector<int>& keys = video_->keyFrames;
    if (keys.size() < 2) return;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

    const long long bytes = 4LL * width_ * height_;
    const size_t most = (size_t)std::clamp<long long>(kStandInBytes / bytes, 20, 400);
    const size_t step = (keys.size() + most - 1) / most;        // spread evenly over the video

    Decoder::Options options;
    options.keyFramesOnly = true;
    options.extraFrames = 2;
    Decoder decoder(video_, options);
    if (!decoder.Open()) return;
    Converter converter;
    Pace pace;
    Frame decoded;
    bool sought = false;
    for (size_t i = 0; i < keys.size() && !stop_; i += step) {
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || (urgent_ == 0 && !quiet_); });
        }
        if (stop_) return;
        // Keyframes next to each other follow by themselves; otherwise jump to the next one.
        if (step > 1 || !sought) {
            decoder.Seek(keys[i]);
            sought = true;
        }
        const int frame = decoder.Next(decoded.frame);
        if (frame >= 0) Keep(converter, decoded.frame, frame, true);
        else if (step == 1) return;
        pace.FrameSubmitted(Pace::kBackground);
    }
}

}  // namespace media
