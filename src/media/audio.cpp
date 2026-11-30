#include "media/audio.h"

#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <ksmedia.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

#include "core/util.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
}

namespace media {
namespace {

using Microsoft::WRL::ComPtr;

// ---- decoding

struct Track {
    AVCodecContext* codec = nullptr;
    SwrContext* resampler = nullptr;
    long long next = -1;                // where the next decoded sample goes
    ~Track() {
        avcodec_free_context(&codec);
        swr_free(&resampler);
    }
};

struct Reader {
    AVFormatContext* format = nullptr;
    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    std::vector<float> converted;
    ~Reader() {
        avformat_close_input(&format);
        av_packet_free(&packet);
        av_frame_free(&frame);
    }
};

// Resamples the frame just decoded to stereo at Sound::kRate and adds it to the mix.
void Add(Reader& reader, Track& track, double timeBase, double start, std::vector<float>& mix) {
    AVFrame* frame = reader.frame;
    if (!track.resampler) {
        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
        AVChannelLayout input{};
        if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&input, frame->ch_layout.nb_channels);
        else av_channel_layout_copy(&input, &frame->ch_layout);
        int result = swr_alloc_set_opts2(&track.resampler, &stereo, AV_SAMPLE_FMT_FLT, Sound::kRate, &input,
                                         (AVSampleFormat)frame->format, frame->sample_rate, 0, nullptr);
        av_channel_layout_uninit(&input);
        if (result < 0 || swr_init(track.resampler) < 0) throw core::Error(L"cannot convert the audio");
    }
    // Follow the timestamps, but do not move for the odd sample of rounding.
    if (frame->best_effort_timestamp != AV_NOPTS_VALUE) {
        long long at = std::llround((frame->best_effort_timestamp * timeBase - start) * Sound::kRate);
        if (track.next < 0 || std::llabs(at - track.next) > Sound::kRate / 100) track.next = at;
    }
    if (track.next == -1) track.next = 0;

    const int most = swr_get_out_samples(track.resampler, frame->nb_samples);
    reader.converted.resize((size_t)std::max(0, most) * 2);
    uint8_t* out = reinterpret_cast<uint8_t*>(reader.converted.data());
    const int count = swr_convert(track.resampler, &out, most, const_cast<const uint8_t**>(frame->extended_data),
                                  frame->nb_samples);
    const long long length = (long long)mix.size() / 2;
    for (int i = 0; i < count; ++i) {
        const long long at = track.next + i;
        if (at < 0 || at >= length) continue;
        mix[at * 2] += reader.converted[(size_t)i * 2];
        mix[at * 2 + 1] += reader.converted[(size_t)i * 2 + 1];
    }
    track.next += std::max(0, count);
}

// Keeps a mix of several tracks below full scale, turning it down smoothly around the peaks.
void Limit(std::vector<float>& mix) {
    constexpr float kLimit = 0.97f;
    constexpr float kAttack = 1.f / (0.005f * Sound::kRate);    // gain change per sample
    constexpr float kRelease = 1.f / (0.05f * Sound::kRate);
    const size_t frames = mix.size() / 2;
    std::vector<float> gain(frames, 1.f);
    bool any = false;
    for (size_t i = 0; i < frames; ++i) {
        const float peak = std::max(std::fabs(mix[i * 2]), std::fabs(mix[i * 2 + 1]));
        if (peak > kLimit) {
            gain[i] = kLimit / peak;
            any = true;
        }
    }
    if (!any) return;
    for (size_t i = frames - 1; i-- > 0;) gain[i] = std::min(gain[i], gain[i + 1] + kAttack);
    for (size_t i = 1; i < frames; ++i) gain[i] = std::min(gain[i], gain[i - 1] + kRelease);
    for (size_t i = 0; i < frames; ++i) {
        mix[i * 2] *= gain[i];
        mix[i * 2 + 1] *= gain[i];
    }
}

}  // namespace

