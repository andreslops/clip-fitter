**English** | [Português](README.pt-BR.md)

# Clip Fitter

A small Windows app that makes frame-exact trimmed copies of video clips that fit under a size
limit (20 MB by default), keeping the original resolution and frame rate. Made for sharing game
clips where uploads are capped. Video is encoded to H.264 on the GPU with NVIDIA NVENC, or on
the CPU with x264 on PCs without it.

![Clip Fitter with a Rocket League clip open](docs/main-window.png)

## Features

- **Clip trimming:** Trim your clips with frame-exact selection.
- **Fits the size limit.** The bitrate is worked out from the limit and the length of your
  selection; if a copy still comes out too big, it is encoded again until it fits.
- **Audio control.** Keep or drop each track, set its volume and a master volume (up to 300 %),
  and mix the kept tracks into one (on by default).
- **Preview the real result.** The player renders the actual copy, so you see the compression and
  hear the audio changes before saving.
- **Right-click menu.** Open a video in Clip Fitter, or compress it right away without opening
  the window.
- **Auto-update.** When the app starts it looks for a newer release on GitHub, and asks before
  installing it. Untick **Auto-update** to turn this off.

![The preview player playing the rendered copy](docs/preview-player.png)

## The C++ rewrite

Clip Fitter was rewritten from C# and .NET to native C++. The interface is drawn with Direct2D and
DirectComposition, and video is decoded on the GPU through FFmpeg's libraries. The .NET runtime
and `ffprobe` are no longer needed.

| | C# version | Now |
|---|---|---|
| Window on screen after launch | 520 ms | 70 ms |
| Open a video until the START and END pictures show | 1.0–1.3 s | 0.16–0.25 s |
| Jump to a far frame right after opening | 220 ms | 30 ms |
| Preview player: step one frame | 130–170 ms | 5 ms |
| Preview player: seek to another point | 200 ms | 115 ms |
| Play preview until it is playing (10 s selection) | 4.0 s | 3.5 s |

Measured on one PC with an NVIDIA GPU, with a 60-second 1080p60 test clip (50 Mbit/s, a keyframe
every half second); typical (median) times, repeat launches for the window. Arrow-key stepping is
instant and playback holds 60 fps in both. One case is slower now: the C# version went on to decode
the whole clip to disk, and after that its far jumps took under 10 ms, against about 30 ms now.

## Requirements

- Windows 10 or 11, 64-bit
- Recommended: an NVIDIA GPU with an up-to-date driver. Without one the video is encoded on the
  CPU, which is slower (the OUTPUT section shows which is in use)
- [ffmpeg](https://ffmpeg.org/download.html): `ffmpeg.exe` next to the app, on `PATH` or in
  `C:\ffmpeg\bin`

## Build

Needs [Visual Studio 2022](https://visualstudio.microsoft.com/) with the C++ desktop workload,
[CMake](https://cmake.org/download/) and [Ninja](https://ninja-build.org/) on `PATH`, and FFmpeg's
libraries: download
[ffmpeg-n8.1-latest-win64-lgpl-shared-8.1.zip](https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/latest/ffmpeg-n8.1-latest-win64-lgpl-shared-8.1.zip)
and extract it into `third_party\ffmpeg\`. Then, from the repository folder:

```powershell
.\build.bat
```

This writes `app\ClipFitter.exe` with the FFmpeg DLLs next to it.

### A copy to share

This zips the built app together with `ffmpeg.exe` (taken from `C:\ffmpeg`), so the other PC only
needs Windows:

```powershell
.\build-portable.ps1
```

It writes `dist\ClipFitter.zip`: unzip it anywhere and run `ClipFitter\ClipFitter.exe`. If ffmpeg
is somewhere else, add `-FfmpegFolder <folder>`. If Windows says running scripts is disabled, use
`powershell -ExecutionPolicy Bypass -File .\build-portable.ps1` instead.

ffmpeg builds made with `--enable-gpl` are GPL software: if you share the zip, also say where
ffmpeg's source is. The licences are inside the zip.

## Using it

1. Open a video, or drop one on the window or the exe.
2. Set the first and last frame to keep.
3. Choose the audio tracks and the size limit.
4. Press **Play preview** to check the result, then **Create copy**.

The copy is saved next to the original as `name (20MB).mp4`, unless you pick another name.
Sizes use 1 MB = 1,000,000 bytes.

### Controls

| Where | Input | Action |
|---|---|---|
| Main window | Left / Right | Step the selected frame (START or END) by one |
| Preview player | Space | Play / pause |
| Preview player | Left / Right | Jump 10 seconds back / forward |
| Preview player | `,` / `.` | Step one frame back / forward |
| Preview player | Mouse wheel | Volume up / down by 5 % |
| Preview player | F or double-click | Fullscreen |
| Preview player | Esc | Leave fullscreen, or close the player |

### Right-click menu

Click **Add to right-click menu** at the bottom of the window to add two entries for `.mp4`,
`.mkv` and `.mov` files, for your user only:

- **Open with Clip Fitter**
- **Compress with Clip Fitter** writes a copy of the whole video next to the original using your
  last size limit, with all audio tracks mixed into one. No window appears unless it fails.

The entries point to wherever the exe was when you added them; if you move it, add them again.
To remove them, run `.\context-menu.ps1 -Remove`.

## Development

[src/README.md](src/README.md) describes how the app works, where things are and the self-test.
`clip_fitter.pyw` is the original Python version, kept for reference.
