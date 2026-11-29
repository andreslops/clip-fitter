"""Clip Fitter: make trimmed copies of video clips that fit in a target size.

Resolution and frame timing are kept; video is encoded with NVIDIA NVENC H.264.
Audio tracks can be removed, made louder or quieter, and mixed into one.
Needs Python 3.8+ with Tkinter, and ffmpeg/ffprobe on PATH. No other packages.
Sizes use 1 MB = 1,000,000 bytes.
"""

import atexit
import bisect
import json
import os
import queue
import random
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import tkinter as tk
from tkinter import filedialog, messagebox, ttk
from tkinter import font as tkfont

NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)
MB = 1_000_000
MIN_VIDEO_BPS = 100_000
MAX_ATTEMPTS = 6


class Cancelled(Exception):
    pass


# ---------------------------------------------------------------- video logic

def run(cmd):
    result = subprocess.run(cmd, capture_output=True, creationflags=NO_WINDOW)
    if result.returncode != 0:
        message = result.stderr.decode("utf-8", "replace").strip()
        raise RuntimeError(message or f"{cmd[0]} failed")
    return result.stdout


def check_tools():
    """Return an error message, or None when ffmpeg and NVENC H.264 work."""
    for tool in ("ffmpeg", "ffprobe"):
        if not shutil.which(tool):
            return f"{tool} was not found on PATH."
    try:
        run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "color=s=640x360:r=30",
             "-frames:v", "1", "-c:v", "h264_nvenc", "-f", "null", "-"])
    except RuntimeError as error:
        return ("NVENC H.264 is not available. Check the NVIDIA GPU and driver.\n\n"
                + str(error)[-600:])
    return None


def number(value, default=0.0):
    try:
        return float(value)
    except (TypeError, ValueError):
        return default