std::shared_ptr<const Sound> DecodeSound(const std::wstring& path, double start, double duration,
                                         const core::CancelToken* cancel) {
    Reader reader;
    const std::string name = core::Utf8(path);
    if (avformat_open_input(&reader.format, name.c_str(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(reader.format, nullptr) < 0)
        throw core::Error(L"cannot read " + core::FileName(path));

    std::vector<std::unique_ptr<Track>> tracks(reader.format->nb_streams);
    int count = 0;
    for (unsigned i = 0; i < reader.format->nb_streams; ++i) {
        AVStream* stream = reader.format->streams[i];
        stream->discard = AVDISCARD_ALL;
        if (stream->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
        const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
        auto track = std::make_unique<Track>();
        track->codec = decoder ? avcodec_alloc_context3(decoder) : nullptr;
        if (!track->codec || avcodec_parameters_to_context(track->codec, stream->codecpar) < 0)
            throw core::Error(L"cannot decode the audio");
        track->codec->pkt_timebase = stream->time_base;
        if (avcodec_open2(track->codec, decoder, nullptr) < 0) throw core::Error(L"cannot decode the audio");
        stream->discard = AVDISCARD_DEFAULT;
        tracks[i] = std::move(track);
        ++count;
    }
    if (count == 0) return nullptr;

    auto sound = std::make_shared<Sound>();
    sound->samples.assign((size_t)std::max(0.0, std::ceil(duration * Sound::kRate)) * 2, 0.f);

    auto receive = [&](int index) {
        Track& track = *tracks[index];
        const double timeBase = av_q2d(reader.format->streams[index]->time_base);
        while (avcodec_receive_frame(track.codec, reader.frame) == 0) {
            Add(reader, track, timeBase, start, sound->samples);
            av_frame_unref(reader.frame);
        }
    };
    unsigned packets = 0;
    while (av_read_frame(reader.format, reader.packet) >= 0) {
        const int index = reader.packet->stream_index;
        if (index < (int)tracks.size() && tracks[index]) {
            avcodec_send_packet(tracks[index]->codec, reader.packet);
            receive(index);
        }
        av_packet_unref(reader.packet);
        if (++packets % 64 == 0 && cancel && cancel->Cancelled()) throw core::Cancelled{};
    }
    for (int i = 0; i < (int)tracks.size(); ++i) {
        if (!tracks[i]) continue;
        avcodec_send_packet(tracks[i]->codec, nullptr);
        receive(i);
    }
    if (count > 1) Limit(sound->samples);
    return sound;
}

// ---- playing

struct AudioOutput::Device {
    ComPtr<IAudioClient> client;
    ComPtr<IAudioRenderClient> render;
    ComPtr<IAudioClock> clock;
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    UINT32 size = 0;                    // the device buffer, in frames
    UINT64 frequency = 0;

    ~Device() {
        if (client) client->Stop();
        CloseHandle(ready);
    }

    bool Open() {
        ComPtr<IMMDeviceEnumerator> devices;
        ComPtr<IMMDevice> device;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) ||
            FAILED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) ||
            FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)))
            return false;
        WAVEFORMATEXTENSIBLE format{};
        format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        format.Format.nChannels = 2;
        format.Format.nSamplesPerSec = Sound::kRate;
        format.Format.wBitsPerSample = 32;
        format.Format.nBlockAlign = 8;
        format.Format.nAvgBytesPerSec = Sound::kRate * 8;
        format.Format.cbSize = sizeof format - sizeof format.Format;
        format.Samples.wValidBitsPerSample = 32;
        format.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
        format.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
        const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                            AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        return SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 400'000, 0, &format.Format, nullptr)) &&
               SUCCEEDED(client->SetEventHandle(ready)) && SUCCEEDED(client->GetBufferSize(&size)) &&
               SUCCEEDED(client->GetService(IID_PPV_ARGS(&render))) && SUCCEEDED(client->GetService(IID_PPV_ARGS(&clock))) &&
               SUCCEEDED(clock->GetFrequency(&frequency)) && frequency > 0;
    }

    // Tops up the device's buffer from `sound`, silence past its end.
    bool Fill(const Sound& sound, long long& cursor) {
        UINT32 queued = 0;
        if (FAILED(client->GetCurrentPadding(&queued))) return false;
        const UINT32 room = size - queued;
        if (room == 0) return true;
        BYTE* buffer = nullptr;
        if (FAILED(render->GetBuffer(room, &buffer))) return false;
        float* out = reinterpret_cast<float*>(buffer);
        const long long available = std::clamp<long long>((long long)sound.Frames() - cursor, 0, room);
        if (available > 0) std::copy_n(sound.samples.data() + cursor * 2, available * 2, out);
        std::fill(out + available * 2, out + (size_t)room * 2, 0.f);
        cursor += room;
        return SUCCEEDED(render->ReleaseBuffer(room, 0));
    }
};

