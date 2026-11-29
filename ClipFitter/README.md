# Clip Fitter

Makes trimmed copies of video clips that fit in a size limit (20 MB by default),
keeping resolution and frame rate. Video is encoded to H.264 with NVIDIA NVENC, or with x264
on the CPU where NVENC does not work (`Tools.Check` picks; a Debug build can be forced with the
`CLIPFITTER_ENCODER` environment variable: `Nvenc`, `NvencOlder` or `X264`).
Audio tracks can be removed, made louder or quieter, and mixed into one.

Needs Windows, the .NET 8 Desktop Runtime and `ffmpeg.exe` / `ffprobe.exe` (with libx264 for
the CPU fallback) on PATH or in `C:\ffmpeg\bin`. An NVIDIA GPU is optional.

## Build

```powershell
dotnet publish -c Release -o ..\app
```

This writes `..\app\ClipFitter.exe`. A Debug build (`dotnet build`) also has a self-test:

```powershell
ClipFitter.exe --selftest video.mp4 report.txt [--previews-only]
```

It drives the real windows (on a second monitor if there is one) and writes timings to the report.

`ClipFitter.exe --fittest report.txt video.mp4 [...]` encodes a few selections of each video and
reports how many attempts each needed to fit the limit (it should be one).

Explorer's right-click menu for .mp4, .mkv and .mov files can get two entries:

- **Open with Clip Fitter** opens the video in the window.
- **Compress with Clip Fitter** shows no window: it writes a copy of the whole video next to the
  original with the default settings (the last size limit used, all audio tracks mixed into one).
  Several selected files are done one at a time. A message appears only if it fails.

To add them, click "Add to right-click menu" in the title bar. To do it from a terminal instead,
run `..\context-menu.ps1` after publishing (`-Remove` takes them away again).

The size limit last used is kept in `%APPDATA%\ClipFitter\settings.json`.

### A copy for other PCs

```powershell
..\build-portable.ps1
```

The script publishes with `-p:Portable=true` into `../dist/ClipFitter.exe`, with .NET and ffmpeg
(taken from `C:/ffmpeg`, or `-FfmpegFolder ...`) inside, so the other PC only needs 64-bit Windows 10
or 11, and zips it with ffmpeg's licence as `../dist/ClipFitter.zip`. ffmpeg builds made with
`--enable-gpl` are GPL software: when sharing, pass on the licence and say where the source is.

## Where things are

| Folder / file | What it does |
|---|---|
| `Media/Video.cs` | Probes a file with ffprobe: streams, every frame's timestamp, keyframes |
| `Media/Encoder.cs` | Bitrate planning, ffmpeg arguments (video and audio), encoding with retries until it fits |
| `Media/AudioMix.cs` | Which audio tracks are kept, their volumes, mixing |
| `Media/FrameCache.cs` | Decodes START/END preview frames ahead of time so stepping is instant (see the comment at the top) |
| `Media/FrameStream.cs`, `Sound.cs` | Picture and sound for the preview player |
| `Media/PreviewFiles.cs` | The temporary folder for the rendered preview, and cleanup |
| `Ui/Palette.cs`, `Ui/Styles.xaml` | Colours, fonts and control styles |
| `Ui/NightSky.cs` | The sky background and the frosted glass behind panels |
| `Ui/AsciiBox.cs`, `AsciiBar.cs`, `AsciiSlider.cs`, `EdgeCard.cs` | The ASCII-style controls |
| `Ui/ScrubBar.cs`, `Timeline.cs` | The player's seek bar and the trim bar |
| `MainWindow.*.cs` | The main window, split by topic (selection, audio, output) |
| `PlayerWindow.xaml.cs` | The preview player |
| `Settings.cs` | What is remembered between runs (the size limit) |
| `ShellMenu.cs` | The right-click menu entries, added by the title bar button |
| `QuickCompress.cs`, `CopyDefaults.cs` | The windowless "Compress" entry; size limit parsing and the copy's file name |
| `Assets/make_icon.py` | Draws `icon.ico` (Python + Pillow) |

Sizes use 1 MB = 1,000,000 bytes.
