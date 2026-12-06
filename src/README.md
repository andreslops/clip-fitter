# Clip Fitter: how it works

Native C++20 on Win32. The root [README](../README.md) says how to build it.

## Drawing

- Windows have no redirection bitmap: DirectComposition puts their layers on screen.
- The interface is drawn with Direct2D and DirectWrite on Direct3D's software rasterizer (WARP),
  which starts in milliseconds, into a flip-model swap chain. It draws only when something changed,
  and only the changed rectangle.
- Video is on layers of its own behind the interface, drawn by the graphics card and seen through
  holes in the interface.
- The window is on screen before anything slow starts: the graphics card's device and the encoder
  check run on background threads, and FFmpeg's DLLs are loaded when a video is first opened.

## Video

- FFmpeg's libraries read files and decode on the graphics card (D3D11VA), whose video processor
  also scales and converts the pictures. Opening a file lists every frame's timestamp, from the
  file's index when it has one, so cuts land on exact frames.
- The START and END previews keep decoded pictures and decode ahead of and behind the selected
  frame, so stepping is immediate. Keyframes stand in, dimmed, while an exact frame is decoded.
- The player has a thread of its own that shows one picture per screen refresh, by a clock that
  follows the sound card (WASAPI).
- Decoding threads wait for the graphics card (`media::Pace`). Left alone they queue up work far
  ahead of it, and every picture to be shown waits behind that queue.
- `ffmpeg.exe` does the encoding.

After a second or two of rest the graphics card lowers its clocks, so the first long seek takes
several times longer than the ones right after it.

## Where things are

| Folder / file | What it does |
|---|---|
| `app/main.cpp` | Entry point: the window, the windowless "Compress" entry, or installing an update as administrator |
| `app/main_window*.cpp` | The main window, split by topic (selection, crop, audio, output, update) |
| `app/player_window.cpp`, `preview_files.cpp` | The preview player and its rendered copy in a temporary folder |
| `app/preview_view.cpp` | The picture in the START and END columns, and the crop box on it |
| `app/quick_compress.cpp` | "Compress with Clip Fitter" |
| `app/dialog.cpp`, `file_dialogs.cpp` | The app's message boxes; Windows' file dialogs |
| `app/clipboard.cpp` | Copies the finished file to the clipboard, ready to paste |
| `core/video_info.cpp` | Streams, frame timestamps and keyframes of a file |
| `core/crop.cpp` | The crop box: the common shapes, and what dragging does to it |
| `core/encoder.cpp` | Bitrate planning, ffmpeg arguments, encoding with retries until it fits |
| `core/audio_mix.h` | Which audio tracks are kept, their volumes, mixing |
| `core/process.cpp` | Finding and running ffmpeg |
| `core/settings.cpp`, `shell_menu.cpp` | What is remembered between runs; the right-click menu entries |
| `core/update.cpp`, `json.cpp` | Finding, downloading and installing a newer release; reading JSON |
| `media/gpu.cpp` | The graphics card's device, video swap chains, decode pacing |
| `media/decoder.cpp`, `converter.cpp` | Decoding frames; drawing them scaled and turned the right way up |
| `media/preview_engine.cpp` | The pictures for the START and END previews |
| `media/player_engine.cpp`, `audio.cpp` | Playback of picture and sound |
| `ui/window.cpp`, `gfx.cpp` | Windows, drawing, text and colours |
| `ui/widgets.cpp`, `text_field.cpp` | The controls: flat, in black and greys |
| `res/` | Version number, manifest, icon, and the script that draws the icon (Python + Pillow) |

The size limit last used, and whether to look for updates, are kept in
`%APPDATA%\ClipFitter\settings.json`.

## Releasing

1. Raise the version in `res/version.h`.
2. Run `.\build-portable.ps1`.
3. On GitHub, publish a release tagged `v` plus that version (`v3.0.0`), with `dist\ClipFitter.zip`
   attached under that name.

Copies with a lower version offer it when they start. They check the download against the SHA-256
GitHub lists for the file. Installing replaces the app's files with the zip's, except that a copy
without its own `ffmpeg.exe` is not given one.

## Self-test

```powershell
.\build.bat selftest
```

```powershell
.\build-selftest\ClipFitter.exe --selftest numbered.mp4 report.txt
```

It drives the real windows on a second monitor, without taking focus, and writes timings and checks
to the report. With one monitor it runs only if `--only-screen` is added. It uses its own settings
file and registry key.

The video must show each frame's number as grey squares, which the test reads back from the screen.
This makes one, with two near-silent audio tracks:

```powershell
$bits = (0..11 | ForEach-Object { "drawbox=x=$(120 + $_ * 140):y=120:w=100:h=100:color=0x909090:t=fill:enable='mod(floor(n/$(1 -shl $_)),2)'" }) -join ","
```

```powershell
ffmpeg -f lavfi -i color=c=0x1a2040:size=1920x1080:rate=60 -f lavfi -i sine=frequency=220 -f lavfi -i sine=frequency=220 -map 0 -map 1 -map 2 -t 12 -vf $bits -af volume=-60dB -c:v h264_nvenc -g 30 -bf 0 -c:a aac -pix_fmt yuv420p numbered.mp4
```

In a self-test build, the `CLIPFITTER_ENCODER` environment variable forces an encoder (`Nvenc`,
`NvencOlder` or `X264`) to try the fallbacks.
