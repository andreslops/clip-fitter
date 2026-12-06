#pragma once
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace core {

// One audio stream of a video file. `name` is what to call it on screen (may be empty);
// `title` is the title tag, copied to the output.
struct AudioTrack {
    std::wstring name;
    std::wstring title;
    // A one-line description such as "track 2: Microphone".
    std::wstring Describe(int number) const;
};

// Stream information plus the timestamp of every frame, so cuts can land on exact frames.
// Frames are numbered from 0 here; the window shows them numbered from 1.
class Video {
public:
    // Reads a file. Throws Error if it is not a video that can be used.
    static std::shared_ptr<const Video> Open(const std::wstring& path);

    std::wstring path;
    int streamIndex = 0;
    std::string codec;
    int width = 0, height = 0;
    int rotation = 0;                   // degrees clockwise to turn the picture for display
    double fileStart = 0;
    long long size = 0;
    double bitrate = 0;
    bool hdr = false;
    std::vector<AudioTrack> audio;
    // Colour settings worth copying to the output, as (ffmpeg option, value).
    std::vector<std::pair<std::wstring, std::wstring>> colourOptions;

    std::vector<double> pts;            // presentation time of every frame, in seconds, sorted
    std::vector<double> times;          // frame times relative to the first frame
    std::vector<int> keyFrames;         // frame numbers where decoding can start, sorted
    double frameTime = 0, fps = 0, duration = 0;
    bool fromIndex = false;             // timestamps came from the file's index (no full read)

    int Count() const { return (int)pts.size(); }
    // The picture's size as it is displayed, turned the right way up.
    int ShownWidth() const { return rotation % 180 ? height : width; }
    int ShownHeight() const { return rotation % 180 ? width : height; }
    // The keyframe that decoding has to start from to reach this frame.
    int KeyFrameBefore(int frame) const;
    // The frame whose timestamp (in seconds, as in `pts`) is closest, or -1 if none is close.
    int FrameOfPts(double seconds) const;

    // ---- frame and time conversions
    double StartTime(int frame) const { return times[frame]; }
    // The moment at which this frame stops being shown.
    double EndTime(int frame) const { return frame + 1 < Count() ? times[frame + 1] : duration; }
    // The frame being shown at this time, for the start of a selection.
    int FrameAtStart(double seconds) const;
    // The last frame that starts before this time, for the end of a selection.
    int FrameAtEnd(double seconds) const;
    // Value for ffmpeg's -ss (before -i) that lands exactly on this frame.
    double SeekPosition(int frame) const;
    // Value for ffmpeg's -t that, with SeekPosition(first), ends after the last frame.
    double LengthFrom(int first, int last) const { return pts[0] - fileStart + EndTime(last) - SeekPosition(first); }
    int Clamp(int frame) const;
};

using VideoPtr = std::shared_ptr<const Video>;

}  // namespace core