class Video:
    """Stream information plus the timestamp of every frame."""

    def __init__(self, path):
        self.path = os.path.abspath(path)
        info = json.loads(run(["ffprobe", "-v", "error", "-show_format",
                               "-show_streams", "-of", "json", self.path]))
        streams = info.get("streams", [])
        video = next((s for s in streams if s.get("codec_type") == "video"
                      and not s.get("disposition", {}).get("attached_pic")), None)
        if video is None:
            raise RuntimeError("This file has no video stream.")
        self.stream = video
        self.index = video["index"]
        self.audio = [s for s in streams if s.get("codec_type") == "audio"]
        self.width, self.height = video["width"], video["height"]
        self.file_start = number(info["format"].get("start_time"))
        self.size = int(number(info["format"].get("size")))
        self.bitrate = number(video.get("bit_rate")) or number(info["format"].get("bit_rate"))
        self.hdr = video.get("color_transfer") in ("smpte2084", "arib-std-b67")

        packets = run(["ffprobe", "-v", "error", "-select_streams", str(self.index),
                       "-show_entries", "packet=pts_time,flags", "-of", "csv=p=0",
                       self.path]).decode("utf-8", "replace")
        pts = []
        for line in packets.splitlines():
            parts = line.split(",")
            if len(parts) < 2 or "D" in parts[1]:   # D = discarded by an edit list
                continue
            try:
                pts.append(float(parts[0]))
            except ValueError:
                pass
        if not pts:
            raise RuntimeError("Could not read the frame timestamps.")
        pts.sort()
        self.pts = pts
        self.count = len(pts)
        gaps = sorted(b - a for a, b in zip(pts, pts[1:]))
        self.frame_time = gaps[len(gaps) // 2] if gaps else 1 / 30
        span = pts[-1] - pts[0]
        self.fps = (self.count - 1) / span if span > 0 else 30.0
        self.times = [p - pts[0] for p in pts]      # relative to the first frame
        self.duration = self.times[-1] + self.frame_time

    # Frames are 0-based here; the window shows them 1-based.
    def start_time(self, frame):
        return self.times[frame]

    def end_time(self, frame):
        """Moment at which this frame stops being shown."""
        if frame + 1 < self.count:
            return self.times[frame + 1]
        return self.duration

    def frame_at_start(self, seconds):
        return max(0, bisect.bisect_right(self.times, seconds + 0.0006) - 1)

    def frame_at_end(self, seconds):
        return max(0, bisect.bisect_left(self.times, seconds - 0.0006) - 1)

    def seek_position(self, frame):
        """Value for ffmpeg's -ss that lands exactly on this frame."""
        return max(0.0, self.pts[frame] - self.file_start - 0.001)

    def preview(self, frame, width, height):
        data = run(["ffmpeg", "-v", "error", "-ss", f"{self.seek_position(frame):.6f}",
                    "-i", self.path, "-map", f"0:{self.index}", "-frames:v", "1",
                    "-vf", f"scale={width}:{height}:force_original_aspect_ratio=decrease",
                    "-pix_fmt", "rgb24", "-c:v", "ppm", "-f", "image2pipe", "-"])
        if not data:
            raise RuntimeError("No frame decoded.")
        return data


class AudioMix:
    """Which audio tracks to keep, how loud, and whether to merge them."""

    def __init__(self, count):
        self.keep = [True] * count
        self.volume = [1.0] * count     # per track, applied before mixing
        self.master = 1.0               # applied to everything that is kept
        self.mix = False

    def copy(self):
        other = AudioMix(len(self.keep))
        other.keep, other.volume = list(self.keep), list(self.volume)
        other.master, other.mix = self.master, self.mix
        return other

    def kept(self):
        return [i for i, keep in enumerate(self.keep) if keep]

    def output_tracks(self):
        kept = len(self.kept())
        return min(kept, 1) if self.mix else kept


def audio_arguments(video, audio, bps_each):
    """ffmpeg arguments that select, level and mix the audio tracks."""
    kept = audio.kept()
    if not kept:
        return ["-an"]
    mixing = audio.mix and len(kept) > 1
    filters, maps, labels = [], [], []
    for i in kept:
        gain = audio.volume[i] * audio.master
        if not mixing and abs(gain - 1) < 1e-6:
            maps.append(f"0:a:{i}")         # untouched track, no filter needed
            continue
        chain = ["aresample=async=1:first_pts=0"]   # keeps late-starting tracks in sync
        if mixing:
            chain.append("aformat=sample_fmts=fltp:sample_rates=48000:channel_layouts=stereo")
            chain.append(f"volume={gain:.4f}:precision=float")
        else:
            chain.append(f"aformat=sample_fmts=fltp,volume={gain:.4f}:precision=float")
            if gain > 1:                    # stop boosted audio from clipping
                chain.append("alimiter=limit=0.97:level=disabled:latency=1")
        filters.append(f"[0:a:{i}]{','.join(chain)}[a{i}]")
        (labels if mixing else maps).append(f"[a{i}]")
    if mixing:
        filters.append(f"{''.join(labels)}amix=inputs={len(labels)}:duration=longest:"
                       "normalize=0,alimiter=limit=0.97:level=disabled:latency=1[mix]")
        maps = ["[mix]"]
    arguments = ["-filter_complex", ";".join(filters)] if filters else []
    for target in maps:
        arguments += ["-map", target]
    arguments += ["-c:a", "aac", "-b:a", str(bps_each)]
    if mixing:
        arguments += ["-metadata:s:a:0", "title=Mix"]
    else:
        for position, i in enumerate(kept):
            title = video.audio[i].get("tags", {}).get("title")
            if title:
                arguments += [f"-metadata:s:a:{position}", f"title={title}"]
    return arguments


def audio_bitrate_each(tracks, target_bytes, seconds):
    """AAC bitrate per output track, lower when the size budget is tight."""
    if not tracks:
        return 0
    share = target_bytes * 8 / seconds * 0.12 / tracks
    return int(max(48_000, min(192_000, share)))


def plan_bitrate(video, first, last, target_bytes, audio=None):
    """Return (video bits/s, audio bits/s per track) for the selected range."""
    seconds = video.end_time(last) - video.start_time(first)
    tracks = audio.output_tracks() if audio else len(video.audio)
    each = audio_bitrate_each(tracks, target_bytes, seconds)
    bps = target_bytes * 0.965 * 8 / seconds - each * tracks
    # No point in spending far more than the source did.
    if video.bitrate:
        factor = 1.2 if video.stream.get("codec_name") == "h264" else 2.0
        bps = min(bps, video.bitrate * factor)
    return int(bps), each


def build_command(video, first, last, bps, audio_bps, output, audio):
    seek = video.seek_position(first)
    end = video.pts[0] - video.file_start + video.end_time(last)
    cmd = ["ffmpeg", "-hide_banner", "-v", "error", "-nostats", "-progress", "pipe:1",
           "-y", "-ss", f"{seek:.6f}", "-i", video.path,
           "-t", f"{end - seek:.6f}", "-frames:v", str(last - first + 1),
           "-map", f"0:{video.index}", "-map_chapters", "-1",
           "-c:v", "h264_nvenc", "-preset", "p7", "-tune", "hq", "-profile:v", "high",
           "-rc", "vbr", "-multipass", "fullres",
           "-b:v", str(bps), "-maxrate", str(int(bps * 1.2)), "-bufsize", str(bps),
           "-spatial-aq", "1", "-temporal-aq", "1", "-rc-lookahead", "32",
           "-bf", "3", "-b_ref_mode", "middle", "-pix_fmt", "yuv420p",
           "-fps_mode", "passthrough"]
    for key, option in (("color_range", "-color_range"), ("color_space", "-colorspace"),
                        ("color_transfer", "-color_trc"),
                        ("color_primaries", "-color_primaries")):
        value = video.stream.get(key)
        if value and value != "unknown":
            cmd += [option, value]
    cmd += audio_arguments(video, audio, audio_bps)
    return cmd + ["-movflags", "+faststart", "-f", "mp4", output]


def encode(video, first, last, target_bytes, output, progress, cancel, audio=None):
    """Encode frames first..last to output, retrying until it fits. Returns bytes."""
    output = os.path.abspath(output)
    if os.path.exists(output) and os.path.samefile(output, video.path):
        raise RuntimeError("The copy cannot overwrite the original video.")
    audio = audio or AudioMix(len(video.audio))
    bps, audio_bps = plan_bitrate(video, first, last, target_bytes, audio)
    frames = last - first + 1
    handle, temp = tempfile.mkstemp(suffix=".part.mp4", dir=os.path.dirname(output))
    os.close(handle)
    try:
        for attempt in range(1, MAX_ATTEMPTS + 1):
            if bps < MIN_VIDEO_BPS:
                raise RuntimeError("This selection is too long for that size. "
                                   "Raise the size limit or cut it shorter.")
            with tempfile.TemporaryFile() as errors:
                process = subprocess.Popen(
                    build_command(video, first, last, bps, audio_bps, temp, audio),
                    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=errors,
                    creationflags=NO_WINDOW)
                try:
                    for raw in process.stdout:
                        if cancel.is_set():
                            raise Cancelled()
                        key, _, value = raw.decode("ascii", "replace").strip().partition("=")
                        if key == "frame" and value.isdigit():
                            progress(min(1.0, int(value) / frames), attempt)
                    process.wait()
                finally:
                    if process.poll() is None:
                        process.kill()
                        process.wait()
                    process.stdout.close()
                if cancel.is_set():
                    raise Cancelled()
                if process.returncode != 0:
                    errors.seek(0)
                    raise RuntimeError(errors.read().decode("utf-8", "replace")[-900:])
            size = os.path.getsize(temp)
            if size <= target_bytes:
                os.replace(temp, output)
                return size
            # NVENC overshot: scale the bitrate down by the excess, plus a margin.
            bps = int(bps * min(0.95, target_bytes * 0.965 / size))
        raise RuntimeError(f"Could not get under the limit in {MAX_ATTEMPTS} attempts.")
    finally:
        if os.path.exists(temp):
            os.remove(temp)


# ---------------------------------------------------------------------- window

BG = "#0b1131"                  # panels
FIELD = "#161f52"
TEXT = "#dde4ff"
MUTED = "#8f9cd8"
LINE = "#43549f"
DIM = "#3d477c"
START = "#7ee8b0"
END = "#ff93a3"
WARN = "#ffcc66"
ACCENT = "#e8dcae"              # moonlight
SKY_TOP, SKY_BOTTOM = (15, 20, 56), (34, 48, 112)
FONT = "Consolas"               # replaced by Cascadia Mono when installed

BANNER = r"""
  ___ _    ___ ___    ___ ___ _____ _____ ___ ___
 / __| |  |_ _| _ \  | __|_ _|_   _|_   _| __| _ \
| (__| |__ | ||  _/  | _| | |  | |   | | | _||   /
 \___|____|___|_|    |_| |___| |_|   |_| |___|_|_\
""".strip("\n")


class Button(tk.Label):
    """[ Text ] button that inverts on hover."""

    def __init__(self, parent, text, command, primary=False, **options):
        self.foreground = ACCENT if primary else TEXT
        self.command, self.enabled = command, True
        options.setdefault("padx", 2)
        options.setdefault("pady", 2)
        super().__init__(parent, text=f"[ {text} ]", bg=BG, fg=self.foreground,
                         cursor="hand2",
                         font=(FONT, 11 if primary else 10, "bold" if primary else "normal"),
                         **options)
        self.bind("<Enter>", lambda e: self.enabled
                  and self.config(bg=self.foreground, fg=BG))
        self.bind("<Leave>", lambda e: self.enabled
                  and self.config(bg=BG, fg=self.foreground))
        self.bind("<ButtonRelease-1>", self.click)

    def click(self, event):
        inside = 0 <= event.x < self.winfo_width() and 0 <= event.y < self.winfo_height()
        if self.enabled and inside:
            self.command()

    def enable(self, enabled):
        self.enabled = enabled
        self.config(bg=BG, fg=self.foreground if enabled else DIM,
                    cursor="hand2" if enabled else "arrow")


class Box(tk.Frame):
    """A panel framed with +, - and | characters. Put children in .body."""

    def __init__(self, parent, title, color=TEXT):
        super().__init__(parent, bg=BG)
        font = tkfont.Font(family=FONT, size=10)
        self.font = font
        cell, line = font.measure("|"), font.metrics("linespace")
        self.columnconfigure(1, weight=1)
        self.rowconfigure(1, weight=1)
        style = {"bg": BG, "font": font, "bd": 0, "padx": 0, "pady": 0}
        for row in (0, 2):
            for column in (0, 2):
                tk.Label(self, text="+", fg=LINE, **style).grid(row=row, column=column)
        top = tk.Frame(self, bg=BG)
        top.grid(row=0, column=1, sticky="ew")
        tk.Label(top, text="--[ ", fg=LINE, **style).pack(side="left")
        self.title_label = tk.Label(top, text=title, fg=color, **style)
        self.title_label.pack(side="left")
        # width=1 lets these long lines be clipped instead of widening the box.
        tk.Label(top, text=" ]" + "-" * 300, fg=LINE, width=1, anchor="w",
                 **style).pack(side="left", fill="x", expand=True)
        tk.Label(self, text="-" * 300, fg=LINE, width=1, anchor="w",
                 **style).grid(row=2, column=1, sticky="ew")
        for column in (0, 2):
            side = tk.Canvas(self, width=cell, height=1, bg=BG, highlightthickness=0)
            side.grid(row=1, column=column, sticky="ns")
            side.bind("<Configure>", lambda e, c=side: self.draw_side(c, cell, line))
        self.body = tk.Frame(self, bg=BG, padx=cell, pady=line // 4)
        self.body.grid(row=1, column=1, sticky="nsew")

    def draw_side(self, canvas, cell, line):
        canvas.delete("all")
        for y in range(0, canvas.winfo_height(), line):
            canvas.create_text(cell / 2, y, text="|", anchor="n", fill=LINE,
                               font=self.font)


class AsciiBar(tk.Label):
    """Progress bar drawn as [#####.....]; set with bar["value"] = 0..1."""

    def __init__(self, parent, cells=40):
        super().__init__(parent, bg=BG, fg=ACCENT, font=(FONT, 10), anchor="w",
                         bd=0, padx=0)
        self.cells = cells
        self["value"] = 0

    def __setitem__(self, key, value):
        if key != "value":
            return super().__setitem__(key, value)
        done = int(round(max(0.0, min(1.0, value)) * self.cells))
        self.config(text=f"[{'#' * done}{'.' * (self.cells - done)}] {value:4.0%}")


class Toggle(tk.Label):
    """[x] / [ ] check box."""

    def __init__(self, parent, text, value, command):
        super().__init__(parent, bg=BG, font=(FONT, 10), cursor="hand2", anchor="w")
        self.text, self.value, self.command, self.enabled = text, value, command, True
        self.bind("<ButtonRelease-1>", self.click)
        self.draw()

    def draw(self):
        self.config(text=f"[{'x' if self.value else ' '}] {self.text}",
                    fg=DIM if not self.enabled else TEXT if self.value else MUTED)

    def click(self, event):
        if self.enabled:
            self.value = not self.value
            self.draw()
            self.command(self.value)

    def enable(self, enabled):
        self.enabled = enabled
        self.draw()


class Slider(tk.Label):
    """Volume as [=====|.....] from 0 to 300 %. Double-click returns to 100 %."""

    CELLS, TOP = 30, 300

    def __init__(self, parent, command):
        self.font = tkfont.Font(family=FONT, size=10)
        super().__init__(parent, bg=BG, font=self.font, cursor="hand2", bd=0, padx=0,
                         anchor="w")
        self.percent, self.command, self.enabled = 100, command, True
        self.bind("<ButtonPress-1>", self.move)
        self.bind("<B1-Motion>", self.move)
        self.bind("<Double-Button-1>", lambda e: self.set(100))
        self.draw()

    def draw(self):
        position = round(self.percent / self.TOP * self.CELLS)
        bar = "=" * position + "|" + "." * (self.CELLS - position)
        self.config(text=f"[{bar}] {self.percent:3d}%", fg=TEXT if self.enabled else DIM)

    def set(self, percent):
        percent = max(0, min(self.TOP, percent))
        if self.enabled and percent != self.percent:
            self.percent = percent
            self.draw()
            self.command(percent / 100)

    def move(self, event):
        cell = self.font.measure("=")
        fraction = (event.x - cell * 1.5) / (cell * self.CELLS)
        self.set(int(round(fraction * self.TOP / 5)) * 5)

    def enable(self, enabled):
        self.enabled = enabled
        self.draw()


def describe_track(number, stream):
    layout = {1: "mono", 2: "stereo"}.get(stream.get("channels"),
                                          f"{stream.get('channels', '?')}ch")
    tags = stream.get("tags", {})
    name = tags.get("title") or tags.get("handler_name", "")
    if name.lower() in ("soundhandler", "sound media handler"):
        name = ""
    if len(name) > 24:
        name = name[:21] + "..."
    return f"track {number}  {stream.get('codec_name', '?')} {layout}  {name}".rstrip()


def entry(parent, width, variable=None):
    return tk.Entry(parent, width=width, textvariable=variable, bg=FIELD, fg=TEXT,
                    insertbackground=ACCENT, relief="flat",
                    font=(FONT, 11), highlightthickness=1, highlightbackground=DIM,
                    highlightcolor=ACCENT, disabledbackground=BG,
                    disabledforeground=DIM, selectbackground=ACCENT,
                    selectforeground=BG)


def label(parent, text="", color=TEXT, size=10, bold=False, **options):
    options.setdefault("bg", parent["bg"])
    return tk.Label(parent, text=text, fg=color,
                    font=(FONT, size, "bold" if bold else "normal"), **options)


MOON = (
    "    ###    ",
    "  ###      ",
    " ###       ",
    " ###       ",
    "####       ",
    "####       ",
    "#####      ",
    "######     ",
    " ########  ",
    " ##########",
    "  #########",
    "   ####### ",
    "     ###   ",
)
CLOUD_BIG = (
    "         ####  ",
    "     ##########",
    "  #############",
    "###############",
    "  ############ ",
)
CLOUD_SMALL = (
    "    ####     ",
    " ##########  ",
    "#############",
    " ##########  ",
)


def blend(a, b, amount):
    return "#%02x%02x%02x" % tuple(int(x + (y - x) * amount) for x, y in zip(a, b))


def draw_tiles(canvas, shape, x, y, cell, fills, ink, letters, rng):
    """Draw a shape as a grid of little square tiles with a character on each."""
    font = (FONT, -int(cell * 0.7), "bold")     # negative size = pixels
    for row, line in enumerate(shape):
        for column, mark in enumerate(line):
            if mark != "#":
                continue
            left, top = x + column * cell, y + row * cell
            canvas.create_rectangle(left, top, left + cell - 2, top + cell - 2,
                                    fill=rng.choice(fills), width=0, tags="sky")
            canvas.create_text(left + cell / 2 - 1, top + cell / 2 - 1,
                               text=rng.choice(letters), fill=ink, font=font, tags="sky")


def draw_sky(canvas, width, height, margin, header, scale):
    """Night sky: gradient, faint grid, stars, a crescent moon and clouds."""
    canvas.delete("sky")
    rng = random.Random(7)                      # same sky on every redraw
    bands = 48
    for i in range(bands):
        canvas.create_rectangle(0, height * i // bands, width, height * (i + 1) // bands + 1,
                                fill=blend(SKY_TOP, SKY_BOTTOM, (i / (bands - 1)) ** 1.5),
                                width=0, tags="sky")
    step = max(12, int(22 * scale))
    for x in range(0, width, step):
        canvas.create_line(x, 0, x, height, fill="#1d2763", tags="sky")
    for y in range(0, height, step):
        canvas.create_line(0, y, width, y, fill="#1d2763", tags="sky")
    for _ in range(width * height // 9000):
        x, y = rng.randrange(width), rng.randrange(height)
        kind = rng.random()
        if kind < 0.07:
            canvas.create_text(x, y, text="+", fill="#8e9ede", font=(FONT, 9), tags="sky")
        else:
            size = 2 if kind < 0.5 else 1
            canvas.create_oval(x, y, x + size, y + size, width=0, tags="sky",
                               fill=rng.choice(("#dbe3ff", "#8e9ede", "#5f6fb8")))
    cell = max(11, int(17 * scale))
    blue = ("#2b3b88", "#31449a", "#3a4ea6")
    cream = ("#8d886f", "#aaa285", "#d6cca4")

    def cloud(shape, x, y):
        draw_tiles(canvas, shape, int(x), int(y), cell, blue, "#bcc9ff", "tSSSX%", rng)

    draw_tiles(canvas, MOON, int(width - margin * 0.5 - 5.5 * cell), int(14 * scale), cell,
               cream, "#2c2a3c", ":t%%", rng)
    cloud(CLOUD_BIG, -5 * cell, 22 * scale)
    cloud(CLOUD_SMALL, width * 0.52, header * 0.18)
    cloud(CLOUD_BIG, width - margin + cell, 14 * scale + 15 * cell)
    cloud(CLOUD_SMALL, -6 * cell, height * 0.47)
    cloud(CLOUD_SMALL, width - 7 * cell, height * 0.66)
    cloud(CLOUD_BIG, -7 * cell, height - 9 * cell)
    cloud(CLOUD_SMALL, width - margin + 2 * cell, height - 6 * cell)


class SkyText:
    """Text drawn straight onto the sky, with the .config(text=...) of a label."""

    def __init__(self, canvas, text, color, size):
        self.canvas = canvas
        self.item = canvas.create_text(0, 0, text=text, anchor="nw", fill=color,
                                       font=(FONT, size), tags="front")

    def config(self, text):
        self.canvas.itemconfig(self.item, text=text)

    def place(self, x, y):
        self.canvas.coords(self.item, x, y)
        self.canvas.tag_raise(self.item)


class Previewer(threading.Thread):
    """Decodes preview frames; only the most recent request matters."""

    def __init__(self, side, results):
        super().__init__(daemon=True)
        self.side, self.results = side, results
        self.wanted = None
        self.condition = threading.Condition()
        self.start()

    def request(self, *job):
        with self.condition:
            self.wanted = job
            self.condition.notify()

    def run(self):
        while True:
            with self.condition:
                while self.wanted is None:
                    self.condition.wait()
                video, frame, width, height = self.wanted
                self.wanted = None
            try:
                data, error = video.preview(frame, width, height), None
            except Exception as exc:
                data, error = None, str(exc)
            self.results.put(("preview", self.side, video, frame, data, error))


CARD_TITLES = ("START: first frame kept", "END: last frame kept")


# ------------------------------------------------------------------- playback

PREVIEW_PREFIX = "clipfitter-preview-"


def remove_stale_previews():
    """Delete preview folders a crashed or killed session left behind."""
    root = tempfile.gettempdir()
    for name in os.listdir(root):
        path = os.path.join(root, name)
        try:
            if (name.startswith(PREVIEW_PREFIX) and os.path.isdir(path)
                    and time.time() - os.path.getmtime(path) > 86400):
                shutil.rmtree(path, ignore_errors=True)
        except OSError:
            pass


class PreviewFiles:
    """The temporary folder holding the rendered preview clip and its sound."""

    def __init__(self):
        self.folder = None
        self.count = 0
        self.video_key = self.audio_key = None
        self.clip = self.wav = None     # Video of the render, path of its sound
        self.size = 0
        self.threads = []

    def new_path(self, extension):
        if self.folder is None:
            self.folder = tempfile.mkdtemp(prefix=PREVIEW_PREFIX)
        self.count += 1
        return os.path.join(self.folder, f"{self.count}{extension}")

    @staticmethod
    def discard(path):
        try:
            if path and os.path.exists(path):
                os.remove(path)
        except OSError:
            pass                        # still open: removed with the folder

    def cleanup(self):
        for thread, cancel in self.threads:
            cancel.set()
        for thread, cancel in self.threads:
            thread.join(timeout=10)
        self.threads = []
        if self.folder:
            shutil.rmtree(self.folder, ignore_errors=True)
        self.folder = self.video_key = self.audio_key = self.clip = self.wav = None


def sound_to_wav(source, wav):
    """Decode every audio track of a rendered file into one WAV. False if silent."""
    info = json.loads(run(["ffprobe", "-v", "error", "-select_streams", "a",
                           "-show_entries", "stream=index", "-of", "json", source]))
    tracks = len(info.get("streams", []))
    if not tracks:
        return False
    if tracks == 1:
        select = ["-map", "0:a:0"]
    else:
        inputs = "".join(f"[0:a:{i}]" for i in range(tracks))
        select = ["-filter_complex",
                  f"{inputs}amix=inputs={tracks}:duration=longest:normalize=0,"
                  "alimiter=limit=0.97:level=disabled:latency=1[out]", "-map", "[out]"]
    run(["ffmpeg", "-v", "error", "-y", "-i", source, "-vn", *select,
         "-c:a", "pcm_s16le", "-ar", "48000", "-ac", "2", "-f", "wav", wav])
    return True


def render_sound_only(video, first, last, audio, bps_each, target):
    """Encode just the audio of the selection, exactly as the copy would."""
    seek = video.seek_position(first)
    end = video.pts[0] - video.file_start + video.end_time(last)
    run(["ffmpeg", "-v", "error", "-y", "-ss", f"{seek:.6f}", "-i", video.path,
         "-t", f"{end - seek:.6f}", "-vn", "-map_chapters", "-1",
         *audio_arguments(video, audio, bps_each), "-f", "mp4", target])


class Sound:
    """WAV playback through Windows MCI, which can report its position."""

    count = 0

    def __init__(self, path):
        Sound.count += 1
        self.alias = f"clipfitter{os.getpid()}_{Sound.count}"
        self.send(f'open "{path}" type waveaudio alias {self.alias}')
        self.send(f"set {self.alias} time format milliseconds")
        self.length = int(self.send(f"status {self.alias} length"))

    @staticmethod
    def send(command):
        import ctypes
        reply = ctypes.create_unicode_buffer(128)
        error = ctypes.windll.winmm.mciSendStringW(command, reply, 128, None)
        if error:
            raise OSError(f"audio playback error {error}")
        return reply.value

    def play(self, milliseconds):
        if milliseconds < self.length:
            self.send(f"play {self.alias} from {int(milliseconds)}")

    def playing(self):
        return self.send(f"status {self.alias} mode") == "playing"

    def position(self):
        return int(self.send(f"status {self.alias} position")) / 1000

    def stop(self):
        self.send(f"stop {self.alias}")

    def close(self):
        self.send(f"close {self.alias}")


class Screen:
    """Draws BGRA frames straight onto a widget; far faster than Tk images."""

    def __init__(self, widget):
        import ctypes
        from ctypes import wintypes

        class Header(ctypes.Structure):
            _fields_ = [("size", wintypes.DWORD), ("width", wintypes.LONG),
                        ("height", wintypes.LONG), ("planes", wintypes.WORD),
                        ("bits", wintypes.WORD), ("compression", wintypes.DWORD),
                        ("image_size", wintypes.DWORD), ("x_ppm", wintypes.LONG),
                        ("y_ppm", wintypes.LONG), ("used", wintypes.DWORD),
                        ("important", wintypes.DWORD), ("colors", wintypes.DWORD * 3)]

        self.ctypes, self.Header, self.widget = ctypes, Header, widget
        self.user32 = ctypes.WinDLL("user32")
        self.gdi32 = ctypes.WinDLL("gdi32")
        self.user32.GetDC.argtypes = [wintypes.HWND]
        self.user32.GetDC.restype = wintypes.HDC
        self.user32.ReleaseDC.argtypes = [wintypes.HWND, wintypes.HDC]
        self.gdi32.PatBlt.argtypes = [wintypes.HDC] + [ctypes.c_int] * 4 + [wintypes.DWORD]
        self.gdi32.SetDIBitsToDevice.argtypes = [
            wintypes.HDC, ctypes.c_int, ctypes.c_int, wintypes.DWORD, wintypes.DWORD,
            ctypes.c_int, ctypes.c_int, wintypes.UINT, wintypes.UINT,
            ctypes.c_char_p, ctypes.c_void_p, wintypes.UINT]

    def draw(self, data, width, height, area_width, area_height):
        """Centre the picture in the area and paint the rest black."""
        window = self.widget.winfo_id()
        context = self.user32.GetDC(window)
        try:
            x, y = (area_width - width) // 2, (area_height - height) // 2
            black = 0x42
            for box in ((0, 0, area_width, y), (0, y + height, area_width,
                        area_height - y - height), (0, y, x, height),
                        (x + width, y, area_width - x - width, height)):
                if box[2] > 0 and box[3] > 0:
                    self.gdi32.PatBlt(context, *box, black)
            header = self.Header(size=40, width=width, height=-height, planes=1, bits=32)
            self.gdi32.SetDIBitsToDevice(context, x, y, width, height, 0, 0, 0, height,
                                         data, self.ctypes.byref(header), 0)
        finally:
            self.user32.ReleaseDC(window, context)


class Decoder(threading.Thread):
    """Streams the frames first..last as BGRA pictures into a small queue."""

    def __init__(self, video, first, last, width, height):
        super().__init__(daemon=True)
        self.frames = queue.Queue(maxsize=6)
        self.stopped = threading.Event()
        self.finished = False
        self.size = (width, height)
        self.length = width * height * 4
        self.first = first
        self.process = subprocess.Popen(
            ["ffmpeg", "-v", "error", "-ss", f"{video.seek_position(first):.6f}",
             "-i", video.path, "-map", f"0:{video.index}",
             "-frames:v", str(last - first + 1), "-vf", f"scale={width}:{height}",
             "-pix_fmt", "bgra", "-fps_mode", "passthrough", "-f", "rawvideo", "-"],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, creationflags=NO_WINDOW)
        self.start()

    def run(self):
        frame = self.first
        try:
            while not self.stopped.is_set():
                data = self.process.stdout.read(self.length)
                if len(data) < self.length:
                    break
                while not self.stopped.is_set():
                    try:
                        self.frames.put((frame, data), timeout=0.05)
                        break
                    except queue.Full:
                        pass
                frame += 1
        finally:
            self.finished = True
            if self.process.poll() is None:
                self.process.kill()
            self.process.wait()
            self.process.stdout.close()

    def stop(self):
        self.stopped.set()
        if self.process.poll() is None:
            self.process.kill()


class Player(tk.Toplevel):
    """Renders the copy to a temporary file and plays that, artifacts and all."""

    def __init__(self, app):
        super().__init__(app.root, bg="#000000")
        self.app, self.files = app, app.preview_files
        self.title("Clip Fitter - preview")
        self.sound = self.decoder = self.pending = self.shown_frame = None
        self.offset = 0                 # frame within the rendered clip
        self.mode = "stopped"           # stopped, rendering, buffering, playing, still
        self.resume = True
        self.job = 0
        self.cancel = threading.Event()
        self.messages = queue.Queue()
        self.state_shown = None         # settings of the render being played
        self.closed = self.fullscreen = self.scrubbing = False
        self.resize_timer = self.hide_timer = self.volume_timer = None
        self.dropped = self.drawn = 0

        self.surface = tk.Frame(self, bg="#000000")
        self.surface.pack(fill="both", expand=True)
        self.screen = Screen(self.surface)
        self.message = label(self.surface, "", TEXT, 12, bg="#000000")

        self.controls = tk.Frame(self.surface, bg=BG, padx=app.px(10), pady=app.px(6))
        self.bar_font = tkfont.Font(family=FONT, size=10)
        self.bar = tk.Label(self.controls, bg=BG, fg=ACCENT, font=self.bar_font,
                            cursor="hand2", bd=0, padx=0, anchor="w", width=1)
        self.bar.pack(fill="x")
        self.bar.bind("<ButtonPress-1>", self.scrub)
        self.bar.bind("<B1-Motion>", self.scrub)
        self.bar.bind("<ButtonRelease-1>", self.scrub_done)
        self.bar.bind("<Configure>", lambda e: self.draw_position())

        row = tk.Frame(self.controls, bg=BG)
        row.pack(fill="x", pady=(app.px(4), 0))
        self.toggle_button = Button(row, "PLAY", self.toggle, primary=True)
        self.toggle_button.pack(side="left")
        Button(row, "START", self.restart).pack(side="left", padx=(6, 0))
        Button(row, "<FRAME", lambda: self.step(-1)).pack(side="left", padx=(6, 0))
        Button(row, "FRAME>", lambda: self.step(1)).pack(side="left")
        self.clock_text = label(row, "", TEXT)
        self.clock_text.pack(side="left", padx=10)
        Button(row, "CLOSE", self.close).pack(side="right")
        self.full_button = Button(row, "FULLSCREEN", self.toggle_fullscreen)
        self.full_button.pack(side="right", padx=6)

        row = tk.Frame(self.controls, bg=BG)
        row.pack(fill="x", pady=(app.px(2), 0))
        label(row, "master>", MUTED).pack(side="left")
        self.volume = Slider(row, self.change_volume)
        self.volume.percent = int(round(app.audio.master * 100))
        self.volume.enable(bool(app.audio.keep))
        self.volume.pack(side="left", padx=6)
        self.note = label(row, "", MUTED, anchor="w", width=1)
        self.note.pack(side="left", fill="x", expand=True, padx=(8, 0))

        self.controls.place(relx=0, rely=1, anchor="sw", relwidth=1)
        self.update_idletasks()
        self.controls_height = self.controls.winfo_reqheight()
        video = app.video
        zoom = min(1.0, min(960, self.winfo_screenwidth() - 120) / video.width,
                   min(540, self.winfo_screenheight() - 280) / video.height)
        width = max(int(video.width * zoom), self.controls.winfo_reqwidth(), app.px(700))
        height = int(video.height * zoom) + self.controls_height
        left = max(0, (self.winfo_screenwidth() - width) // 2)
        self.geometry(f"{width}x{height}+{left}+20")
        self.minsize(app.px(700), app.px(360))

        self.bind("<space>", lambda e: self.toggle())
        self.bind("<Escape>", lambda e: self.escape())
        self.bind("f", lambda e: self.toggle_fullscreen())
        self.bind("F", lambda e: self.toggle_fullscreen())
        self.bind("<Left>", lambda e: self.jump(-1.0))
        self.bind("<Right>", lambda e: self.jump(1.0))
        self.bind("<comma>", lambda e: self.step(-1))
        self.bind("<period>", lambda e: self.step(1))
        self.bind("<Motion>", lambda e: self.wake_controls())
        self.surface.bind("<Double-Button-1>", lambda e: self.toggle_fullscreen())
        self.surface.bind("<Configure>", lambda e: self.resized())
        self.surface.bind("<Expose>", lambda e: self.after(15, self.redraw))
        self.protocol("WM_DELETE_WINDOW", self.close)
        dark_title_bar(self, own=True)
        self.timer = self.after(10, self.tick)

    # ---- rendering

    def wanted(self):
        """(settings, key of the picture, key of the sound) for the current choices."""
        app = self.app
        video, (first, last) = app.video, app.frames
        target = app.target_bytes()
        if target is None:
            return None
        audio = app.audio.copy()
        bps, each = plan_bitrate(video, first, last, target, audio)
        picture = (video, first, last, target, bps, each, audio.output_tracks())
        sound = (tuple(audio.keep), tuple(audio.volume), audio.master, audio.mix)
        return (video, first, last, target, audio, each), picture, sound

    def play(self):
        wanted = self.wanted()
        if wanted is None:
            self.say("enter a size limit in the main window first", END)
            return
        settings, picture, sound = wanted
        self.halt()
        files = self.files
        if picture != files.video_key or sound != files.audio_key or files.clip is None:
            self.render(settings, picture, sound)
            return
        if self.state_shown != (picture, sound):
            if not self.load_sound():
                return
            self.state_shown = (picture, sound)
        self.begin("buffering")

    def render(self, settings, picture, sound):
        """Encode in the background; only what changed is encoded again."""
        video, first, last, target, audio, each = settings
        files = self.files
        picture_too = picture != files.video_key or files.clip is None
        if picture_too:
            self.offset = 0
        self.unload_sound()
        self.cancel.set()
        self.cancel = cancel = threading.Event()
        self.job += 1
        job, messages = self.job, self.messages
        clip_path = files.new_path(".mp4") if picture_too else None
        sound_path = None if picture_too else files.new_path(".m4a")
        wav = files.new_path(".wav")
        self.mode, self.resume = "rendering", True
        self.toggle_button.config(text="[ PAUSE ]")
        self.say("rendering the real copy..." if picture_too else "updating the sound...")
        if picture_too:
            self.shown_frame = None
            self.redraw()
            self.message.place(relx=0.5, rely=0.4, anchor="center")
            self.message.config(text="[ RENDERING 0% ]")

        def task():
            try:
                clip, size, source = None, 0, sound_path
                if picture_too:
                    size = encode(video, first, last, target, clip_path,
                                  lambda f, a: messages.put(("progress", job, f, a)),
                                  cancel, audio)
                    clip, source = Video(clip_path), clip_path
                elif audio.kept():
                    render_sound_only(video, first, last, audio, each, source)
                has_sound = bool(audio.kept()) and sound_to_wav(source, wav)
                messages.put(("rendered", job, picture, sound, clip, size,
                              wav if has_sound else None))
            except Cancelled:
                pass
            except Exception as error:
                messages.put(("failed", job, str(error)))
            finally:
                PreviewFiles.discard(sound_path)

        thread = threading.Thread(target=task, daemon=True)
        files.threads = [t for t in files.threads if t[0].is_alive()] + [(thread, cancel)]
        thread.start()

    def receive(self, kind, job, *data):
        if job != self.job:
            return
        if kind == "progress":
            fraction, attempt = data
            extra = f", attempt {attempt}" if attempt > 1 else ""
            self.message.config(text=f"[ RENDERING {fraction:.0%}{extra} ]")
        elif kind == "failed":
            self.message.place_forget()
            self.pause()
            self.say("render failed: " + data[0].strip().splitlines()[-1][:90], END)
        elif kind == "rendered":
            picture, sound, clip, size, wav = data
            files = self.files
            if clip is not None:
                if files.clip:
                    files.discard(files.clip.path)
                files.clip, files.size = clip, size
            files.discard(files.wav)
            files.video_key, files.audio_key, files.wav = picture, sound, wav
            self.message.place_forget()
            if not self.load_sound():
                return
            self.state_shown = (picture, sound)
            self.begin("buffering" if self.resume else "still")

    def load_sound(self):
        self.unload_sound()
        files = self.files
        info = (f"rendered copy: {files.size / MB:.2f} MB, "
                f"{files.size * 8 / files.clip.duration / 1e6:.1f} Mbps")
        color = MUTED
        if not files.wav:
            info += "  |  silent"
        else:
            try:
                self.sound = Sound(files.wav)
            except (OSError, ValueError, AttributeError) as error:
                info, color = f"no sound: {error}", WARN
        if len(self.app.audio.kept()) > 1 and not self.app.audio.mix:
            info += "  |  all tracks heard together"
        self.say(info, color)
        return True

    def unload_sound(self):
        if self.sound:
            self.sound.close()
            self.sound = None

    # ---- controls

    def say(self, text, color=MUTED):
        self.note.config(text=text, fg=color)

    def toggle(self):
        if self.mode in ("playing", "buffering"):
            self.pause()
        elif self.mode == "rendering":
            self.resume = not self.resume
            self.toggle_button.config(text="[ PAUSE ]" if self.resume else "[ PLAY ]")
        else:
            self.play()

    def restart(self):
        self.offset = 0
        if self.mode == "rendering":
            self.resume = True
        else:
            self.play()

    def pause(self):
        self.halt()
        self.mode = "stopped"
        self.toggle_button.config(text="[ PLAY ]")
        self.wake_controls()

    def halt(self):
        """Stop sound and decoding without forgetting the position."""
        if self.decoder:
            self.decoder.stop()
        self.decoder = self.pending = None
        if self.sound:
            self.sound.stop()

    def seek(self, offset, resume):
        if self.state_shown is None or self.mode == "rendering":
            return
        self.halt()
        self.offset = max(0, min(self.files.clip.count - 1, offset))
        self.begin("buffering" if resume else "still")
        self.draw_position()

    def step(self, frames):
        self.seek(self.offset + frames, False)

    def jump(self, seconds):
        if self.files.clip:
            self.seek(self.offset + int(round(seconds * self.files.clip.fps)),
                      self.mode in ("playing", "buffering"))

    def bar_cells(self):
        cell = max(1, self.bar_font.measure("#"))
        return cell, max(10, self.bar.winfo_width() // cell - 2)

    def scrub(self, event):
        if self.state_shown is None or self.mode == "rendering":
            return
        if not self.scrubbing:
            self.scrub_resume = self.mode in ("playing", "buffering")
            self.pause()
            self.scrubbing = True
        cell, count = self.bar_cells()
        fraction = max(0.0, min(1.0, (event.x - cell) / (cell * count)))
        self.offset = int(round(fraction * (self.files.clip.count - 1)))
        self.draw_position()
        if self.decoder is None or self.pending is not None:
            self.halt()
            self.begin("still")         # show the picture under the pointer

    def scrub_done(self, event):
        if self.scrubbing:
            self.scrubbing = False
            self.seek(self.offset, self.scrub_resume)

    def change_volume(self, value):
        """The master volume of the copy itself, shared with the main window."""
        app = self.app
        app.audio.master = value
        app.master_slider.percent = int(round(value * 100))
        app.master_slider.draw()
        if self.volume_timer:
            self.after_cancel(self.volume_timer)
        self.volume_timer = self.after(350, self.apply_volume)

    def apply_volume(self):
        self.volume_timer = None
        if self.mode == "rendering":
            self.volume_timer = self.after(200, self.apply_volume)
            return
        resume = self.mode in ("playing", "buffering")
        self.play()
        if self.mode == "rendering":
            self.resume = resume
            self.toggle_button.config(text="[ PAUSE ]" if resume else "[ PLAY ]")
        elif not resume:
            self.seek(self.offset, False)

    def toggle_fullscreen(self):
        self.fullscreen = not self.fullscreen
        self.attributes("-fullscreen", self.fullscreen)
        self.full_button.config(text="[ WINDOW ]" if self.fullscreen else "[ FULLSCREEN ]")
        self.wake_controls()
        self.resized()
        self.focus_force()

    def escape(self):
        if self.fullscreen:
            self.toggle_fullscreen()
        else:
            self.close()

    def wake_controls(self):
        """Show the controls; in fullscreen they hide again while playing."""
        if self.closed:
            return
        if not self.controls.winfo_ismapped():
            self.controls.place(relx=0, rely=1, anchor="sw", relwidth=1)
            self.surface.config(cursor="")
            self.after(15, self.redraw)
        if self.hide_timer:
            self.after_cancel(self.hide_timer)
            self.hide_timer = None
        if self.fullscreen:
            self.hide_timer = self.after(2500, self.hide_controls)

    def hide_controls(self):
        self.hide_timer = None
        x, y = self.winfo_pointerxy()
        over = str(self.winfo_containing(x, y)).startswith(str(self.controls))
        if self.fullscreen and self.mode == "playing" and not over:
            self.controls.place_forget()
            self.surface.config(cursor="none")
            self.after(15, self.redraw)
        elif self.fullscreen:
            self.hide_timer = self.after(1000, self.hide_controls)

    # ---- picture

    def area(self):
        """Space for the picture. In fullscreen the controls float over it."""
        width, height = self.surface.winfo_width(), self.surface.winfo_height()
        if not self.fullscreen:
            height -= self.controls_height
        return max(2, width), max(2, height)

    def picture_size(self):
        width, height = self.area()
        clip = self.files.clip
        zoom = min(width / clip.width, height / clip.height)
        if not self.fullscreen:
            zoom = min(zoom, 1.0)
        return (max(2, int(round(clip.width * zoom))),
                max(2, int(round(clip.height * zoom))))

    def resized(self):
        if self.resize_timer:
            self.after_cancel(self.resize_timer)
        self.resize_timer = self.after(150, self.apply_size)

    def apply_size(self):
        self.resize_timer = None
        if self.state_shown and self.mode != "rendering":
            self.seek(self.offset, self.mode in ("playing", "buffering"))
        self.redraw()

    def redraw(self):
        if self.closed:
            return
        width, height = self.area()
        if self.shown_frame:
            data, (w, h) = self.shown_frame
            if w <= width and h <= height:
                self.screen.draw(data, w, h, width, height)
        else:
            self.screen.draw(b"\0\0\0\0", 1, 1, width, height)

    def begin(self, mode):
        clip = self.files.clip
        self.offset = max(0, min(clip.count - 1, self.offset))
        self.decoder = Decoder(clip, self.offset,
                               self.offset if mode == "still" else clip.count - 1,
                               *self.picture_size())
        self.mode = mode
        self.toggle_button.config(text="[ PLAY ]" if mode == "still" else "[ PAUSE ]")

    def show(self, item):
        frame, data = item
        self.shown_frame = (data, self.decoder.size)
        self.redraw()
        self.drawn += 1
        if not self.scrubbing:
            self.offset = frame
            self.draw_position()

    def draw_position(self):
        clip = self.files.clip
        cell, count = self.bar_cells()
        if clip is None or self.state_shown is None:
            self.bar.config(text=f"[{'.' * count}]")
            return
        done = int(round(self.offset / max(1, clip.count - 1) * count))
        self.bar.config(text=f"[{'#' * done}{'.' * (count - done)}]")
        source_first = self.files.video_key[1]
        self.clock_text.config(text=f"{clip.times[self.offset]:.2f}/{clip.duration:.2f}s  "
                                    f"frame {source_first + self.offset + 1}")

    # ---- clock

    def next_frame(self):
        if self.pending is None and self.decoder:
            try:
                self.pending = self.decoder.frames.get_nowait()
            except queue.Empty:
                pass
        return self.pending

    def tick(self):
        try:
            while True:
                self.receive(*self.messages.get_nowait())
        except queue.Empty:
            pass
        if self.mode in ("playing", "stopped") and self.state_shown and not self.volume_timer:
            wanted = self.wanted()
            if wanted and wanted[1:] != self.state_shown:
                self.pause()
                self.state_shown = None
                self.say("settings changed: press PLAY to render the new version", WARN)
        percent = int(round(self.app.audio.master * 100))
        if percent != self.volume.percent:
            self.volume.percent = percent
            self.volume.draw()
        if self.mode == "still" and self.next_frame():
            self.show(self.pending)
            self.halt()
            self.mode = "stopped"
        elif self.mode == "buffering" and self.next_frame():
            self.base = self.files.clip.times[self.offset]
            if self.sound:
                self.sound.play(self.base * 1000)
            self.clock = time.perf_counter()
            self.mode = "playing"
            self.wake_controls()
        if self.mode == "playing":
            self.advance()
        busy = self.mode in ("playing", "buffering", "still")
        self.timer = self.after(2 if busy else 40, self.tick)

    def advance(self):
        now = time.perf_counter()
        if self.sound and self.sound.playing():
            position = self.sound.position()
            if position > self.base:        # follow the sound card's clock
                self.base, self.clock = position, now
        elapsed = self.base + now - self.clock
        clip = self.files.clip
        due = None
        while self.next_frame() and clip.times[self.pending[0]] <= elapsed:
            if due:
                self.dropped += 1           # too late to be worth drawing
            due, self.pending = self.pending, None
        if due:
            self.show(due)
        if (elapsed >= clip.duration and self.decoder.finished and self.pending is None
                and self.decoder.frames.empty()):
            self.pause()
            self.offset = 0                 # PLAY starts again from the beginning

    def close(self):
        if self.closed:
            return
        self.closed = True
        self.cancel.set()
        for timer in (self.timer, self.resize_timer, self.hide_timer, self.volume_timer):
            if timer:
                self.after_cancel(timer)
        self.halt()
        self.unload_sound()
        self.app.player = None
        self.destroy()


class App:
    def __init__(self, root):
        self.root = root
        self.video = None
        self.frames = [0, 0]            # first and last frame of the selection
        self.results = queue.Queue()
        self.cancel = threading.Event()
        self.worker = None
        self.loading = False
        self.dragging = None
        self.output_chosen = False
        self.audio = AudioMix(0)
        self.audio_widgets = []
        self.active = 0                 # end moved by the arrow keys
        self.player = None
        self.preview_files = PreviewFiles()
        global FONT
        if "Cascadia Mono" in tkfont.families(root):
            FONT = "Cascadia Mono"
        self.scale = root.winfo_fpixels("1i") / 96
        # Shrink the previews on small screens so the whole window stays visible.
        room = (root.winfo_screenheight() - 770 * self.scale) / (270 * self.scale)
        zoom = self.scale * max(0.6, min(1.0, room))
        self.pw, self.ph = int(480 * zoom), int(270 * zoom)

        root.title("Clip Fitter")
        root.configure(bg=BG)
        root.resizable(False, False)
        self.previewers = [Previewer(0, self.results), Previewer(1, self.results)]
        self.build()
        self.set_ready()
        root.protocol("WM_DELETE_WINDOW", self.close)
        root.after(40, self.poll)

    def px(self, value):
        return int(value * self.scale)

    # ---- layout

    def build(self):
        gap = self.px(8)
        main = tk.Canvas(self.root, highlightthickness=0, bg=BG)
        main.pack()
        self.sky = main
        self.banner = SkyText(main, BANNER, ACCENT, 9)
        self.info = SkyText(main, "> no video loaded", TEXT, 10)
        self.open_button = Button(main, "OPEN VIDEO", self.ask_open, primary=True)
        self.cards = []
        self.canvases, self.frame_entries, self.time_entries = [], [], []
        self.shown, self.images, self.step_buttons = [None, None], [None, None], []
        for side, (title, color) in enumerate(zip(CARD_TITLES, (START, END))):
            card = Box(main, title, color)
            self.cards.append(card)
            body = card.body
            canvas = tk.Canvas(body, width=self.pw, height=self.ph, bg="#000000",
                               highlightthickness=0)
            canvas.pack()
            canvas.create_text(self.pw / 2, self.ph / 2, text="[ DROP A VIDEO HERE ]",
                               fill=MUTED, font=(FONT, 12))
            self.canvases.append(canvas)
            canvas.bind("<ButtonPress-1>", lambda e, s=side: self.pick(s))

            fields = tk.Frame(body, bg=BG)
            fields.pack(pady=(gap, 0))
            label(fields, "frame>", MUTED).pack(side="left")
            frame_entry = entry(fields, 8)
            frame_entry.pack(side="left", padx=(4, 14), ipady=2)
            label(fields, "starts_s>" if side == 0 else "ends_s>",
                  MUTED).pack(side="left")
            time_entry = entry(fields, 10)
            time_entry.pack(side="left", padx=4, ipady=2)
            self.frame_entries.append(frame_entry)
            self.time_entries.append(time_entry)
            for widget, kind in ((frame_entry, "frame"), (time_entry, "time")):
                widget.bind("<KeyRelease>", lambda e, s=side, k=kind: self.typing(e, s, k))
                widget.bind("<Return>", lambda e, s=side, k=kind: self.commit(s, k))
                widget.bind("<FocusOut>", lambda e, s=side, k=kind: self.commit(s, k))
                widget.bind("<Up>", lambda e, s=side: self.step(s, 1))
                widget.bind("<Down>", lambda e, s=side: self.step(s, -1))
                widget.bind("<Left>", lambda e, s=side: self.entry_arrow(s, e, -1))
                widget.bind("<Right>", lambda e, s=side: self.entry_arrow(s, e, 1))
                widget.bind("<FocusIn>", lambda e, s=side: self.set_active(s))

            steps = tk.Frame(body, bg=BG)
            steps.pack(pady=(gap // 2, 0))
            for text, amount in (("-1s", "-s"), ("-10", -10), ("-1", -1),
                                 ("+1", 1), ("+10", 10), ("+1s", "s")):
                button = Button(steps, text, lambda s=side, a=amount: self.step(s, a))
                button.pack(side="left", padx=1)
                self.step_buttons.append(button)

        trim = Box(main, "TRIM: drag the [ and ] handles")
        self.selection_label = label(trim.body, "selection: -", MUTED, anchor="w", width=1)
        self.selection_label.pack(fill="x")
        self.timeline_font = tkfont.Font(family=FONT, size=11, weight="bold")
        self.timeline = tk.Canvas(trim.body, height=self.px(28), width=1, bg=BG,
                                  highlightthickness=0, cursor="hand2")
        self.timeline.pack(fill="x")
        self.timeline.bind("<Configure>", lambda e: self.draw_timeline())
        self.timeline.bind("<ButtonPress-1>", self.press)
        self.timeline.bind("<B1-Motion>", self.drag)

        sound = Box(main, "AUDIO: volume is applied per track, then master")
        self.build_audio(sound.body)

        output = Box(main, "OUTPUT: h264_nvenc")
        box = output.body
        box.columnconfigure(1, weight=1)
        label(box, "size_limit>", MUTED).grid(row=0, column=0, sticky="w")
        size_row = tk.Frame(box, bg=BG)
        size_row.grid(row=0, column=1, columnspan=2, sticky="w", padx=8)
        self.size_var = tk.StringVar(value="20")
        self.size_entry = entry(size_row, 7, self.size_var)
        self.size_entry.pack(side="left", ipady=2)
        label(size_row, "MB", MUTED).pack(side="left", padx=(6, 18))
        self.estimate = label(size_row, "", MUTED)
        self.estimate.pack(side="left")
        self.size_var.trace_add("write", lambda *a: self.update_estimate())

        label(box, "save_as>", MUTED).grid(row=1, column=0, sticky="w", pady=(gap, 0))
        self.output_var = tk.StringVar()
        self.output_entry = entry(box, 20, self.output_var)
        self.output_entry.grid(row=1, column=1, sticky="ew", padx=8, pady=(gap, 0), ipady=2)
        self.output_entry.bind("<Key>", lambda e: setattr(self, "output_chosen", True))
        self.browse_button = Button(box, "BROWSE", self.ask_output)
        self.browse_button.grid(row=1, column=2, pady=(gap, 0))

        bottom = tk.Frame(main, bg=BG, padx=gap, pady=gap // 2)
        self.create_button = Button(bottom, "CREATE COPY", self.create, primary=True)
        self.create_button.pack(side="right")
        self.cancel_button = Button(bottom, "CANCEL", self.cancel.set)
        self.cancel_button.pack(side="right", padx=8)
        self.play_button = Button(bottom, "PLAY PREVIEW", self.open_player, primary=True)
        self.play_button.pack(side="right", padx=(0, 8))
        self.root.bind("<Left>", lambda e: self.arrow(e, -1))
        self.root.bind("<Right>", lambda e: self.arrow(e, 1))
        self.set_active(0)
        status = tk.Frame(bottom, bg=BG)
        status.pack(side="left", fill="x", expand=True, padx=(0, 10))
        self.status = label(status, "> ready", MUTED, anchor="w", width=1)
        self.status.pack(fill="x")
        self.progress = AsciiBar(status)
        self.progress.pack(fill="x")

        self.panels = [trim, sound, output, bottom]
        self.windows = {widget: main.create_window(0, 0, window=widget, anchor="nw")
                        for widget in (self.open_button, *self.cards, *self.panels)}
        self.layout()

    def layout(self):
        """Position the panels, leaving sky around them."""
        canvas, gap = self.sky, self.px(8)
        canvas.update_idletasks()
        card_width = max(card.winfo_reqwidth() for card in self.cards)
        content = card_width * 2 + gap
        spare = (self.root.winfo_screenwidth() - content - self.px(40)) // 2
        margin = max(self.px(16), min(self.px(200), spare))
        width = content + margin * 2

        top = self.px(10)
        self.banner.place(margin, top)
        banner_bottom = canvas.bbox(self.banner.item)[3]
        self.info.place(margin, banner_bottom + self.px(6))
        header = canvas.bbox(self.info.item)[3] + gap
        canvas.coords(self.windows[self.open_button],
                      margin + content - self.open_button.winfo_reqwidth(),
                      banner_bottom - self.open_button.winfo_reqheight())

        for i, card in enumerate(self.cards):
            canvas.coords(self.windows[card], margin + i * (card_width + gap), header)
            canvas.itemconfig(self.windows[card], width=card_width)
        y = header + max(card.winfo_reqheight() for card in self.cards) + gap
        for panel in self.panels:
            canvas.coords(self.windows[panel], margin, y)
            canvas.itemconfig(self.windows[panel], width=content)
            y += panel.winfo_reqheight() + gap
        height = y + self.px(4)
        canvas.config(width=width, height=height)
        draw_sky(canvas, width, height, margin, header, self.scale)
        canvas.tag_raise("front")

    def build_audio(self, body):
        holder = tk.Frame(body, bg=BG)
        holder.pack(fill="x")
        self.track_canvas = tk.Canvas(holder, bg=BG, highlightthickness=0, height=1, width=1)
        self.track_canvas.pack(side="left", fill="x", expand=True)
        style = ttk.Style(self.root)
        style.theme_use("clam")
        style.configure("Night.Vertical.TScrollbar", background=LINE, troughcolor=FIELD,
                        bordercolor=BG, arrowcolor=TEXT, lightcolor=LINE, darkcolor=LINE)
        self.track_scroll = ttk.Scrollbar(holder, command=self.track_canvas.yview,
                                          style="Night.Vertical.TScrollbar")
        self.track_canvas.config(yscrollcommand=self.track_scroll.set)
        self.track_list = tk.Frame(self.track_canvas, bg=BG)
        window = self.track_canvas.create_window(0, 0, window=self.track_list, anchor="nw")
        self.track_canvas.bind("<Configure>", lambda e: self.track_canvas.itemconfig(
            window, width=e.width))
        self.track_list.columnconfigure(0, weight=1)
        self.root.bind_all("<MouseWheel>", self.wheel)

        controls = tk.Frame(body, bg=BG)
        controls.pack(fill="x", pady=(self.px(4), 0))
        self.mix_toggle = Toggle(controls, "mix kept tracks into one", False, self.set_mix)
        self.mix_toggle.pack(side="left")
        self.master_slider = Slider(controls, self.set_master)
        self.master_slider.pack(side="right")
        label(controls, "master>", MUTED).pack(side="right", padx=(0, 6))
        self.audio_summary = label(controls, "", MUTED)
        self.audio_summary.pack(side="left", padx=14)
        self.show_tracks()

    def show_tracks(self):
        """Rebuild the track rows for the loaded video."""
        for child in self.track_list.winfo_children():
            child.destroy()
        streams = self.video.audio if self.video else []
        self.audio = AudioMix(len(streams))
        self.audio_widgets = []
        for i, stream in enumerate(streams):
            toggle = Toggle(self.track_list, describe_track(i + 1, stream), True,
                            lambda value, n=i: self.set_keep(n, value))
            toggle.grid(row=i, column=0, sticky="w")
            slider = Slider(self.track_list, lambda value, n=i: self.set_volume(n, value))
            slider.grid(row=i, column=1, sticky="e")
            self.audio_widgets.append((toggle, slider))
        if not streams:
            text = "no audio tracks" if self.video else "no video loaded"
            label(self.track_list, text, MUTED).grid(row=0, column=0, sticky="w")
        self.mix_toggle.value = False
        self.master_slider.percent = 100
        self.track_list.update_idletasks()
        rows = max(1, len(streams))
        row_height = self.track_list.winfo_reqheight() / rows
        # Up to three rows are shown at once; more than that scrolls.
        self.track_canvas.config(height=int(row_height * min(rows, 3)),
                                 scrollregion=(0, 0, 0, self.track_list.winfo_reqheight()))
        self.track_canvas.yview_moveto(0)
        if rows > 3:
            self.track_scroll.pack(side="right", fill="y")
        else:
            self.track_scroll.pack_forget()
        self.update_audio_summary()
        if getattr(self, "panels", None):
            self.layout()               # the audio panel may have changed height

    def wheel(self, event):
        over = str(event.widget)
        if over.startswith(str(self.track_canvas)) and len(self.audio.keep) > 3:
            self.track_canvas.yview_scroll(-1 if event.delta > 0 else 1, "units")

    def set_keep(self, track, value):
        self.audio.keep[track] = value
        self.audio_widgets[track][1].enable(value)
        self.update_audio_summary()
        self.update_estimate()

    def set_volume(self, track, value):
        self.audio.volume[track] = value

    def set_master(self, value):
        self.audio.master = value

    def set_mix(self, value):
        self.audio.mix = value
        self.update_audio_summary()
        self.update_estimate()

    def update_audio_summary(self):
        count = self.audio.output_tracks()
        if not self.audio.keep:
            text = ""
        elif not count:
            text = "-> copy will be silent"
        else:
            text = f"-> {count} audio track{'s' if count > 1 else ''} in the copy"
        self.audio_summary.config(text=text, fg=WARN if self.audio.keep and not count
                                  else MUTED)

    def set_ready(self):
        busy = self.worker is not None or self.loading
        ready = self.video is not None and not busy
        self.open_button.enable(not busy)
        self.create_button.enable(ready)
        self.browse_button.enable(ready)
        self.cancel_button.enable(self.worker is not None)
        for button in self.step_buttons:
            button.enable(ready)
        has_audio = ready and bool(self.audio.keep)
        self.mix_toggle.enable(has_audio)
        self.master_slider.enable(has_audio)
        for track, (toggle, slider) in enumerate(self.audio_widgets):
            toggle.enable(ready)
            slider.enable(ready and self.audio.keep[track])
        for widget in (*self.frame_entries, *self.time_entries,
                       self.size_entry, self.output_entry):
            widget.config(state="normal" if ready or widget is self.size_entry
                          and not busy else "disabled")
        self.play_button.enable(self.video is not None and not self.loading)

    # ---- keyboard and playback

    def set_active(self, side):
        """Remember which end the Left and Right keys move, and mark it."""
        self.active = side
        for i, (card, title) in enumerate(zip(self.cards, CARD_TITLES)):
            card.title_label.config(text=title + ("  << arrow keys >>" if i == side else ""))

    def arrow(self, event, amount):
        if isinstance(event.widget, tk.Entry):
            return None                 # text fields handle their own cursor
        self.step(self.active, amount)
        return "break"

    def entry_arrow(self, side, event, amount):
        self.set_active(side)
        if event.widget.get() != getattr(event.widget, "shown", None):
            return None                 # something half typed: move the cursor
        return self.step(side, amount)

    def pick(self, side):
        self.set_active(side)
        self.canvases[side].focus_set()     # also applies a half-typed field

    def playback_state(self):
        """Everything that changes what the playback preview should look like."""
        return (self.video, tuple(self.frames), tuple(self.audio.keep),
                tuple(self.audio.volume), self.audio.master)

    def open_player(self):
        if not self.video or self.loading:
            return
        for side in (0, 1):             # apply anything typed but not confirmed
            for kind in ("frame", "time"):
                frame = self.parse(side, kind)
                if frame is not None:
                    self.set_frame(side, frame)
        if self.player is None:
            self.player = Player(self)
        self.player.lift()
        self.player.focus_force()
        self.player.update()            # so the picture area has its real size
        self.player.restart()

    def close_player(self):
        if self.player is not None:
            self.player.close()

    def say(self, text, color=MUTED):
        self.status.config(text="> " + text, fg=color)

    # ---- opening

    def ask_open(self):
        path = filedialog.askopenfilename(
            title="Open video",
            filetypes=[("Videos", "*.mp4 *.mkv *.mov *.webm *.avi *.m4v *.ts"),
                       ("All files", "*.*")])
        if path:
            self.load(path)

    def dropped(self, paths):
        if self.worker or self.loading:
            self.say("busy: drop the video again when this finishes", WARN)
            return
        self.load(paths[0])             # one video at a time

    def load(self, path):
        self.loading = True
        self.set_ready()
        self.say("reading video...")

        def task():
            try:
                self.results.put(("loaded", Video(path)))
            except Exception as error:
                self.results.put(("load_failed", str(error)))

        threading.Thread(target=task, daemon=True).start()

    def loaded(self, video):
        self.close_player()
        self.preview_files.cleanup()
        self.video, self.loading = video, False
        self.frames = [0, video.count - 1]
        self.output_chosen = False
        self.progress["value"] = 0
        self.show_tracks()
        self.set_ready()
        self.info.config(text=f"> {os.path.basename(video.path)} | "
                              f"{video.width}x{video.height} | {video.fps:.2f} fps | "
                              f"{video.count} frames | {video.duration:.3f} s | "
                              f"{video.size / MB:.1f} MB")
        self.output_var.set(self.default_output())
        self.refresh(0)
        self.refresh(1)
        self.say("HDR source: the H.264 copy may look washed out." if video.hdr
                 else "ready")

    def default_output(self):
        stem = os.path.splitext(self.video.path)[0]
        stem = re.sub(r" \([\d.]+MB\)( \d+)?$", "", stem)
        tag = self.size_var.get().strip() or "20"
        tag = "".join(c for c in tag if c.isdigit() or c == ".") or "20"
        path, n = f"{stem} ({tag}MB).mp4", 2
        while os.path.exists(path):
            path, n = f"{stem} ({tag}MB) {n}.mp4", n + 1
        return os.path.normpath(path)

    def ask_output(self):
        current = self.output_var.get()
        path = filedialog.asksaveasfilename(
            title="Save copy as", defaultextension=".mp4",
            initialdir=os.path.dirname(current), initialfile=os.path.basename(current),
            filetypes=[("MP4 video", "*.mp4")])
        if path:
            self.output_var.set(os.path.normpath(path))
            self.output_chosen = True

    # ---- selection

    def set_frame(self, side, frame, keep=None):
        """Move one end of the selection; the other follows if they would cross."""
        if not self.video:
            return
        frame = max(0, min(self.video.count - 1, frame))
        other = 1 - side
        self.frames[side] = frame
        crossed = self.frames[0] > self.frames[1]
        if crossed:
            self.frames[other] = frame
        self.refresh(side, keep)
        if crossed:
            self.refresh(other)

    def refresh(self, side, keep=None):
        frame = self.frames[side]
        time = self.video.start_time(frame) if side == 0 else self.video.end_time(frame)
        for kind, widget, text in (("frame", self.frame_entries[side], str(frame + 1)),
                                   ("time", self.time_entries[side], f"{time:.3f}")):
            if kind != keep:
                widget.delete(0, "end")
                widget.insert(0, text)
                widget.shown = text
        self.show_preview(side, frame)
        self.draw_timeline()
        self.update_estimate()

    def show_preview(self, side, frame):
        if self.shown[side] != (self.video, frame):
            self.shown[side] = (self.video, frame)
            self.previewers[side].request(self.video, frame, self.pw, self.ph)

    def parse(self, side, kind):
        """Frame typed in a field, or None while it is not a usable number."""
        widget = (self.frame_entries if kind == "frame" else self.time_entries)[side]
        text = widget.get().strip().replace(",", ".")
        if not self.video or text == getattr(widget, "shown", None):
            return None
        try:
            if kind == "frame":
                frame = int(text) - 1
            elif side == 0:
                frame = self.video.frame_at_start(float(text))
            else:
                frame = self.video.frame_at_end(float(text))
        except (ValueError, OverflowError):
            return None
        return max(0, min(self.video.count - 1, frame))

    def typing(self, event, side, kind):
        """Preview what is being typed without moving the selection yet."""
        if event.keysym in ("Return", "Tab", "Up", "Down"):
            return
        frame = self.parse(side, kind)
        if frame is not None:
            self.show_preview(side, frame)
            edge = "start" if side == 0 else "end"
            self.say(f"Preview: the copy would {edge} on frame {frame + 1}. "
                     "Press Enter to apply.")

    def commit(self, side, kind):
        if not self.video or self.worker or self.loading:
            return
        frame = self.parse(side, kind)
        if frame is None:
            self.refresh(side)          # restore invalid or unchanged text
        else:
            self.set_frame(side, frame)
            self.say("ready")

    def step(self, side, amount):
        if self.video and not self.worker and not self.loading:
            self.set_active(side)
            if amount in ("s", "-s"):
                amount = round(self.video.fps) * (1 if amount == "s" else -1)
            self.set_frame(side, self.frames[side] + amount)
        return "break"

    # ---- timeline

    def cells(self):
        """(character width, number of track characters) of the timeline."""
        cell = max(1, self.timeline_font.measure("#"))
        return cell, max(1, self.timeline.winfo_width() // cell - 2)

    def x_of(self, fraction):
        cell, count = self.cells()
        return cell + fraction * count * cell

    def selection_fractions(self):
        return (self.video.start_time(self.frames[0]) / self.video.duration,
                self.video.end_time(self.frames[1]) / self.video.duration)

    def draw_timeline(self):
        canvas = self.timeline
        canvas.delete("all")
        cell, count = self.cells()
        middle = self.px(14)
        first, last = self.selection_fractions() if self.video else (1.0, 0.0)
        for i in range(count):
            inside = first <= (i + 0.5) / count <= last
            canvas.create_text(cell + i * cell, middle, anchor="w",
                               text="#" if inside else "-",
                               fill=TEXT if inside else LINE, font=self.timeline_font)
        if not self.video:
            return
        for x, mark, color, anchor in ((self.x_of(first), "[", START, "e"),
                                       (self.x_of(last), "]", END, "w")):
            canvas.create_rectangle(x - (cell if anchor == "e" else 0), 0,
                                    x + (cell if anchor == "w" else 0), middle * 2,
                                    fill=color, width=0)
            canvas.create_text(x, middle, text=mark, anchor=anchor, fill=BG,
                               font=self.timeline_font)

    def press(self, event):
        if not self.video or self.worker or self.loading:
            return
        self.timeline.focus_set()
        left, right = (self.x_of(f) for f in self.selection_fractions())
        if abs(left - right) < 2:
            self.dragging = 0 if event.x < left else 1
        else:
            self.dragging = 0 if abs(event.x - left) <= abs(event.x - right) else 1
        self.set_active(self.dragging)
        self.drag(event)

    def drag(self, event):
        if self.dragging is None or not self.video or self.worker or self.loading:
            return
        span = self.x_of(1) - self.x_of(0)
        time = max(0.0, min(1.0, (event.x - self.x_of(0)) / span)) * self.video.duration
        if self.dragging == 0:
            frame = self.video.frame_at_start(time)
        else:
            frame = self.video.frame_at_end(time)
        self.set_frame(self.dragging, frame)

    # ---- encoding

    def target_bytes(self):
        try:
            value = float(self.size_var.get().replace(",", "."))
        except ValueError:
            return None
        return int(value * MB) if 0 < value < 1e6 else None

    def update_estimate(self):
        if not self.video:
            return
        first, last = self.frames
        seconds = self.video.end_time(last) - self.video.start_time(first)
        self.selection_label.config(
            text=f"selection: frames {first + 1}..{last + 1}  ({last - first + 1} frames, "
                 f"{seconds:.3f} s)")
        target = self.target_bytes()
        if target is None:
            self.estimate.config(text="Enter a size in MB", fg=END)
            return
        if not self.output_chosen and not self.worker:
            self.output_var.set(self.default_output())
        bps, _ = plan_bitrate(self.video, first, last, target, self.audio)
        if bps < MIN_VIDEO_BPS:
            self.estimate.config(text="Too long for this size", fg=END)
            return
        # Bits per pixel per frame, a rough guide to how the copy will look.
        quality = bps / (self.video.width * self.video.height * self.video.fps)
        text = f"Video bitrate about {bps / 1e6:.2f} Mbps"
        if quality < 0.04:
            self.estimate.config(text=text + "  !! expect blocking", fg=WARN)
        else:
            self.estimate.config(text=text, fg=MUTED)

    def create(self):
        for side in (0, 1):             # apply anything typed but not confirmed
            for kind in ("frame", "time"):
                frame = self.parse(side, kind)
                if frame is not None:
                    self.set_frame(side, frame)
        target = self.target_bytes()
        output = self.output_var.get().strip()
        if target is None or not output:
            messagebox.showerror("Clip Fitter", "Set a size limit and a file name.")
            return
        if not output.lower().endswith(".mp4"):
            output += ".mp4"
        output = os.path.abspath(output)
        video, (first, last) = self.video, self.frames
        audio = self.audio.copy()
        if os.path.exists(output):
            if os.path.samefile(output, video.path):
                messagebox.showerror("Clip Fitter",
                                     "Choose a different name: that is the original.")
                return
            if not messagebox.askyesno("Clip Fitter", "Replace the existing file?\n\n" + output):
                return
        self.output_var.set(output)
        self.cancel.clear()
        self.progress["value"] = 0

        def task():
            try:
                size = encode(video, first, last, target, output,
                              lambda f, a: self.results.put(("progress", f, a)),
                              self.cancel, audio)
                self.results.put(("done", output, size))
            except Cancelled:
                self.results.put(("cancelled",))
            except Exception as error:
                self.results.put(("failed", str(error)))

        self.worker = threading.Thread(target=task, daemon=True)
        self.set_ready()
        self.say("encoding...", TEXT)
        self.worker.start()

    # ---- messages from background threads

    def poll(self):
        try:
            while True:
                self.handle(*self.results.get_nowait())
        except queue.Empty:
            pass
        self.root.after(40, self.poll)

    def handle(self, kind, *data):
        if kind == "preview":
            side, video, frame, image, error = data
            if self.shown[side] != (video, frame):
                return                  # a newer frame is on its way
            canvas = self.canvases[side]
            canvas.delete("all")
            if error:
                canvas.create_text(self.pw / 2, self.ph / 2, text="[ NO PREVIEW ]",
                                   fill=MUTED, font=(FONT, 12))
                return
            self.images[side] = tk.PhotoImage(data=image, format="PPM")
            canvas.create_image(self.pw / 2, self.ph / 2, image=self.images[side])
            tag = canvas.create_text(8, 8, anchor="nw", fill="white",
                                     font=(FONT, 10, "bold"),
                                     text=f"frame {frame + 1} @ {video.start_time(frame):.3f}s")
            x1, y1, x2, y2 = canvas.bbox(tag)
            canvas.create_rectangle(x1 - 4, y1 - 2, x2 + 4, y2 + 2, fill="#000000", width=0)
            canvas.tag_raise(tag)
        elif kind == "dropped":
            self.dropped(data[0])
        elif kind == "loaded":
            self.loaded(data[0])
        elif kind == "load_failed":
            self.loading = False
            self.set_ready()
            self.say("Could not open that file.", END)
            messagebox.showerror("Could not open video", data[0][-900:])
        elif kind == "progress":
            fraction, attempt = data
            self.progress["value"] = fraction
            extra = f" (attempt {attempt}, lowering bitrate to fit)" if attempt > 1 else ""
            if not self.cancel.is_set():
                self.say(f"encoding...{extra}", TEXT)
        else:
            self.worker = None
            self.set_ready()
            if kind == "done":
                path, size = data
                self.progress["value"] = 1.0
                self.say(f"done: {size / MB:.2f} MB -> {os.path.basename(path)}", START)
                self.output_chosen = False
                self.output_var.set(self.default_output())
            elif kind == "cancelled":
                self.progress["value"] = 0
                self.say("Cancelled. No file was written.")
            else:
                self.progress["value"] = 0
                self.say("Encoding failed.", END)
                messagebox.showerror("Encoding failed", data[0])

    def close(self):
        if self.worker:
            if not messagebox.askyesno("Clip Fitter", "Stop encoding and quit?"):
                return
            self.cancel.set()
            if self.worker:
                self.worker.join(timeout=10)
        self.close_player()
        self.preview_files.cleanup()
        self.root.destroy()


def dark_title_bar(root, own=False):
    if sys.platform == "win32":
        try:
            import ctypes
            root.update_idletasks()
            window = ctypes.windll.user32.GetParent(root.winfo_id())
            if own and not window:
                return
            on = ctypes.c_int(1)
            for attribute in (20, 19):
                if not ctypes.windll.dwmapi.DwmSetWindowAttribute(
                        window, attribute, ctypes.byref(on), ctypes.sizeof(on)):
                    break
        except (OSError, AttributeError):
            pass


def enable_file_drop(root, on_drop):
    """Accept files dragged from Explorer onto the window (Windows only).

    on_drop(paths) runs inside the window procedure, so it must not call Tk;
    it should only hand the paths over, for example through a queue.
    """
    if sys.platform != "win32":
        return None
    import ctypes
    from ctypes import wintypes

    user32 = ctypes.WinDLL("user32", use_last_error=True)
    shell32 = ctypes.WinDLL("shell32")
    lresult = wintypes.LPARAM
    window_proc = ctypes.WINFUNCTYPE(lresult, wintypes.HWND, wintypes.UINT,
                                     wintypes.WPARAM, wintypes.LPARAM)
    set_long = getattr(user32, "SetWindowLongPtrW", user32.SetWindowLongW)
    set_long.argtypes = [wintypes.HWND, ctypes.c_int, ctypes.c_void_p]
    set_long.restype = ctypes.c_void_p
    user32.CallWindowProcW.argtypes = [ctypes.c_void_p, wintypes.HWND, wintypes.UINT,
                                       wintypes.WPARAM, wintypes.LPARAM]
    user32.CallWindowProcW.restype = lresult
    user32.GetParent.argtypes = [wintypes.HWND]
    user32.GetParent.restype = wintypes.HWND
    shell32.DragAcceptFiles.argtypes = [wintypes.HWND, wintypes.BOOL]
    shell32.DragQueryFileW.argtypes = [wintypes.WPARAM, wintypes.UINT,
                                       wintypes.LPWSTR, wintypes.UINT]
    shell32.DragQueryFileW.restype = wintypes.UINT
    shell32.DragFinish.argtypes = [wintypes.WPARAM]

    window = user32.GetParent(root.winfo_id())      # the top-level frame
    previous = None

    def handle(hwnd, message, wparam, lparam):
        if message != 0x0233:                       # WM_DROPFILES
            return user32.CallWindowProcW(previous, hwnd, message, wparam, lparam)
        try:
            paths = []
            for i in range(shell32.DragQueryFileW(wparam, 0xFFFFFFFF, None, 0)):
                length = shell32.DragQueryFileW(wparam, i, None, 0) + 1
                buffer = ctypes.create_unicode_buffer(length)
                shell32.DragQueryFileW(wparam, i, buffer, length)
                paths.append(buffer.value)
            if paths:
                on_drop(paths)
        finally:
            shell32.DragFinish(wparam)
        return 0

    callback = window_proc(handle)
    previous = set_long(window, -4, ctypes.cast(callback, ctypes.c_void_p))   # GWLP_WNDPROC
    if not previous:
        return None
    shell32.DragAcceptFiles(window, True)
    root.drop_callback = callback       # must stay alive as long as the window
    return window


def main():
    if sys.platform == "win32":
        try:
            import ctypes
            ctypes.windll.shcore.SetProcessDpiAwareness(1)   # sharp text and frames
        except (OSError, AttributeError):
            pass
    root = tk.Tk()
    root.withdraw()
    problem = check_tools()
    if problem:
        messagebox.showerror("Clip Fitter", problem)
        return
    remove_stale_previews()
    app = App(root)
    atexit.register(app.preview_files.cleanup)
    dark_title_bar(root)
    root.update_idletasks()
    left = max(0, (root.winfo_screenwidth() - root.winfo_reqwidth()) // 2)
    root.geometry(f"+{left}+0")
    root.deiconify()
    root.update_idletasks()
    enable_file_drop(root, lambda paths: app.results.put(("dropped", paths)))
    if len(sys.argv) > 1:               # a video dropped onto the script
        app.load(sys.argv[1])
    root.mainloop()


if __name__ == "__main__":
    main()
