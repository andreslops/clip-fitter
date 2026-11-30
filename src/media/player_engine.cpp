#include "media/player_engine.h"

#include <avrt.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "core/util.h"
#include "media/decoder.h"

extern "C" {
#include <libavutil/frame.h>
}

namespace media {
namespace {

constexpr UINT kFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
constexpr long long kCacheBytes = 200'000'000;      // graphics memory for decoded pictures
constexpr int kAhead = 8;                           // frames decoded ahead while playing
constexpr int kBuffered = 3;                        // frames needed before playing starts

double Seconds() {
    static const double tick = [] {
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        return 1.0 / frequency.QuadPart;
    }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart * tick;
}

}  // namespace

PlayerEngine::PlayerEngine(std::function<void()> changed) : changed_(std::move(changed)) {
    Gpu& gpu = GetGpu();
    DXGI_SWAP_CHAIN_DESC1 description{};
    description.Width = areaWidth_;
    description.Height = areaHeight_;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 2;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    description.Flags = kFlags;
    {
        GpuLock lock(gpu.mutex);
        ComPtr<IDXGISwapChain1> chain;
        if (gpu.factory && SUCCEEDED(gpu.factory->CreateSwapChainForComposition(gpu.device.Get(), &description, nullptr, &chain)))
            chain.As(&chain_);
    }
    if (chain_) {
        chain_->SetMaximumFrameLatency(1);
        refresh_ = chain_->GetFrameLatencyWaitableObject();
        chainSize_ = (unsigned long long)areaWidth_ << 32 | areaHeight_;
    }
    thread_ = std::thread([this] { Run(); });
}

PlayerEngine::~PlayerEngine() {
    *alive_ = false;
    {
        std::lock_guard lock(mutex_);
        quit_ = true;
    }
    SetEvent(command_);
    thread_.join();
    if (refresh_) CloseHandle(refresh_);
    CloseHandle(command_);
}

// ---- orders (UI thread)

void PlayerEngine::Give(const std::function<void(Orders&)>& order) {
    {
        std::lock_guard lock(mutex_);
        order(orders_);
    }
    SetEvent(command_);
}

void PlayerEngine::SetArea(int width, int height, bool enlarge) {
    Give([&](Orders& o) {
        o.area = true;
        o.width = std::max(2, width);
        o.height = std::max(2, height);
        o.enlarge = enlarge;
    });
}

void PlayerEngine::Load(core::VideoPtr video, std::shared_ptr<const Sound> sound) {
    // The state is set here too, so that it reads right before the thread has caught up.
    mode_ = State::Stopped;
    shown_ = -1;
    Give([&](Orders& o) {
        o.load = true;
        o.video = std::move(video);
        o.sound = true;
        o.pcm = std::move(sound);
        o.run = Orders::Run::Stop;
    });
}

void PlayerEngine::SetSound(std::shared_ptr<const Sound> sound) {
    Give([&](Orders& o) {
        o.sound = true;
        o.pcm = std::move(sound);
    });
}

void PlayerEngine::Play(int frame) {
    mode_ = State::Buffering;
    ended_ = false;
    Give([&](Orders& o) {
        o.run = Orders::Run::Play;
        o.frame = frame;
    });
}

void PlayerEngine::Show(int frame, bool progressive) {
    mode_ = State::Still;
    ended_ = false;
    Give([&](Orders& o) {
        o.run = Orders::Run::Show;
        o.frame = frame;
        o.progressive = progressive;
    });
}

void PlayerEngine::Stop() {
    mode_ = State::Stopped;
    Give([&](Orders& o) { o.run = Orders::Run::Stop; });
}

double PlayerEngine::SoundPosition() {
    double seconds = 0;
    return audio_.Position(seconds) ? seconds : 0;
}

// ---- the player's thread

void PlayerEngine::Changed() {
    if (posted_.exchange(true)) return;         // one message on its way is enough
    core::PostToUi([this, alive = std::weak_ptr<bool>(alive_)] {
        auto still = alive.lock();
        if (!still || !*still) return;
        posted_ = false;
        changed_();
    });
}

void PlayerEngine::SetState(State state) {
    {
        // An order not yet taken up decides the state, not what happened before it.
        std::lock_guard lock(mutex_);
        if (orders_.run != Orders::Run::Same) return;
        mode_ = state;
    }
    Changed();
}

bool PlayerEngine::TakeOrders() {
    Orders orders;
    {
        std::lock_guard lock(mutex_);
        if (quit_) return false;
        orders = std::move(orders_);
        orders_ = {};
    }
    if (orders.area) {
        enlarge_ = orders.enlarge;
        if (orders.width != areaWidth_ || orders.height != areaHeight_) {
            areaWidth_ = orders.width;
            areaHeight_ = orders.height;
            if (chain_) {
                GpuLock lock(GetGpu().mutex);
                if (SUCCEEDED(chain_->ResizeBuffers(0, areaWidth_, areaHeight_, DXGI_FORMAT_UNKNOWN, kFlags)))
                    chainSize_ = (unsigned long long)areaWidth_ << 32 | areaHeight_;
            }
            presented_ = false;
            redraw_ = true;
            Changed();              // the window lines its picture up with the new size
        }
        Fit();
    }
    if (orders.load) {
        audio_.Stop();
        video_ = std::move(orders.video);
        decoder_.reset();
        cache_.clear();
        failed_.clear();
        latest_ = -1;
        shown_ = -1;
        redraw_ = true;
        Fit();
    }
    if (orders.sound) {
        audio_.Stop();
        sound_ = std::move(orders.pcm);
    }
    if (orders.run != Orders::Run::Same) {
        audio_.Stop();
        progressive_ = orders.progressive;
        target_ = video_ ? video_->Clamp(orders.frame) : 0;
        State next = State::Stopped;
        if (video_ && orders.run == Orders::Run::Play) next = State::Buffering;
        if (video_ && orders.run == Orders::Run::Show) next = State::Still;
        latest_ = -1;
        std::lock_guard lock(mutex_);
        if (orders_.run == Orders::Run::Same) mode_ = next;
    }
    return true;
}

void PlayerEngine::Fit() {
    RECT place{0, 0, areaWidth_, areaHeight_};
    if (video_) place = FitInside(video_->width, video_->height, video_->rotation, areaWidth_, areaHeight_, enlarge_);
    const bool resized = place.right - place.left != place_.right - place_.left ||
                         place.bottom - place.top != place_.bottom - place_.top;
    place_ = place;
    if (!resized) return;
    cache_.clear();                 // pictures are kept at the size they are shown
    const long long bytes = 4LL * (place.right - place.left) * (place.bottom - place.top);
    capacity_ = (int)std::clamp<long long>(kCacheBytes / std::max(1LL, bytes), kAhead + 4, 240);
}

int PlayerEngine::NextMissing() const {
    if (!video_) return -1;
    const int last = video_->Count() - 1;
    int first = -1, count = 1;
    switch (mode_.load()) {
        case State::Still: first = target_; break;
        case State::Buffering: first = target_, count = kAhead; break;
        case State::Playing: first = std::max(0, (int)shown_), count = kAhead; break;
        case State::Stopped:
            if (redraw_) first = shown_;        // to paint it again at a new size
            break;
    }
    if (first < 0) return -1;
    for (int i = first; i <= std::min(last, first + count - 1); ++i)
        if (!Settled(i)) return i;
    return -1;
}

void PlayerEngine::DecodeOne(int goal) {
    if (!decoder_) {
        Decoder::Options options;
        options.extraFrames = 2;
        decoder_ = std::make_unique<Decoder>(video_, options);
        usable_ = decoder_->Open();
    }
    if (!usable_) {
        failed_.insert(goal);
        return;
    }
    if (!decoder_->CanReach(goal)) decoder_->Seek(goal);
    if (!frame_) frame_ = av_frame_alloc();
    const int frame = decoder_->Next(frame_);

    // Keep the frames on the way too, so that stepping back finds them. While the seek bar is
    // being dragged, every few of them are also shown, so the picture follows the pointer.
    const bool onTheWay = progressive_ && mode_ == State::Still && (latest_ < 0 || frame - latest_ >= 6);
    if (frame >= 0 && !Have(frame) && (frame >= goal - capacity_ / 2 || onTheWay)) {
        ComPtr<ID3D11Texture2D> texture;
        if ((int)cache_.size() >= capacity_) {
            // Drop the picture furthest from where we are (which is always an end of the map).
            const int here = mode_ == State::Playing ? std::max(0, (int)shown_) : goal;
            auto lowest = cache_.begin();
            auto highest = std::prev(cache_.end());
            auto furthest = here - lowest->first >= highest->first - here ? lowest : highest;
            if (furthest->first == shown_ && cache_.size() > 1)
                furthest = furthest == lowest ? highest : lowest;
            texture = furthest->second;
            cache_.erase(furthest);
        }
        if (!texture) texture = CreatePictureTexture(place_.right - place_.left, place_.bottom - place_.top);
        const RECT whole{0, 0, place_.right - place_.left, place_.bottom - place_.top};
        GpuLock lock(GetGpu().mutex);
        if (converter_.Draw(frame_, video_->rotation, texture.Get(), whole)) {
            cache_[frame] = texture;
            latest_ = frame;
        }
    }
    if ((frame < 0 || frame >= goal) && !Have(goal)) failed_.insert(goal);     // it cannot be decoded
    pace_.FrameSubmitted(mode_ == State::Still ? Pace::kWaitedFor : Pace::kBackground);
    av_frame_unref(frame_);
}

void PlayerEngine::Draw(int frame) {
    if (!chain_) return;
    Gpu& gpu = GetGpu();
    GpuLock lock(gpu.mutex);
    ComPtr<ID3D11Texture2D> back;
    ComPtr<ID3D11RenderTargetView> view;
    if (FAILED(chain_->GetBuffer(0, IID_PPV_ARGS(&back))) ||
        FAILED(gpu.device->CreateRenderTargetView(back.Get(), nullptr, &view)))
        return;
    const float black[4] = {0, 0, 0, 1};
    gpu.context->ClearRenderTargetView(view.Get(), black);
    auto found = cache_.find(frame);
    if (found != cache_.end())
        gpu.context->CopySubresourceRegion(back.Get(), 0, place_.left, place_.top, 0, found->second.Get(), 0, nullptr);
    chain_->Present(1, 0);
    ready_ = false;
    if (!presented_.exchange(true)) Changed();
}

double PlayerEngine::ClockTime() {
    const double now = Seconds();
    const double start = video_->StartTime(target_);
    double heard = 0;
    const bool hearing = sound_ && audio_.Position(heard);
    if (!anchored_) {
        // Wait (briefly) for the sound to be heard, then start the clock from where it is, on a
        // frame boundary so that each screen refresh falls squarely within one frame.
        if (sound_ && !(hearing && heard > start) && now - startedAt_ < 0.3 && audio_.Problem().empty()) return start;
        const double at = hearing ? std::max(start, heard) : start;
        int frame = video_->FrameAtStart(at);
        if (frame + 1 < video_->Count() && video_->StartTime(frame + 1) - at < at - video_->StartTime(frame)) ++frame;
        anchored_ = true;
        clockTime_ = video_->StartTime(std::max(target_, frame));
        clockAt_ = checkedAt_ = now;
    }
    double time = clockTime_ + (now - clockAt_);
    // Follow the sound card in whole frames, and only when the difference is worth it.
    if (hearing && now - checkedAt_ > 0.25) {
        checkedAt_ = now;
        const double drift = heard - time;
        const double frame = video_->frameTime;
        if (std::fabs(drift) > 0.2) {
            clockTime_ += drift;
            time += drift;
        } else if (std::fabs(drift) > std::max(0.025, frame)) {
            clockTime_ += std::copysign(frame, drift);
            time += std::copysign(frame, drift);
        }
    }
    return time;
}

int PlayerEngine::DueFrame() {
    const double time = ClockTime();
    // Aim at the middle of a refresh, so that small timing differences change nothing.
    return video_->FrameAtStart(time + std::min(0.008, video_->frameTime / 2));
}

void PlayerEngine::OnRefresh() {
    const State mode = mode_;
    if (mode == State::Stopped) {
        if (redraw_ && (shown_ < 0 || Settled(shown_))) {
            redraw_ = false;
            Draw(shown_);
        }
        return;
    }
    if (mode == State::Still) {
        if (Settled(target_)) {
            if (Have(target_)) {
                shown_ = target_;
                ++drawn_;
                Draw(target_);
            }
            redraw_ = false;
            SetState(State::Stopped);
            Changed();
        } else if (progressive_ && latest_ >= 0 && latest_ != shown_ && Have(latest_)) {
            shown_ = latest_;
            Draw(latest_);
        }
        return;
    }
    if (mode == State::Buffering) {
        const int last = std::min(video_->Count() - 1, target_ + kBuffered - 1);
        for (int i = target_; i <= last; ++i)
            if (!Settled(i)) return;
        redraw_ = false;
        shown_ = target_;
        anchored_ = false;
        startedAt_ = Seconds();
        if (sound_) audio_.Play(sound_, video_->StartTime(target_));
        ++drawn_;
        Draw(target_);
        SetState(State::Playing);
        return;
    }

    // Playing: the newest picture that is due, or the same one again.
    const int due = DueFrame();
    int next = shown_;
    for (int i = due; i > shown_; --i) {
        if (Have(i)) {
            next = i;
            break;
        }
    }
    if (next != shown_) {
        dropped_ += std::max(0, next - (int)shown_ - 1);       // too late to be worth showing
        shown_ = next;
        ++drawn_;
        Draw(next);
        Changed();
    } else {
        // Nothing newer: if the decoder has fallen far behind, show frames from where it is.
        Draw(shown_);
        if (due > shown_ + kAhead && Settled(shown_ + 1)) {
            int newest = shown_;
            for (int i = shown_ + 1; i <= due && Settled(i); ++i)
                if (Have(i)) newest = i;
            if (newest == shown_) newest = shown_ + 1;         // skip what cannot be decoded
            shown_ = newest;
        }
    }
    const bool nothingLater = cache_.upper_bound(shown_) == cache_.end() && NextMissing() < 0;
    if (ClockTime() >= video_->duration && (shown_ >= video_->Count() - 1 || nothingLater)) {
        audio_.Stop();
        ended_ = true;
        SetState(State::Stopped);
    }
}

void PlayerEngine::Run() {
    DWORD task = 0;
    HANDLE priority = AvSetMmThreadCharacteristicsW(L"Playback", &task);
    while (TakeOrders()) {
        if (!ready_ && refresh_) ready_ = WaitForSingleObjectEx(refresh_, 0, FALSE) == WAIT_OBJECT_0;

        const State mode = mode_;
        const bool showing = mode != State::Stopped || redraw_;
        if (ready_ && showing && video_) {
            OnRefresh();
        } else if (ready_ && redraw_ && !video_) {
            redraw_ = false;
            Draw(-1);
        }

        const int missing = NextMissing();
        if (missing >= 0) {
            DecodeOne(missing);
            continue;               // and look for new orders and the next refresh
        }
        // Nothing to decode: wait for an order or for the screen.
        const bool idle = mode_ == State::Stopped && !redraw_;
        if (idle || !refresh_) {
            WaitForSingleObject(command_, idle ? INFINITE : 10);
        } else if (!ready_) {
            HANDLE handles[2] = {command_, refresh_};
            const DWORD woken = WaitForMultipleObjects(2, handles, FALSE, 100);
            // After a timeout carry on too: a screen that never answers must not stop playback.
            if (woken == WAIT_OBJECT_0 + 1 || (woken == WAIT_TIMEOUT && mode_ != State::Stopped)) ready_ = true;
        } else {
            WaitForSingleObject(command_, 2);
        }
    }
    audio_.Stop();
    cache_.clear();
    decoder_.reset();
    av_frame_free(&frame_);
    if (priority) AvRevertMmThreadCharacteristics(priority);
}

}  // namespace media
