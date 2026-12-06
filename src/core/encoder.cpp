#include "core/encoder.h"

#include <atomic>
#include <cmath>
#include <cstdlib>

#include "core/util.h"

namespace core {
namespace {

// With two passes, the share of the progress bar given to the first.
constexpr double kFirstPassShare = 0.35;
constexpr int kMaxAttempts = 6;
// Share of the size limit planned for, leaving room for the container.
constexpr double kSizeMargin = 0.965;
// The same for x264, which lands closer to its target and so needs more headroom.
constexpr double kSizeMarginX264 = 0.95;
// The rate-control buffer, in seconds of video bitrate. The bitrate never peaks above the
// average, so the video can come out at most this much larger than planned. Letting it peak
// higher made 3-10 s selections of fast footage overshoot by up to 20%, which meant a second
// encode almost every time; capping it measured the same quality (VMAF).
constexpr double kBufferSeconds = 0.5;
// Stops boosted or mixed audio from clipping.
const wchar_t* const kLimiter = L"alimiter=limit=0.97:level=disabled:latency=1";

std::atomic<H264Encoder> g_encoder{H264Encoder::Nvenc};

double Margin() { return VideoEncoder() == H264Encoder::X264 ? kSizeMarginX264 : kSizeMargin; }

using Arguments = std::vector<std::wstring>;

void Add(Arguments& to, std::initializer_list<std::wstring> values) { to.insert(to.end(), values); }
void Add(Arguments& to, const Arguments& values) { to.insert(to.end(), values.begin(), values.end()); }

// AAC bitrate per output track, lower when the size budget is tight.
int AudioBitrateEach(int tracks, long long targetBytes, double seconds) {
    if (tracks == 0) return 0;
    double share = targetBytes * 8 / seconds * 0.12 / tracks;
    return (int)std::clamp(share, 48'000.0, 192'000.0);
}

// Arguments that select, level and mix the audio tracks.
Arguments AudioArguments(const Video& video, const AudioMix& audio, int bitrateEach) {
    std::vector<int> kept = audio.Kept();
    if (kept.empty()) return {L"-an"};

    bool mixing = audio.mix && kept.size() > 1;
    Arguments filters, maps, mixInputs;
    for (int track : kept) {
        double gain = audio.volume[track] * audio.master;
        if (!mixing && std::abs(gain - 1) < 1e-6) {
            maps.push_back(Format(L"0:a:%d", track));       // untouched track, no filter needed
            continue;
        }
        std::wstring chain = L"aresample=async=1:first_pts=0";      // keeps late tracks in sync
        if (mixing) {
            chain += Format(L",aformat=sample_fmts=fltp:sample_rates=48000:channel_layouts=stereo,volume=%.4f:precision=float", gain);
        } else {
            chain += Format(L",aformat=sample_fmts=fltp,volume=%.4f:precision=float", gain);
            if (gain > 1) chain += std::wstring(L",") + kLimiter;
        }
        filters.push_back(Format(L"[0:a:%d]", track) + chain + Format(L"[a%d]", track));
        (mixing ? mixInputs : maps).push_back(Format(L"[a%d]", track));
    }
    if (mixing) {
        std::wstring inputs;
        for (const std::wstring& input : mixInputs) inputs += input;
        filters.push_back(inputs + Format(L"amix=inputs=%d:duration=longest:normalize=0,", (int)mixInputs.size()) +
                          kLimiter + L"[mix]");
        maps = {L"[mix]"};
    }

    Arguments arguments;
    if (!filters.empty()) {
        std::wstring graph;
        for (const std::wstring& filter : filters) graph += (graph.empty() ? L"" : L";") + filter;
        Add(arguments, {L"-filter_complex", graph});
    }
    for (const std::wstring& map : maps) Add(arguments, {L"-map", map});
    Add(arguments, {L"-c:a", L"aac", L"-b:a", std::to_wstring(bitrateEach)});
    if (mixing) {
        Add(arguments, {L"-metadata:s:a:0", L"title=Mix"});
    } else {
        for (size_t position = 0; position < kept.size(); ++position) {
            const std::wstring& title = video.audio[kept[position]].title;
            if (!title.empty()) Add(arguments, {Format(L"-metadata:s:a:%d", (int)position), L"title=" + title});
        }
    }
    return arguments;
}

// The video codec and its quality options (everything but the bitrate).
Arguments CodecArguments(H264Encoder encoder) {
    // "fast" matched NVENC's quality at the same size in about half the time of "medium".
    if (encoder == H264Encoder::X264) return {L"-c:v", L"libx264", L"-preset", L"fast", L"-profile:v", L"high"};

    Arguments nvenc{L"-c:v", L"h264_nvenc", L"-preset", L"p7", L"-tune", L"hq", L"-profile:v", L"high",
                    L"-rc", L"vbr", L"-multipass", L"fullres", L"-spatial-aq", L"1", L"-rc-lookahead", L"32", L"-bf", L"3"};
    if (encoder != H264Encoder::NvencOlder) Add(nvenc, {L"-temporal-aq", L"1", L"-b_ref_mode", L"middle"});
    return nvenc;
}

// The input and video part of an encode, shared by every pass.
Arguments VideoArguments(const EncodeJob& job, int bps) {
    const Video& video = *job.video;
    Arguments arguments{
        L"-hide_banner", L"-v", L"error", L"-nostats", L"-progress", L"pipe:1", L"-y",
        L"-ss", Format(L"%.6f", video.SeekPosition(job.first)), L"-i", video.path,
        L"-t", Format(L"%.6f", video.LengthFrom(job.first, job.last)), L"-frames:v", std::to_wstring(job.Frames()),
        L"-map", Format(L"0:%d", video.streamIndex), L"-map_chapters", L"-1"};
    // ffmpeg turns the picture the right way up first, so the box is cut from what was shown.
    const Crop& crop = job.crop;
    if (!crop.Empty()) Add(arguments, {L"-vf", Format(L"crop=%d:%d:%d:%d", crop.width, crop.height, crop.x, crop.y)});
    Add(arguments, CodecArguments(VideoEncoder()));
    Add(arguments, {L"-b:v", std::to_wstring(bps), L"-pix_fmt", L"yuv420p", L"-fps_mode", L"passthrough"});
    if (VideoEncoder() != H264Encoder::X264)
        Add(arguments, {L"-maxrate", std::to_wstring(bps), L"-bufsize", std::to_wstring((int)(bps * kBufferSeconds))});
    for (const auto& [option, value] : video.colourOptions) Add(arguments, {option, value});
    return arguments;
}

// `passLog` is what the first pass wrote, or empty when there is only one pass (NVENC).
Arguments Command(const EncodeJob& job, int bps, int audioEach, const std::wstring& passLog, const std::wstring& output) {
    Arguments arguments = VideoArguments(job, bps);
    if (!passLog.empty()) Add(arguments, {L"-pass", L"2", L"-passlogfile", passLog});
    Add(arguments, AudioArguments(*job.video, job.audio, audioEach));
    Add(arguments, {L"-movflags", L"+faststart", L"-f", L"mp4", output});
    return arguments;
}

// `progress` is called with the fraction of this run that is done.
void RunEncoder(const Arguments& arguments, int frames, const std::function<void(double)>& progress,
                const CancelToken* cancel) {
    // ffmpeg -progress writes key=value lines; "frame=N" tells how far it is.
    RunFfmpeg(arguments, cancel, [&](const std::string& line) {
        if (line.rfind("frame=", 0) == 0) {
            int done = std::atoi(line.c_str() + 6);
            progress(std::min(1.0, done / (double)frames));
        }
    });
}

}  // namespace

H264Encoder VideoEncoder() { return g_encoder; }

std::wstring CheckEncoder() {
    if (Ffmpeg().empty()) return L"ffmpeg.exe was not found on PATH or in C:\\ffmpeg\\bin.";
    std::vector<H264Encoder> candidates{H264Encoder::Nvenc, H264Encoder::NvencOlder, H264Encoder::X264};
#ifdef SELFTEST
    // For testing the fallbacks on a PC that does not need them.
    wchar_t forced[32]{};
    GetEnvironmentVariableW(L"CLIPFITTER_ENCODER", forced, 32);
    if (EqualsIgnoreCase(forced, L"Nvenc")) candidates = {H264Encoder::Nvenc};
    if (EqualsIgnoreCase(forced, L"NvencOlder")) candidates = {H264Encoder::NvencOlder};
    if (EqualsIgnoreCase(forced, L"X264")) candidates = {H264Encoder::X264};
#endif
    std::wstring failure;
    for (H264Encoder candidate : candidates) {
        // Encode one frame with the same options the copies use, so what passes here works.
        Arguments arguments{L"-v", L"error", L"-f", L"lavfi", L"-i", L"color=s=640x360:r=30", L"-frames:v", L"1"};
        Add(arguments, CodecArguments(candidate));
        Add(arguments, {L"-pix_fmt", L"yuv420p", L"-f", L"null", L"-"});
        try {
            RunFfmpeg(arguments);
            g_encoder = candidate;
            return L"";
        } catch (const Error& error) {
            failure = Tail(error.message, 600);
        }
    }
    return L"No H.264 encoder works: neither NVIDIA NVENC nor x264 on the CPU.\n\n" + failure;
}

BitratePlan PlanBitrate(const EncodeJob& job) {
    int tracks = job.audio.OutputTracks();
    int each = AudioBitrateEach(tracks, job.targetBytes, job.Seconds());
    // NVENC's buffer can add up to kBufferSeconds of bitrate on top of the average, so plan
    // for it: then the first attempt fits instead of overshooting short selections.
    // x264's two passes hit the average, so they need no such reserve.
    double buffer = VideoEncoder() == H264Encoder::X264 ? 0 : kBufferSeconds;
    double videoBits = job.targetBytes * Margin() * 8 - (double)each * tracks * job.Seconds();
    double bps = videoBits / (job.Seconds() + buffer);
    // No point in spending far more than the source did.
    if (job.video->bitrate > 0) bps = std::min(bps, job.video->bitrate * (job.video->codec == "h264" ? 1.2 : 2.0));
    return {(int)std::clamp(bps, -2e9, 2e9), each};
}

void EncodeSoundOnly(const EncodeJob& job, int bitrateEach, const std::wstring& output, const CancelToken* cancel) {
    const Video& video = *job.video;
    Arguments arguments{L"-v", L"error", L"-y", L"-ss", Format(L"%.6f", video.SeekPosition(job.first)), L"-i", video.path,
                        L"-t", Format(L"%.6f", video.LengthFrom(job.first, job.last)), L"-vn", L"-map_chapters", L"-1"};
    Add(arguments, AudioArguments(video, job.audio, bitrateEach));
    Add(arguments, {L"-f", L"mp4", output});
    RunFfmpeg(arguments, cancel);
}

long long Encode(const EncodeJob& job, const std::wstring& requested, const std::function<void(double, int)>& progress,
                 const CancelToken* cancel) {
    std::wstring output = FullPath(requested);
    if (output.empty()) throw Error(L"That file name cannot be used.");
    if (EqualsIgnoreCase(output, job.video->path)) throw Error(L"The copy cannot overwrite the original video.");

    BitratePlan plan = PlanBitrate(job);
    int bps = plan.video;
    std::wstring temporary = Join(Folder(output), L"." + FileStem(output) + L"." + RandomHex(32) + L".part.mp4");
    // x264 takes two passes; retries reuse what the first one measured.
    std::wstring passName = VideoEncoder() == H264Encoder::X264 ? L"clipfitter-pass-" + RandomHex(32) : L"";
    std::wstring passLog = passName.empty() ? L"" : TempFolder() + passName;

    struct Cleanup {
        const std::wstring &temporary, &passName;
        ~Cleanup() {
            DeleteFileW(temporary.c_str());
            if (passName.empty()) return;
            // ffmpeg adds its own endings to the name: -0.log and -0.log.mbtree.
            WIN32_FIND_DATAW found;
            HANDLE search = FindFirstFileW((TempFolder() + passName + L"*").c_str(), &found);
            if (search == INVALID_HANDLE_VALUE) return;
            do DeleteFileW((TempFolder() + found.cFileName).c_str());
            while (FindNextFileW(search, &found));
            FindClose(search);
        }
    } cleanup{temporary, passName};

    for (int attempt = 1; attempt <= kMaxAttempts; ++attempt) {
        if (bps < kMinVideoBitrate)
            throw Error(L"This selection is too long for that size. Raise the size limit or cut it shorter.");

        // The part of the progress bar left for the pass that writes the copy.
        double start = 0.0;
        if (!passLog.empty() && attempt == 1) {
            start = kFirstPassShare;
            // x264's first pass only measures the video, and writes what it learns to the pass log.
            Arguments first = VideoArguments(job, bps);
            Add(first, {L"-pass", L"1", L"-passlogfile", passLog, L"-an", L"-f", L"null", L"NUL"});
            RunEncoder(first, job.Frames(), [&](double done) { progress(done * kFirstPassShare, attempt); }, cancel);
        }
        RunEncoder(Command(job, bps, plan.audioEach, passLog, temporary), job.Frames(),
                   [&](double done) { progress(start + done * (1 - start), attempt); }, cancel);

        long long size = FileSize(temporary);
        if (size >= 0 && size <= job.targetBytes) {
            if (!MoveFileExW(temporary.c_str(), output.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED))
                throw Error(L"Could not write " + output + L". Is it open in another program?");
            return size;
        }
        // Overshot: scale the bitrate down by the excess, plus a margin.
        bps = (int)(bps * std::min(0.95, job.targetBytes * Margin() / std::max(1LL, size)));
    }
    throw Error(Format(L"Could not get under the limit in %d attempts.", kMaxAttempts));
}

}  // namespace core
