#include "media/decoder.h"

#include <cmath>

#include "core/util.h"
#include "media/gpu.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace media {
namespace {

AVPixelFormat PreferGraphicsCard(AVCodecContext* codec, const AVPixelFormat* formats) {
    for (const AVPixelFormat* format = formats; *format != AV_PIX_FMT_NONE; ++format)
        if (*format == AV_PIX_FMT_D3D11 && codec->hw_device_ctx) return *format;
    return avcodec_default_get_format(codec, formats);
}

}  // namespace

Decoder::Decoder(core::VideoPtr video, const Options& options) : video_(std::move(video)), options_(options) {}

Decoder::~Decoder() {
    avcodec_free_context(&codec_);
    avformat_close_input(&format_);
    av_packet_free(&packet_);
}

bool Decoder::Open() {
    const std::string path = core::Utf8(video_->path);
    if (avformat_open_input(&format_, path.c_str(), nullptr, nullptr) < 0) return false;
    const int index = video_->streamIndex;
    // MP4 and MKV describe their streams up front; looking further would only cost time.
    if (index >= (int)format_->nb_streams || format_->streams[index]->codecpar->width <= 0) {
        if (avformat_find_stream_info(format_, nullptr) < 0 || index >= (int)format_->nb_streams) return false;
    }
    for (unsigned i = 0; i < format_->nb_streams; ++i)
        format_->streams[i]->discard = (int)i == index ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    AVStream* stream = format_->streams[index];
    if (options_.keyFramesOnly) stream->discard = AVDISCARD_NONKEY;

    const AVCodecID id = stream->codecpar->codec_id;
    Gpu& gpu = GetGpu();
    // FFmpeg's own AV1 decoder only works with the graphics card.
    const AVCodec* decoder = id == AV_CODEC_ID_AV1 && gpu.decoding ? avcodec_find_decoder_by_name("av1")
                                                                   : avcodec_find_decoder(id);
    if (!decoder) return false;
    codec_ = avcodec_alloc_context3(decoder);
    if (!codec_ || avcodec_parameters_to_context(codec_, stream->codecpar) < 0) return false;
    codec_->pkt_timebase = stream->time_base;
    if (options_.keyFramesOnly) codec_->skip_frame = AVDISCARD_NONKEY;

    bool onCard = false;
    for (int i = 0; gpu.decoding; ++i) {
        const AVCodecHWConfig* config = avcodec_get_hw_config(decoder, i);
        if (!config) break;
        if (config->device_type == AV_HWDEVICE_TYPE_D3D11VA && (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) {
            codec_->hw_device_ctx = av_buffer_ref(gpu.decoding);
            codec_->get_format = PreferGraphicsCard;
            codec_->extra_hw_frames = options_.extraFrames;
            onCard = true;
            break;
        }
    }
    if (onCard) {
        codec_->thread_count = 1;           // the card does the work
    } else {
        codec_->thread_count = 0;           // one per processor core
        codec_->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    }
    if (avcodec_open2(codec_, decoder, nullptr) < 0) return false;
    packet_ = av_packet_alloc();
    return packet_ != nullptr;
}

bool Decoder::Seek(int frame) {
    const AVStream* stream = format_->streams[video_->streamIndex];
    const int key = video_->KeyFrameBefore(video_->Clamp(frame));
    const long long timestamp = std::llround(video_->pts[key] / av_q2d(stream->time_base));
    const bool sought = av_seek_frame(format_, video_->streamIndex, timestamp, AVSEEK_FLAG_BACKWARD) >= 0;
    avcodec_flush_buffers(codec_);
    position_ = -1;
    start_ = key;
    draining_ = ended_ = false;
    return sought;
}

bool Decoder::CanReach(int frame) const {
    if (ended_) return false;
    const int at = position_ >= 0 ? position_ : start_ - 1;
    // Seeking back to the keyframe only pays off when it lies ahead of where we are.
    return frame > at && (video_->KeyFrameBefore(frame) <= at + 1 || frame - at <= 8);
}

int Decoder::Next(AVFrame* out) {
    int failures = 0;
    while (!ended_) {
        av_frame_unref(out);
        int result = avcodec_receive_frame(codec_, out);
        if (result == 0) {
            long long timestamp = out->best_effort_timestamp;
            if (timestamp == AV_NOPTS_VALUE) continue;
            int frame = video_->FrameOfPts(timestamp * av_q2d(format_->streams[video_->streamIndex]->time_base));
            if (frame < 0) continue;        // cut off by an edit list
            position_ = frame;
            return frame;
        }
        if (result != AVERROR(EAGAIN) || draining_) break;

        result = av_read_frame(format_, packet_);
        if (result < 0) {
            draining_ = true;               // get the last pictures out of the decoder
            avcodec_send_packet(codec_, nullptr);
            continue;
        }
        if (packet_->stream_index == video_->streamIndex &&
            (!options_.keyFramesOnly || (packet_->flags & AV_PKT_FLAG_KEY))) {
            if (avcodec_send_packet(codec_, packet_) < 0 && ++failures > 64) {
                av_packet_unref(packet_);
                break;                      // nothing here can be decoded
            }
        }
        av_packet_unref(packet_);
    }
    ended_ = true;
    return -1;
}

}  // namespace media