AudioOutput::AudioOutput() { thread_ = std::thread([this] { Run(); }); }

AudioOutput::~AudioOutput() {
    {
        std::lock_guard lock(mutex_);
        quit_ = true;
    }
    SetEvent(command_);
    thread_.join();
    CloseHandle(command_);
}

void AudioOutput::Play(std::shared_ptr<const Sound> sound, double fromSeconds) {
    {
        std::lock_guard lock(mutex_);
        sound_ = std::move(sound);
        from_ = std::max(0.0, fromSeconds);
        play_ = true;
        changed_ = true;
        ++generation_;
    }
    SetEvent(command_);
}

void AudioOutput::Stop() {
    {
        std::lock_guard lock(mutex_);
        if (!play_) return;
        play_ = false;
        changed_ = true;
        ++generation_;
    }
    SetEvent(command_);
}

bool AudioOutput::Position(double& seconds) {
    std::lock_guard lock(mutex_);
    if (!play_ || heardGeneration_ != generation_ || heard_ < 0) return false;
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    const double since = (now.QuadPart * 1e7 / frequency.QuadPart - heardAt_) * 1e-7;
    seconds = heard_ + std::clamp(since, 0.0, 0.1);
    return true;
}

std::wstring AudioOutput::Problem() {
    std::lock_guard lock(mutex_);
    return problem_;
}

void AudioOutput::Run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD task = 0;
    HANDLE priority = AvSetMmThreadCharacteristicsW(L"Audio", &task);
    {
        std::unique_ptr<Device> device;
        std::shared_ptr<const Sound> sound;
        long long cursor = 0;
        double from = 0;
        bool playing = false;
        unsigned generation = 0;

        while (true) {
            HANDLE events[2] = {command_, device ? device->ready : command_};
            WaitForMultipleObjects(device ? 2 : 1, events, FALSE, playing ? 50 : INFINITE);
            bool restart = false;
            {
                std::lock_guard lock(mutex_);
                if (quit_) break;
                if (changed_) {
                    changed_ = false;
                    restart = true;
                    playing = play_;
                    sound = sound_;
                    from = from_;
                    generation = generation_;
                }
            }
            if (restart) {
                if (device && device->client) {
                    device->client->Stop();
                    device->client->Reset();
                }
                if (!playing || !sound) {
                    playing = false;
                    continue;
                }
                cursor = std::llround(from * Sound::kRate);
                // Open the device on first use, and again if it has gone away.
                bool started = false;
                for (int attempt = 0; attempt < 2 && !started; ++attempt) {
                    if (!device) {
                        device = std::make_unique<Device>();
                        if (!device->Open()) {
                            device.reset();
                            break;
                        }
                    }
                    long long start = cursor;
                    started = device->Fill(*sound, start) && SUCCEEDED(device->client->Start());
                    if (started) cursor = start;
                    else device.reset();
                }
                if (!started) {
                    playing = false;
                    std::lock_guard lock(mutex_);
                    problem_ = L"the sound device cannot be used";
                    continue;
                }
                std::lock_guard lock(mutex_);
                problem_.clear();
            }
            if (!playing || !device) continue;
            if (!device->Fill(*sound, cursor)) {
                device.reset();         // unplugged or changed: the next PLAY opens it again
                playing = false;
                continue;
            }
            UINT64 position = 0, at = 0;
            if (SUCCEEDED(device->clock->GetPosition(&position, &at)) && position > 0) {
                std::lock_guard lock(mutex_);
                heardGeneration_ = generation;
                heard_ = from + (double)position / device->frequency;
                heardAt_ = (long long)at;
            }
        }
    }
    if (priority) AvRevertMmThreadCharacteristics(priority);
    CoUninitialize();
}

}  // namespace media
