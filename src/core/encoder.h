#pragma once
#include <functional>
#include <string>
#include <vector>

#include "core/audio_mix.h"
#include "core/crop.h"
#include "core/process.h"
#include "core/video_info.h"

namespace core {

// The part of a video to copy, and the size the copy must fit in.
struct EncodeJob {
    VideoPtr video;
    int first = 0, last = 0;
    long long targetBytes = 0;
    AudioMix audio;
    Crop crop{};            // the part of the picture to keep; empty keeps all of it

    int Frames() const { return last - first + 1; }
    double Seconds() const { return video->EndTime(last) - video->StartTime(first); }
};

// The ways of encoding H.264, best first.
enum class H264Encoder {
    Nvenc,          // NVIDIA's hardware encoder
    NvencOlder,     // the same without the features older NVIDIA cards lack
    X264,           // on the CPU: works on any PC, but is slower
};

// Turns a selection into an H.264 copy that fits in the size limit.

// Below this the picture falls apart, so the job is refused instead.
constexpr int kMinVideoBitrate = 100'000;

// The encoder that works on this PC; chosen by CheckEncoder.
H264Encoder VideoEncoder();

// Returns an empty string when ffmpeg works and an H.264 encoder was chosen (the NVIDIA GPU if
// it can, otherwise x264 on the CPU), or what is wrong. Takes a moment: call it off the UI thread.
std::wstring CheckEncoder();

// (video bits/s, audio bits/s per track) for the job.
struct BitratePlan {
    int video = 0, audioEach = 0;
};
BitratePlan PlanBitrate(const EncodeJob& job);

// Encodes only the audio of the selection, exactly as the copy would have it.
void EncodeSoundOnly(const EncodeJob& job, int bitrateEach, const std::wstring& output, const CancelToken* cancel);

// Encodes the job to `output`, lowering the bitrate and trying again whenever the encoder
// overshoots the limit. Returns the size of the file written. `progress` is called with
// (fraction done, attempt number) from this thread.
long long Encode(const EncodeJob& job, const std::wstring& output,
                 const std::function<void(double, int)>& progress, const CancelToken* cancel);

}  // namespace core
