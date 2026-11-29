**English** | [Português](README.pt-BR.md)

# Clip Fitter

A small Windows app that makes frame-exact trimmed copies of video clips that fit under a size
limit (20 MB by default), keeping the original resolution and frame rate. Made for sharing game
clips where uploads are capped. Video is encoded to H.264 on the GPU with NVIDIA NVENC, or on
the CPU with x264 on PCs without it.

![Clip Fitter with a Rocket League clip open](docs/main-window.png)

## Features

- **Trim to the exact frame.** Live previews of the first and last frame kept, which you can step
  with the arrow keys or buttons, drag on the timeline, or type as a frame number or time.
- **Fits the size limit.** The bitrate is worked out from the limit and the length of your
  selection; if a copy still comes out too big, it is encoded again until it fits.
- **Audio control.** Keep or drop each track, set its volume and a master volume (up to 300 %),
  and mix the kept tracks into one (on by default).
- **Preview the real result.** The player renders the actual copy, so you see the compression and
  hear the audio changes before saving.
- **Right-click menu.** Open a video in Clip Fitter, or compress it right away without opening
  the window.
- **Remembers your size limit** between runs.

![The preview player playing the rendered copy](docs/preview-player.png)

## Requirements

- Windows 10 or 11, 64-bit
- Recommended: an NVIDIA GPU with an up-to-date driver. Without one the video is encoded on the
  CPU, which is slower (the OUTPUT panel shows which is in use)
- [.NET 8](https://dotnet.microsoft.com/download/dotnet/8.0): the SDK to build, or just the
  Desktop Runtime to run a built copy
- [ffmpeg](https://ffmpeg.org/download.html): `ffmpeg.exe` and `ffprobe.exe` on `PATH` or in
  `C:\ffmpeg\bin`

## Build

From the repository folder:

```powershell
dotnet publish ClipFitter -c Release -o app
```

Then run `app\ClipFitter.exe`.

### A single exe to share

This packs .NET and ffmpeg (taken from `C:\ffmpeg`) into one large exe, so the other PC only
needs Windows:

```powershell
.\build-portable.ps1
```

It writes `dist\ClipFitter.exe` and a `dist\ClipFitter.zip` ready to send. If ffmpeg is somewhere
else, add `-FfmpegFolder <folder>`. If Windows says running scripts is disabled, use
`powershell -ExecutionPolicy Bypass -File .\build-portable.ps1` instead.

ffmpeg builds made with `--enable-gpl` are GPL software: if you share the exe, pass on ffmpeg's
licence and say where its source is.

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

Click **Add to right-click menu** in the title bar to add two entries for `.mp4`, `.mkv` and
`.mov` files, for your user only:

- **Open with Clip Fitter**
- **Compress with Clip Fitter** writes a copy of the whole video next to the original using your
  last size limit, with all audio tracks mixed into one. No window appears unless it fails.

The entries point to wherever the exe was when you added them; if you move it, add them again.
To remove them, run `.\context-menu.ps1 -Remove`.

## Development

[ClipFitter/README.md](ClipFitter/README.md) describes the code layout and the built-in self-test.
`clip_fitter.pyw` is the original Python version, kept for reference.
