#pragma once
#include <windows.h>

#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/process.h"

// The player's sound: decoded whole into memory, so any moment can be played at once.
namespace media {

struct Sound {
    static constexpr int kRate = 48000;
    std::vector<float> samples;                         // left and right in turn
    size_t Frames() const { return samples.size() / 2; }
};

// Decodes every audio track of a file, mixed as if heard together. `start` is the timestamp
// of the video's first frame and `duration` its length. Returns nullptr when there is no
// audio; throws core::Error if it cannot be decoded, core::Cancelled when cancelled.
std::shared_ptr<const Sound> DecodeSound(const std::wstring& path, double start, double duration,
                                         const core::CancelToken* cancel);

// Plays a Sound on the default output device and tells how far it has got. All the work with
// the device happens on a thread of its own.
class AudioOutput {
public:
    AudioOutput();
    ~AudioOutput();
    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    void Play(std::shared_ptr<const Sound> sound, double fromSeconds);
    void Stop();
    // The moment (seconds into the sound) that is being heard, once playback has started.
    bool Position(double& seconds);
    // Why there is no sound, if the device could not be used.
    std::wstring Problem();

private:
    struct Device;

    void Run();

    std::mutex mutex_;
    HANDLE command_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::shared_ptr<const Sound> sound_;
    double from_ = 0;
    bool play_ = false, changed_ = false, quit_ = false;
    unsigned generation_ = 0;
    std::wstring problem_;
    // The last reading of the device's clock.
    unsigned heardGeneration_ = 0;
    double heard_ = -1;
    long long heardAt_ = 0;             // in 100 ns units, as the audio clock reports it

    std::thread thread_;
};

}  // namespace media
