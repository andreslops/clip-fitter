#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "core/video_info.h"
#include "media/audio.h"
#include "media/converter.h"
#include "media/gpu.h"

struct AVFrame;

namespace media {

class Decoder;

// Plays a video file with its sound into a swap chain, on a thread of its own: one picture per
// screen refresh, chosen by a clock that follows the sound card. Decoded pictures stay in
// graphics memory for a while, so stepping back and forth is immediate.
class PlayerEngine {
public:
    enum class State {
        Stopped,        // nothing happening
        Buffering,      // waiting for the first pictures before playing
        Playing,
        Still,          // decoding one picture to show while paused
    };

    // `changed` is called on the UI thread after the state or the picture on screen changed.
    explicit PlayerEngine(std::function<void()> changed);
    ~PlayerEngine();
    PlayerEngine(const PlayerEngine&) = delete;
    PlayerEngine& operator=(const PlayerEngine&) = delete;

    // Show this in the window; null if the graphics device cannot be used.
    IDXGISwapChain1* Chain() const { return chain_.Get(); }
    // The size in pixels of the area for the video; the picture is centred in it, and only
    // enlarged to fill it if `enlarge` says so.
    void SetArea(int width, int height, bool enlarge);
    // The size the chain has now, which follows SetArea a moment later.
    SIZE ChainSize() const {
        const unsigned long long size = chainSize_;
        return {(LONG)(size >> 32), (LONG)(size & 0xffffffff)};
    }

    // A new video (null for none) with its sound (may be null). Stops.
    void Load(core::VideoPtr video, std::shared_ptr<const Sound> sound);
    void SetSound(std::shared_ptr<const Sound> sound);
    void Play(int frame);
    // Shows one frame. With `progressive`, pictures passed on the way are shown too.
    void Show(int frame, bool progressive = false);
    void Stop();

    State Mode() const { return mode_; }
    int Frame() const { return shown_; }            // the frame on screen, or -1
    // Whether anything has been drawn into the chain at its present size.
    bool Presented() const { return presented_; }
    bool Ended() const { return ended_; }           // played to the end
    bool TakeEnded() { return ended_.exchange(false); }
    double SoundPosition();
    std::wstring SoundProblem() { return audio_.Problem(); }
    int Drawn() const { return drawn_; }
    int Dropped() const { return dropped_; }

private:
    struct Orders {
        bool load = false, sound = false, area = false;
        core::VideoPtr video;
        std::shared_ptr<const Sound> pcm;
        int width = 0, height = 0;
        bool enlarge = false;
        enum class Run { Same, Play, Show, Stop } run = Run::Same;
        int frame = 0;
        bool progressive = false;
    };

    void Give(const std::function<void(Orders&)>& order);
    void Run();

    // ---- on the player's thread
    bool TakeOrders();                  // false: quit
    void Fit();
    void SetState(State state);
    void Changed();
    int NextMissing() const;            // the next frame to decode, or -1
    void DecodeOne(int goal);
    void OnRefresh();                   // the screen is ready for the next picture
    void Draw(int frame);               // -1: black
    bool Have(int frame) const { return cache_.count(frame) != 0; }
    bool Settled(int frame) const { return Have(frame) || failed_.count(frame) != 0; }
    double ClockTime();
    int DueFrame();

    std::function<void()> changed_;
    ComPtr<IDXGISwapChain2> chain_;
    HANDLE refresh_ = nullptr;          // signalled when the screen can take a picture
    HANDLE command_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::mutex mutex_;
    Orders orders_;
    bool quit_ = false;
    std::atomic<State> mode_{State::Stopped};
    std::atomic<unsigned long long> chainSize_{0};      // width in the high half, height in the low
    std::atomic<int> shown_{-1}, drawn_{0}, dropped_{0};
    std::atomic<bool> presented_{false}, ended_{false}, posted_{false};
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);

    // Owned by the player's thread.
    core::VideoPtr video_;
    std::shared_ptr<const Sound> sound_;
    std::unique_ptr<Decoder> decoder_;
    bool usable_ = false;
    Converter converter_;
    Pace pace_;                         // so that a seek's picture is not queued behind its decoding
    AVFrame* frame_ = nullptr;
    std::map<int, ComPtr<ID3D11Texture2D>> cache_;
    std::set<int> failed_;
    int capacity_ = 8;
    int areaWidth_ = 16, areaHeight_ = 16;
    bool enlarge_ = false;
    RECT place_{};
    int target_ = 0;
    bool progressive_ = false;
    bool redraw_ = false;
    bool ready_ = false;                // the refresh signal has been taken, not yet used
    int latest_ = -1;                   // the last frame decoded
    // The playing clock.
    bool anchored_ = false;
    double clockTime_ = 0, clockAt_ = 0, startedAt_ = 0, checkedAt_ = 0;

    AudioOutput audio_;
    std::thread thread_;
};

}  // namespace media
