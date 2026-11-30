#include "core/video_info.h"

#include <algorithm>
#include <cmath>

#include "core/util.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
}

namespace core {
namespace {

struct Input {
    AVFormatContext* format = nullptr;
    AVPacket* packet = av_packet_alloc();
    ~Input() {
        av_packet_free(&packet);
        avformat_close_input(&format);
    }
};

std::wstring Tag(const AVDictionary* tags, const char* key) {
    AVDictionaryEntry* entry = av_dict_get(tags, key, nullptr, 0);
    return entry ? Wide(entry->value) : L"";
}

AudioTrack ReadTrack(const AVStream* stream) {
    AudioTrack track;
    track.title = Tag(stream->metadata, "title");
    std::wstring handler = Tag(stream->metadata, "handler_name");
    // Handler names that recorders fill in by default say nothing about the track.
    for (const wchar_t* generic : {L"SoundHandler", L"SoundHandle", L"Sound Media Handler"})
        if (EqualsIgnoreCase(handler, generic)) handler.clear();
    // MP4 recorders such as NVIDIA's store the track's name under "name" rather than "title".
    std::wstring name = Tag(stream->metadata, "name");
    track.name = !track.title.empty() ? track.title : !name.empty() ? name : handler;
    return track;
}

int Rotation(const AVCodecParameters* codec) {
    const AVPacketSideData* data = av_packet_side_data_get(codec->coded_side_data, codec->nb_coded_side_data,
                                                           AV_PKT_DATA_DISPLAYMATRIX);
    if (!data) return 0;
    double angle = -av_display_rotation_get(reinterpret_cast<const int32_t*>(data->data));
    if (std::isnan(angle)) return 0;
    int quarter = (int)std::lround(angle / 90.0) % 4;
    return ((quarter + 4) % 4) * 90;
}

struct Frames {
    std::vector<double> pts, keys;
};

// The quick way, for MP4 and MOV without reordered (B) frames, which is what game recorders
// write: the file's index already lists every frame with its time. The first and last frames
// are read and compared with the index, so a file it does not describe falls back to a scan.
bool FromIndex(Input& input, AVStream* stream, Frames& frames) {
    int count = avformat_index_get_entries_count(stream);
    if (count < 1 || stream->codecpar->video_delay != 0 || !strstr(input.format->iformat->name, "mp4")) return false;
    if (stream->nb_frames > 0 && stream->nb_frames != count) return false;

    const double base = av_q2d(stream->time_base);
    std::vector<AVIndexEntry> index(count);
    for (int i = 0; i < count; ++i) {
        index[i] = *avformat_index_get_entry(stream, i);
        if (i && index[i].timestamp <= index[i - 1].timestamp) return false;
    }

    auto matches = [&](int from, int limit) {
        int i = from;
        while (i < from + limit && av_read_frame(input.format, input.packet) >= 0) {
            AVPacket* packet = input.packet;
            if (packet->stream_index == stream->index) {
                bool ok = i < count && packet->pts == packet->dts && packet->dts == index[i].timestamp &&
                          !!(packet->flags & AV_PKT_FLAG_KEY) == !!(index[i].flags & AVINDEX_KEYFRAME) &&
                          !!(packet->flags & AV_PKT_FLAG_DISCARD) == !!(index[i].flags & AVINDEX_DISCARD_FRAME);
                av_packet_unref(packet);
                if (!ok) return false;
                ++i;
            } else {
                av_packet_unref(packet);
            }
        }
        return i == std::min(from + limit, count);
    };
    if (!matches(0, 48)) return false;

    int lastKey = count - 1;
    while (lastKey > 0 && !(index[lastKey].flags & AVINDEX_KEYFRAME)) --lastKey;
    if (av_seek_frame(input.format, stream->index, index[lastKey].timestamp, AVSEEK_FLAG_BACKWARD) < 0) return false;
    if (!matches(lastKey, count - lastKey + 1)) return false;

    for (const AVIndexEntry& entry : index) {
        if (entry.flags & AVINDEX_DISCARD_FRAME) continue;      // cut off by an edit list
        double time = entry.timestamp * base;
        frames.pts.push_back(time);
        if (entry.flags & AVINDEX_KEYFRAME) frames.keys.push_back(time);
    }
    return true;
}

// The sure way: reads the timestamp of every packet of the video stream.
void ByScan(const std::string& path, int streamIndex, Frames& frames) {
    Input input;
    if (avformat_open_input(&input.format, path.c_str(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(input.format, nullptr) < 0 || streamIndex >= (int)input.format->nb_streams)
        throw Error(L"Could not read the frame timestamps.");
    for (unsigned i = 0; i < input.format->nb_streams; ++i)
        if ((int)i != streamIndex) input.format->streams[i]->discard = AVDISCARD_ALL;
    const double base = av_q2d(input.format->streams[streamIndex]->time_base);
    while (av_read_frame(input.format, input.packet) >= 0) {
        AVPacket* packet = input.packet;
        if (packet->stream_index == streamIndex && packet->pts != AV_NOPTS_VALUE && !(packet->flags & AV_PKT_FLAG_DISCARD)) {
            double time = packet->pts * base;
            frames.pts.push_back(time);
            if (packet->flags & AV_PKT_FLAG_KEY) frames.keys.push_back(time);
        }
        av_packet_unref(packet);
    }
}

}  // namespace

std::wstring AudioTrack::Describe(int number) const {
    if (name.empty()) return Format(L"track %d", number);
    std::wstring shown = name.size() > 40 ? name.substr(0, 37) + L"..." : name;
    return Format(L"track %d: ", number) + shown;
}

VideoPtr Video::Open(const std::wstring& file) {
    auto video = std::make_shared<Video>();
    video->path = FullPath(file);
    if (video->path.empty() || !FileExists(video->path)) throw Error(L"The file does not exist.\n\n" + file);
    const std::string utf8 = Utf8(video->path);

    av_log_set_level(AV_LOG_QUIET);
    Input input;
    int opened = avformat_open_input(&input.format, utf8.c_str(), nullptr, nullptr);
    if (opened >= 0) opened = avformat_find_stream_info(input.format, nullptr);
    if (opened < 0) {
        char message[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(opened, message, sizeof message);
        throw Error(video->path + L"\n\n" + Wide(message));
    }
    AVFormatContext* format = input.format;

    AVStream* stream = nullptr;
    for (unsigned i = 0; i < format->nb_streams; ++i) {
        AVStream* candidate = format->streams[i];
        if (candidate->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(candidate->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
            if (!stream) stream = candidate;
        } else if (candidate->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            video->audio.push_back(ReadTrack(candidate));
        }
    }
    if (!stream || stream->codecpar->width <= 0) throw Error(L"This file has no video stream.");

    const AVCodecParameters* codec = stream->codecpar;
    video->streamIndex = stream->index;
    video->codec = avcodec_get_name(codec->codec_id);
    video->width = codec->width;
    video->height = codec->height;
    video->rotation = Rotation(codec);
    video->fileStart = format->start_time == AV_NOPTS_VALUE ? 0 : format->start_time / (double)AV_TIME_BASE;
    video->size = format->pb ? avio_size(format->pb) : FileSize(video->path);
    video->bitrate = codec->bit_rate > 0 ? (double)codec->bit_rate : (double)format->bit_rate;
    video->hdr = codec->color_trc == AVCOL_TRC_SMPTE2084 || codec->color_trc == AVCOL_TRC_ARIB_STD_B67;

    auto colour = [&](const wchar_t* option, const char* name, bool known) {
        if (known && name && strcmp(name, "unknown") != 0) video->colourOptions.emplace_back(option, Wide(name));
    };
    colour(L"-color_range", av_color_range_name(codec->color_range), codec->color_range != AVCOL_RANGE_UNSPECIFIED);
    colour(L"-colorspace", av_color_space_name(codec->color_space), codec->color_space != AVCOL_SPC_UNSPECIFIED);
    colour(L"-color_trc", av_color_transfer_name(codec->color_trc), codec->color_trc != AVCOL_TRC_UNSPECIFIED);
    colour(L"-color_primaries", av_color_primaries_name(codec->color_primaries), codec->color_primaries != AVCOL_PRI_UNSPECIFIED);

    Frames frames;
    video->fromIndex = FromIndex(input, stream, frames);
    if (!video->fromIndex) {
        frames = {};
        ByScan(utf8, video->streamIndex, frames);
    }
    if (frames.pts.empty()) throw Error(L"Could not read the frame timestamps.");

    std::sort(frames.pts.begin(), frames.pts.end());
    video->pts = std::move(frames.pts);
    for (double key : frames.keys) {
        auto at = std::lower_bound(video->pts.begin(), video->pts.end(), key);
        if (at != video->pts.end() && *at == key) video->keyFrames.push_back((int)(at - video->pts.begin()));
    }
    std::sort(video->keyFrames.begin(), video->keyFrames.end());
    video->keyFrames.erase(std::unique(video->keyFrames.begin(), video->keyFrames.end()), video->keyFrames.end());

    const int count = video->Count();
    std::vector<double> gaps(count > 1 ? count - 1 : 0);
    video->times.resize(count);
    for (int i = 0; i < count; ++i) {
        video->times[i] = video->pts[i] - video->pts[0];
        if (i) gaps[i - 1] = video->pts[i] - video->pts[i - 1];
    }
    if (!gaps.empty()) {
        std::nth_element(gaps.begin(), gaps.begin() + gaps.size() / 2, gaps.end());
        video->frameTime = gaps[gaps.size() / 2];
    } else {
        video->frameTime = 1 / 30.0;
    }
    double span = video->pts.back() - video->pts.front();
    video->fps = span > 0 ? (count - 1) / span : 30.0;
    video->duration = video->times.back() + video->frameTime;
    return video;
}

int Video::KeyFrameBefore(int frame) const {
    auto after = std::upper_bound(keyFrames.begin(), keyFrames.end(), frame);
    return after == keyFrames.begin() ? 0 : *(after - 1);
}

int Video::FrameOfPts(double seconds) const {
    auto at = std::lower_bound(pts.begin(), pts.end(), seconds);
    int i = (int)(at - pts.begin());
    if (i == Count() || (i > 0 && seconds - pts[i - 1] < pts[i] - seconds)) --i;
    return std::abs(pts[i] - seconds) <= frameTime * 0.5 + 0.001 ? i : -1;
}

int Video::FrameAtStart(double seconds) const {
    int i = (int)(std::upper_bound(times.begin(), times.end(), seconds + 0.0006) - times.begin());
    return std::max(0, i - 1);
}

int Video::FrameAtEnd(double seconds) const {
    int i = (int)(std::lower_bound(times.begin(), times.end(), seconds - 0.0006) - times.begin());
    return std::max(0, i - 1);
}

double Video::SeekPosition(int frame) const { return std::max(0.0, pts[frame] - fileStart - 0.001); }

int Video::Clamp(int frame) const { return std::clamp(frame, 0, Count() - 1); }

}  // namespace core
