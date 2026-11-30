#pragma once
#include "core/video_info.h"

struct AVCodecContext;
struct AVFormatContext;
struct AVFrame;
struct AVPacket;

namespace media {

// Decodes the frames of a video in order, from any keyframe, on the graphics card when it can.
// Not thread safe: each thread that decodes has its own.
class Decoder {
public:
    struct Options {
        int extraFrames = 4;            // decoded pictures the caller holds on to
        bool keyFramesOnly = false;
    };

    explicit Decoder(core::VideoPtr video) : Decoder(std::move(video), Options{}) {}
    Decoder(core::VideoPtr video, const Options& options);
    ~Decoder();
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;

    bool Open();
    // Starts again at the keyframe at or before `frame`.
    bool Seek(int frame);
    // Decodes the next frame into `out` and returns its number; -1 at the end or on an error.
    int Next(AVFrame* out);

    // The number of the last frame decoded, or -1 just after a seek.
    int Position() const { return position_; }
    // Whether going on from here reaches `frame` at least as soon as seeking would.
    bool CanReach(int frame) const;

private:
    core::VideoPtr video_;
    Options options_;
    AVFormatContext* format_ = nullptr;
    AVCodecContext* codec_ = nullptr;
    AVPacket* packet_ = nullptr;
    int position_ = -1;
    int start_ = 0;             // the keyframe decoding started from
    bool draining_ = false, ended_ = false;
};

}  // namespace media
