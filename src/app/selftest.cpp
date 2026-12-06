#include "app/selftest.h"

#include <windows.h>

#include <timeapi.h>
#include <wincodec.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <random>
#include <thread>

#include "app/main_window.h"
#include "app/player_window.h"
#include "core/settings.h"
#include "core/shell_menu.h"
#include "core/update.h"
#include "core/util.h"
#include "media/converter.h"
#include "media/gpu.h"

// The test clips draw their frame number as twelve bits: a grey square for each bit that is
// set, 100 x 100 pixels of a 1920 x 1080 picture, bit b at x = 120 + 140 b, y = 120. Reading
// them back from the screen shows that exactly the right frame is there.

namespace app {
namespace {

using Clock = std::chrono::steady_clock;

double Since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

struct Capture {
    int width = 0, height = 0;
    std::vector<unsigned> pixels;               // 0xAARRGGBB, top row first
};

// What is really on screen in this rectangle (screen pixels).
Capture Grab(const RECT& area) {
    Capture capture{(int)(area.right - area.left), (int)(area.bottom - area.top)};
    HDC screen = GetDC(nullptr);
    HDC memory = CreateCompatibleDC(screen);
    BITMAPINFO info{{sizeof(BITMAPINFOHEADER), capture.width, -capture.height, 1, 32, BI_RGB}};
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(memory, bitmap);
    BitBlt(memory, 0, 0, capture.width, capture.height, screen, area.left, area.top, SRCCOPY | CAPTUREBLT);
    GdiFlush();
    capture.pixels.assign((unsigned*)bits, (unsigned*)bits + (size_t)capture.width * capture.height);
    SelectObject(memory, old);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return capture;
}

void SavePng(Capture capture, const std::wstring& path) {
    for (unsigned& pixel : capture.pixels) pixel |= 0xff000000;
    ui::ComPtr<IWICImagingFactory> factory;
    ui::ComPtr<IWICStream> stream;
    ui::ComPtr<IWICBitmapEncoder> encoder;
    ui::ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
        FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)))
        return;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    frame->SetSize(capture.width, capture.height);
    frame->SetPixelFormat(&format);
    frame->WritePixels(capture.height, capture.width * 4, (UINT)(capture.pixels.size() * 4),
                       (BYTE*)capture.pixels.data());
    frame->Commit();
    encoder->Commit();
}

// The frame number drawn in the video picture that covers this screen rectangle. `part` is what
// of the 1920 x 1080 picture is there; the bits outside it read as 0.
int NumberOnScreen(const RECT& picture, const core::Crop& part = {0, 0, 1920, 1080}) {
    const Capture capture = Grab(picture);
    int number = 0;
    for (int bit = 0; bit < 12; ++bit) {
        const int source = 170 + bit * 140;
        if (source < part.x || source >= part.x + part.width || part.y > 205 || part.y + part.height <= 205) continue;
        const int x = (source - part.x) * capture.width / part.width;
        const int y = (205 - part.y) * capture.height / part.height;    // below the caption on small pictures
        if ((capture.pixels[(size_t)y * capture.width + x] >> 16 & 0xff) > 80) number |= 1 << bit;
    }
    return number;
}

std::wstring Box(const core::Crop& crop) {
    return core::Format(L"%dx%d at %d,%d", crop.width, crop.height, crop.x, crop.y);
}

RECT OnScreen(const ui::Window& window, const ui::Rect& area) {
    POINT origin{0, 0};
    ClientToScreen(window.Handle(), &origin);
    const float scale = window.Scale();
    return {origin.x + std::lround(area.x * scale), origin.y + std::lround(area.y * scale),
            origin.x + std::lround(area.Right() * scale), origin.y + std::lround(area.Bottom() * scale)};
}

BOOL CALLBACK FindOtherMonitor(HMONITOR monitor, HDC, RECT*, LPARAM result) {
    MONITORINFO info{sizeof info};
    GetMonitorInfoW(monitor, &info);
    if (!(info.dwFlags & MONITORINFOF_PRIMARY)) *reinterpret_cast<RECT*>(result) = info.rcWork;
    return TRUE;
}

double Loudness(const media::Sound& sound) {
    double sum = 0;
    for (float sample : sound.samples) sum += (double)sample * sample;
    return 20 * std::log10(std::sqrt(sum / std::max<size_t>(1, sound.samples.size())) + 1e-12);
}

std::wstring RegistryText(const std::wstring& key) {
    wchar_t value[1024]{};
    DWORD size = sizeof value;
    RegGetValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value, &size);
    return value;
}

const wchar_t* YesNo(bool value) { return value ? L"yes" : L"NO"; }

// Milliseconds since this process was started.
double ProcessAge() {
    FILETIME created, exited, kernel, user, now;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    GetSystemTimePreciseAsFileTime(&now);
    const auto value = [](const FILETIME& t) { return (long long)t.dwHighDateTime << 32 | t.dwLowDateTime; };
    return (value(now) - value(created)) / 10000.0;
}

}  // namespace

class SelfTest {
public:
    SelfTest(const std::wstring& video, const std::wstring& report)
        : video_(video), report_(report), folder_(core::Folder(core::FullPath(report))) {}

    int Run() {
        try {
            if (Start()) {
                Previews();
                ArrowKeys();
                Resizing();
                SizeLimitMemory();
                RightClickMenu();
                Encoding();
                Cropping();
                Player();
                Closing();
            }
        } catch (const core::Error& error) {
            Log(L"FAILED: " + error.message);
        } catch (const std::exception& error) {
            Log(L"FAILED: " + core::Wide(error.what()));
        }
        Log(L"done");
        if (window_.Alive()) window_.Destroy();
        return failures_ ? 1 : 0;
    }

private:
    using Mode = PlayerWindow::Mode;

    void Log(const std::wstring& line) {
        text_ += core::Utf8(line) + "\r\n";
        std::ofstream(report_, std::ios::binary) << text_;
    }

    void Check(bool good, const std::wstring& line) {
        if (!good) ++failures_;
        Log((good ? L"  ok    " : L"  FAIL  ") + line);
    }

    bool Until(const std::function<bool()>& condition, double seconds = 60) {
        const Clock::time_point start = Clock::now();
        bool met = false;
        ui::RunLoop([&] { return (met = condition()) || Since(start) > seconds * 1000; }, 1);
        return met;
    }

    void Wait(double seconds) { Until([] { return false; }, seconds); }

    // Milliseconds from doing `change` until `shown` holds.
    double Time(const std::function<void()>& change, const std::function<bool()>& shown) {
        const Clock::time_point start = Clock::now();
        change();
        return Until(shown, 10) ? Since(start) : -1;
    }

    static std::wstring List(const std::vector<double>& times) {
        std::wstring line;
        for (double t : times) line += core::Format(L"%.0f ", t);
        return line;
    }

    static std::wstring Summary(const std::vector<double>& times) {
        if (times.empty()) return L"none";
        std::vector<double> sorted = times;
        std::sort(sorted.begin(), sorted.end());
        double sum = 0;
        for (double t : sorted) sum += t;
        return core::Format(L"mean %.1f, median %.1f, max %.1f ms", sum / sorted.size(), sorted[sorted.size() / 2],
                            sorted.back());
    }

    void Shot(const ui::Window& window, const wchar_t* name) {
        RECT area;
        GetWindowRect(window.Handle(), &area);
        SavePng(Grab(area), core::Join(folder_, name));
    }

    // ---- main window

    bool Start() {
        if (!window_.Open()) {
            Log(L"FAILED: the window could not be created");
            return false;
        }
        Log(core::Format(L"window on screen %.0f ms after the process started", ProcessAge()));
        media::WarmGpu();
        RECT area;
        GetWindowRect(window_.Handle(), &area);
        Log(core::Format(L"window at %ld,%ld, %ld x %ld pixels (%.0f x %.0f)", area.left, area.top,
                         area.right - area.left, area.bottom - area.top, window_.Width(), window_.Height()));
        Wait(0.5);
        Shot(window_, L"shot_empty.png");

        const Clock::time_point start = Clock::now();
        window_.Load(video_);
        Until([&] { return window_.video_ && !window_.loading_; });
        if (!window_.video_) {
            Log(L"FAILED: the video was not loaded");
            return false;
        }
        const core::Video& video = *window_.video_;
        Log(core::Format(L"loaded in %.0f ms (%ls): %dx%d, %d frames, %.2f fps", Since(start),
                         video.fromIndex ? L"from the index" : L"full read", video.width, video.height, video.Count(),
                         video.fps));
        const double firstShown = Time([] {}, [&] { return window_.cards_[0].preview->Shown() == 0; });
        Log(core::Format(L"first frame on screen %.0f ms later", firstShown));
        Until([&] { return window_.encoderChecked_; }, 15);
        Log(L"encoder shown: " + window_.encoder_->Text());
        return true;
    }

    // The START or END picture, on screen.
    int PreviewNumber(int side) {
        Wait(0.1);
        const PreviewView* preview = window_.cards_[side].preview;
        return NumberOnScreen(OnScreen(window_, preview->PictureRect()));
    }

    double ShowFrame(int side, int frame) {
        return Time([&] { window_.SetFrame(side, frame); },
                    [&] { return window_.cards_[side].preview->Shown() == frame; });
    }

    void Previews() {
        Log(L"--- start/end previews (ms until the exact picture is on screen)");
        const int count = window_.video_->Count();
        Log(core::Format(L"last frame: %.0f ms after loading",
                         Time([] {}, [&] { return window_.cards_[1].preview->Shown() == count - 1; })));
        Check(PreviewNumber(0) == 0 && PreviewNumber(1) == count - 1,
              core::Format(L"pictures show frames %d and %d (expect 0, %d)", PreviewNumber(0), PreviewNumber(1), count - 1));

        std::mt19937 random(5);
        std::vector<double> times, onScreen;
        int wrong = 0;
        for (int i = 0; i < 8; ++i) {
            const int target = (int)(random() % count);
            // Timed twice: when the app says the picture is there, and when the screen shows it.
            const Clock::time_point start = Clock::now();
            times.push_back(ShowFrame(1, target));
            const RECT picture = OnScreen(window_, window_.cards_[1].preview->PictureRect());
            if (Until([&] { return NumberOnScreen(picture) == target; }, 2)) {
                onScreen.push_back(Since(start));
            } else {
                ++wrong;
                Log(core::Format(L"    wanted %d, screen shows %d", target, NumberOnScreen(picture)));
            }
            Wait(0.2);
        }
        Log(L"8 jumps to far frames: " + List(times));
        Log(L"  until on screen:     " + List(onScreen));
        Check(wrong == 0, core::Format(L"far jumps showing the wrong frame: %d", wrong));

        const int middle = count / 2;
        Log(core::Format(L"jump to middle: %.0f ms", ShowFrame(0, middle)));
        times.clear();
        for (int i = 0; i < 30; ++i) {
            times.push_back(Time([&] { window_.StepBy(0, {1, 0}); },
                                 [&] { return window_.cards_[0].preview->Shown() == middle + i + 1; }));
            Wait(0.033);                // key repeat speed
        }
        Log(L"30 x Right: " + List(times));
        Check(PreviewNumber(0) == middle + 30, core::Format(L"screen shows %d (expect %d)", PreviewNumber(0), middle + 30));

        const int threeQuarters = count * 3 / 4;
        Log(core::Format(L"jump to 3/4: %.0f ms", ShowFrame(1, threeQuarters)));
        times.clear();
        for (int i = 0; i < 30; ++i) {
            times.push_back(Time([&] { window_.StepBy(1, {-1, 0}); },
                                 [&] { return window_.cards_[1].preview->Shown() == threeQuarters - i - 1; }));
            Wait(0.033);
        }
        Log(L"30 x Left: " + List(times));
        Check(PreviewNumber(1) == threeQuarters - 30, core::Format(L"screen shows %d (expect %d)", PreviewNumber(1), threeQuarters - 30));

        Wait(1.5);
        Log(core::Format(L"decoded around the selection: %d pictures", window_.previews_->ReadyCount()));
        times.clear();
        std::mt19937 jumps(1);
        std::wstring each;
        for (int i = 0; i < 30; ++i) {
            const int target = (int)(jumps() % count);
            times.push_back(ShowFrame(0, target));
            each += core::Format(L"%.0f/%d ", times.back(), target - window_.video_->KeyFrameBefore(target));
        }
        Log(L"30 random jumps in a row: " + Summary(times));
        Log(L"  ms/frames after the keyframe: " + each);
    }

    void Pick(int side) {
        PreviewView* preview = window_.cards_[side].preview;
        window_.SetFocus(preview);
        static_cast<ui::Widget*>(preview)->MouseDown({});
    }

    void ArrowKeys() {
        Log(L"--- arrow keys");
        const int count = window_.video_->Count();
        window_.SetFrame(0, 10);
        window_.SetFrame(1, count - 11);
        Pick(0);
        for (int i = 0; i < 3; ++i) window_.SimulateKey(VK_RIGHT);
        Check(window_.frames_[0] == 13, core::Format(L"start picked, 3 x Right: %d (expect 13)", window_.frames_[0]));
        Pick(1);
        window_.SimulateKey(VK_LEFT);
        Check(window_.frames_[1] == count - 12,
              core::Format(L"end picked, Left: %d (expect %d)", window_.frames_[1], count - 12));
        window_.SetFocus(window_.cards_[1].frameField);
        window_.SimulateKey(VK_LEFT);
        Check(window_.frames_[1] == count - 13,
              L"end frame field, Left: field says " + window_.cards_[1].frameField->Text());

        const int first = window_.frames_[0], last = window_.frames_[1];
        window_.SetFocus(window_.sizeField_);
        window_.SimulateKey(VK_LEFT);
        Check(window_.frames_[0] == first && window_.frames_[1] == last, L"size field, Left leaves the frames alone");

        ui::TextField* start = window_.cards_[0].frameField;
        window_.SetFocus(start);
        start->SelectAll();
        window_.SimulateCharacters(L"40");
        Check(Until([&] { return window_.cards_[0].preview->Shown() == 39; }, 5) && window_.frames_[0] == first,
              L"typed 40: preview shows it, selection unchanged");
        window_.SimulateKey(VK_RETURN);
        Check(window_.frames_[0] == 39, core::Format(L"Enter applies it: %d (expect 39)", window_.frames_[0]));
        Pick(0);
        Wait(0.6);
        Shot(window_, L"shot_main.png");
    }

    // Both previews show their frame, and nothing is wider than the window.
    void CheckSize(const wchar_t* what) {
        Wait(1.0);
        const int first = PreviewNumber(0), last = PreviewNumber(1);
        const ui::Rect box = window_.cards_[0].preview->Bounds();
        Check(first == window_.frames_[0] && last == window_.frames_[1] &&
                  window_.createButton_->Bounds().Right() <= window_.Width(),
              core::Format(L"%ls: %.0f x %.0f, previews %.0f x %.0f showing %d and %d (expect %d, %d)", what,
                           window_.Width(), window_.Height(), box.w, box.h, first, last, window_.frames_[0],
                           window_.frames_[1]));
    }

    void Resizing() {
        Log(L"--- resizing");
        const D2D1_SIZE_F before{window_.Width(), window_.Height()};
        window_.Resize(600, 400);           // smaller than allowed
        CheckSize(L"smallest");
        Shot(window_, L"shot_smallest.png");
        window_.Resize(1600, 900);
        CheckSize(L"large");
        Shot(window_, L"shot_large.png");

        // Maximized and restored with the title bar button, without being activated.
        const LONG_PTR style = GetWindowLongPtrW(window_.Handle(), GWL_EXSTYLE);
        SetWindowLongPtrW(window_.Handle(), GWL_EXSTYLE, style | WS_EX_NOACTIVATE);
        window_.maximizeButton_->onClick();
        Check(window_.Maximized() && window_.maximizeButton_->tooltip == L"Restore", L"the maximize button maximizes");
        CheckSize(L"maximized");
        MONITORINFO monitor{sizeof monitor};
        GetMonitorInfoW(MonitorFromWindow(window_.Handle(), MONITOR_DEFAULTTONEAREST), &monitor);
        RECT client;
        GetClientRect(window_.Handle(), &client);
        MapWindowPoints(window_.Handle(), nullptr, reinterpret_cast<POINT*>(&client), 2);
        Check(EqualRect(&client, &monitor.rcWork),
              core::Format(L"maximized fills the work area: %ld,%ld to %ld,%ld (expect %ld,%ld to %ld,%ld)", client.left,
                           client.top, client.right, client.bottom, monitor.rcWork.left, monitor.rcWork.top,
                           monitor.rcWork.right, monitor.rcWork.bottom));
        Shot(window_, L"shot_maximized.png");
        window_.maximizeButton_->onClick();
        Check(!window_.Maximized() && window_.maximizeButton_->tooltip == L"Maximize" && window_.Width() == 1600 &&
                  window_.Height() == 900,
              core::Format(L"and restores: %.0f x %.0f (expect 1600 x 900)", window_.Width(), window_.Height()));
        SetWindowLongPtrW(window_.Handle(), GWL_EXSTYLE, style);
        window_.Resize(before.width, before.height);
        CheckSize(L"back to the first size");
    }

    void TypeSize(const wchar_t* text) {
        window_.SetFocus(window_.sizeField_);
        window_.sizeField_->SelectAll();
        window_.SimulateCharacters(text);
        window_.SetFocus(window_.cards_[0].frameField);     // leaving the field saves it
    }

    void SizeLimitMemory() {
        Log(L"--- the size limit is remembered");
        Check(window_.sizeField_->Text() == L"20", L"no settings file: " + window_.sizeField_->Text() + L" (expect 20)");
        TypeSize(L"12.5");
        Check(core::Settings::Load().sizeLimit == L"12.5", L"saved " + core::Settings::Load().sizeLimit);
        TypeSize(L"abc");
        Check(core::Settings::Load().sizeLimit == L"12.5", L"after typing abc: " + core::Settings::Load().sizeLimit);
        window_.RestoreSizeLimit();
        Check(window_.sizeField_->Text() == L"12.5", L"next run shows " + window_.sizeField_->Text());
        std::ofstream(core::Settings::FilePath(), std::ios::binary) << "{ not json";
        window_.RestoreSizeLimit();
        Check(window_.sizeField_->Text() == L"20", L"damaged file shows " + window_.sizeField_->Text());
        Check(window_.autoUpdate_->Checked() && core::Settings::Load().autoUpdate, L"auto-update is on by default");
        window_.autoUpdate_->onClick();
        const bool off = !window_.autoUpdate_->Checked() && !core::Settings::Load().autoUpdate;
        TypeSize(L"15");
        Check(off && !core::Settings::Load().autoUpdate && core::Settings::Load().sizeLimit == L"15",
              L"unticked, auto-update stays off when the size limit is saved");
        window_.autoUpdate_->onClick();
        Check(core::Settings::Load().autoUpdate, L"ticked again, it is on");
        Check(window_.copyToClipboard_->Checked() && core::Settings::Load().copyToClipboard,
              L"copying to the clipboard is on by default");
        window_.copyToClipboard_->onClick();
        Check(!window_.copyToClipboard_->Checked() && !core::Settings::Load().copyToClipboard &&
                  core::Settings::Load().autoUpdate,
              L"unticked, the clipboard copy is off and auto-update is untouched");
        window_.copyToClipboard_->onClick();
        Check(core::Settings::Load().copyToClipboard, L"ticked again, the clipboard copy is on");
        Check(!core::Settings::Load().window, L"no window place is stored before the first close");
        {
            core::Settings settings = core::Settings::Load();
            settings.window = core::WindowPlace{-1920, 40, 1072, 820, true};
            settings.Save();
            const core::Settings back = core::Settings::Load();
            Check(back.window && back.window->left == -1920 && back.window->top == 40 && back.window->width == 1072 &&
                      back.window->height == 820 && back.window->maximized && back.sizeLimit == L"15",
                  L"the window's place is stored, and the other settings with it");
            settings.window.reset();
            settings.Save();
        }
        Pick(0);
        Check(window_.mixToggle_->Checked() && window_.audio_.mix, L"mixing is on by default");
    }

    void RightClickMenu() {
        Log(L"--- right-click menu button");
        Check(window_.menuButton_->Enabled(), L"before: " + window_.menuButton_->Label());
        window_.menuButton_->onClick();
        Wait(0.2);
        Log(L"  .mkv command: " + RegistryText(core::shell_menu::KeyFor(L".mkv") + L"\\command"));
        Log(L"  .mov compress command: " +
            RegistryText(core::shell_menu::KeyFor(L".mov", L"ClipFitterCompress") + L"\\command"));
        Check(!window_.menuButton_->Enabled() && core::shell_menu::IsAdded(), L"after: " + window_.menuButton_->Label());
        Shot(window_, L"shot_menu.png");
        RegDeleteTreeW(HKEY_CURRENT_USER, core::shell_menu::ClassesKey().c_str());
        RegDeleteKeyW(HKEY_CURRENT_USER, core::shell_menu::ClassesKey().c_str());
    }

    void Encoding() {
        Log(L"--- create copy");
        window_.SetFrame(0, 30);
        window_.SetFrame(1, std::min(window_.video_->Count() - 1, 329));
        window_.sizeField_->SetText(L"8");
        const std::wstring output = core::Join(folder_, L"selftest-copy.mp4");
        const Clock::time_point start = Clock::now();
        window_.StartEncoding(*window_.CurrentJob(), output);
        Wait(0.3);
        Shot(window_, L"shot_encoding.png");
        Until([&] { return !window_.encoding_; }, 300);
        const double took = Since(start);
        const core::VideoPtr copy = core::Video::Open(output);
        Log(core::Format(L"%ls (%.0f ms)", window_.statusText_->Text().c_str(), took));
        Check(core::FileSize(output) <= 8'000'000 && copy->Count() == window_.frames_[1] - window_.frames_[0] + 1,
              core::Format(L"%lld bytes (limit 8000000), %d frames (expect %d), %dx%d", core::FileSize(output),
                           copy->Count(), window_.frames_[1] - window_.frames_[0] + 1, copy->width, copy->height));
    }

    // ---- crop

    // The box's geometry, on its own.
    void CropShapes() {
        const core::Crop whole = core::WholeFrame(1920, 1080);
        const core::Crop presets[] = {{0, 0, 1920, 1080},  {656, 0, 608, 1080}, {420, 0, 1080, 1080},
                                      {528, 0, 864, 1080}, {240, 0, 1440, 1080}, {0, 128, 1920, 822}};
        int wrong = 0;
        for (int i = 0; i < core::kAspectRatioCount; ++i) {
            const core::Crop crop = core::CentredCrop(core::kAspectRatios[i], 1920, 1080);
            if (crop == presets[i]) continue;
            ++wrong;
            Log(core::Format(L"    %ls gives ", core::kAspectRatios[i].name) + Box(crop));
        }
        Check(wrong == 0, core::Format(L"preset shapes of 1920x1080 that are wrong: %d", wrong));

        // Every size a side edge can snap to, some a pixel or two off its shape, scaled by nothing.
        int changed = 0, sizes = 0;
        for (const core::AspectRatio& ratio : core::kAspectRatios) {
            const double shape = (double)ratio.width / ratio.height;
            for (int height = core::kSmallestCrop; height <= 1080; height += 2) {
                const core::Crop box{0, 0, 2 * (int)std::lround(height * shape / 2), height};
                if (box.width < core::kSmallestCrop || box.width > 1920) continue;
                ++sizes;
                if (core::ScaleCrop(box, 1, shape, 1920, 1080).crop != box) ++changed;
            }
        }
        Check(changed == 0, core::Format(L"%d snapped sizes, changed by scaling them back: %d", sizes, changed));

        auto drag = [&](const wchar_t* what, const core::Crop& start, core::CropGrip grip, double dx, double dy,
                        const core::Crop& expected, int ratio) {
            const core::DraggedCrop got = core::DragCrop(start, grip, dx, dy, 28, 1920, 1080);
            Check(got.crop == expected && got.ratio == ratio,
                  core::Format(L"%ls: %ls, shape %d", what, Box(got.crop).c_str(), got.ratio));
        };
        drag(L"corner near 1:1", whole, {1, 1}, -835, 0, {0, 0, 1080, 1080}, 2);
        drag(L"corner between shapes", whole, {1, 1}, -720, 0, {0, 0, 1200, 1080}, -1);
        drag(L"corner near 9:16", whole, {1, 1}, -1300, 0, {0, 0, 608, 1080}, 1);
        drag(L"corner near 21:9", whole, {1, 1}, 0, -250, {0, 0, 1920, 822}, 5);
        drag(L"top left corner, bottom right stays", whole, {-1, -1}, 840, 0, {840, 0, 1080, 1080}, 2);
        drag(L"right edge near 4:3", whole, {1, 0}, -490, 0, {0, 0, 1440, 1080}, 4);
        drag(L"moved near the middle", {0, 0, 1080, 1080}, {0, 0}, 400, 55, {420, 0, 1080, 1080}, -1);
        drag(L"moved past the side", {0, 0, 1080, 1080}, {0, 0}, 5000, -5000, {840, 0, 1080, 1080}, -1);

        // Whatever is dragged how far, the box stays inside, even-numbered and big enough.
        std::mt19937 random(7);
        std::uniform_int_distribution<int> part(-1, 1), pixels(-2500, 2500);
        core::Crop crop = whole;
        int bad = 0;
        for (int i = 0; i < 100000; ++i) {
            const core::CropGrip grip{part(random), part(random)};
            crop = core::DragCrop(crop, grip, pixels(random) / (1 + i % 7), pixels(random) / (1 + i % 5), 28, 1920, 1080).crop;
            const bool good = crop.x >= 0 && crop.y >= 0 && crop.x + crop.width <= 1920 &&
                              crop.y + crop.height <= 1080 && crop.width >= core::kSmallestCrop &&
                              crop.height >= core::kSmallestCrop && !((crop.x | crop.y | crop.width | crop.height) & 1);
            if (!good && !bad++) Log(L"    first bad box: " + Box(crop));
        }
        Check(bad == 0, core::Format(L"100000 random drags, boxes out of bounds: %d", bad));
    }

    // Where a point of the 1920 x 1080 video is on a preview, in the window's pixels.
    LPARAM PointOn(int side, double x, double y) {
        const ui::Rect picture = window_.cards_[side].preview->PictureRect();
        const float scale = window_.Scale();
        return MAKELPARAM(std::lround((picture.x + picture.w * x / 1920) * scale),
                          std::lround((picture.y + picture.h * y / 1080) * scale));
    }

    // Presses on a preview and drags, through the window's own mouse handling.
    void DragOn(int side, double x, double y, double dx, double dy) {
        SendMessageW(window_.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, PointOn(side, x, y));
        SendMessageW(window_.Handle(), WM_MOUSEMOVE, MK_LBUTTON, PointOn(side, x + dx / 2, y + dy / 2));
        SendMessageW(window_.Handle(), WM_MOUSEMOVE, MK_LBUTTON, PointOn(side, x + dx, y + dy));
        SendMessageW(window_.Handle(), WM_LBUTTONUP, 0, PointOn(side, x + dx, y + dy));
    }

    void Choose(int choice) { window_.cropChoices_[choice]->onClick(); }

    bool BothShow(const core::Crop& crop) {
        return window_.cards_[0].preview->crop_ == crop && window_.cards_[1].preview->crop_ == crop;
    }

    // Whether a box is within a screen pixel or two of what was dragged to.
    static bool Near(const core::Crop& a, const core::Crop& b) {
        return std::abs(a.x - b.x) <= 8 && std::abs(a.y - b.y) <= 8 && std::abs(a.width - b.width) <= 8 &&
               std::abs(a.height - b.height) <= 8;
    }

    void CheckCropState(const wchar_t* what, int choice, const core::Crop& expected) {
        Check(window_.cropChoice_ == choice && Near(window_.crop_, expected) && BothShow(window_.crop_),
              core::Format(L"%ls: choice %d (expect %d), box %ls, on both previews %ls", what, window_.cropChoice_, choice,
                           Box(window_.crop_).c_str(), YesNo(BothShow(window_.crop_))));
    }

    // The previews show their whole picture, dimmed outside the box.
    void CheckShaded(const wchar_t* what) {
        Wait(0.4);
        int seen[2], expected[2];
        for (int side = 0; side < 2; ++side) {
            seen[side] = PreviewNumber(side);
            expected[side] = 0;
            const bool level = window_.crop_.y <= 205 && 205 < window_.crop_.y + window_.crop_.height;
            for (int bit = 0; level && bit < 12; ++bit) {
                const int x = 170 + bit * 140;
                if (x >= window_.crop_.x && x < window_.crop_.x + window_.crop_.width)
                    expected[side] |= window_.frames_[side] & 1 << bit;
            }
        }
        Check(seen[0] == expected[0] && seen[1] == expected[1],
              core::Format(L"%ls: bright bits inside the box %d %d (expect %d %d)", what, seen[0], seen[1], expected[0],
                           expected[1]));
    }

    std::wstring SizeShown() { return window_.cropWidth_->Text() + L" " + window_.cropHeight_->Text(); }

    void TypeInto(ui::TextField* field, const wchar_t* text) {
        window_.SetFocus(field);
        field->SelectAll();
        window_.SimulateCharacters(text);
    }

    // Types a size, presses Enter, and checks the box that results.
    void CheckTyped(ui::TextField* field, const wchar_t* text, int choice, const core::Crop& expected) {
        TypeInto(field, text);
        window_.SimulateKey(VK_RETURN);
        const std::wstring shown = core::Format(L"%d %d", expected.width, expected.height);
        Check(window_.crop_ == expected && window_.cropChoice_ == choice && BothShow(expected) && SizeShown() == shown,
              core::Format(L"typed \"%ls\" as the %ls: %ls, choice %d (expect %d), shows %ls", text,
                           field == window_.cropWidth_ ? L"width" : L"height", Box(window_.crop_).c_str(),
                           window_.cropChoice_, choice, SizeShown().c_str()));
    }

    void TypedSizes() {
        const int free = MainWindow::kCropFree, tall = MainWindow::kCropFirstRatio + 1;
        const int wide = MainWindow::kCropFirstRatio;
        Choose(tall);
        ui::TextField *width = window_.cropWidth_, *height = window_.cropHeight_;
        CheckTyped(width, L"1280", free, {320, 0, 1280, 1080});
        CheckTyped(height, L"720", wide, {320, 180, 1280, 720});            // that is 16:9
        CheckTyped(width, L"607", free, {656, 180, 608, 720});              // made even
        CheckTyped(width, L"5000", free, {0, 180, 1920, 720});              // no wider than the video
        CheckTyped(height, L"3", free, {0, 460, 1920, 160});                // no lower than the smallest
        CheckTyped(height, L"1080", wide, {0, 0, 1920, 1080});
        Check(window_.ActiveCrop().Empty(), L"the video's own size crops nothing");
        CheckTyped(width, L"abc", wide, {0, 0, 1920, 1080});
        CheckTyped(width, L"", wide, {0, 0, 1920, 1080});

        TypeInto(width, L"1000");
        Check(window_.crop_.width == 1920, L"nothing changes while typing");
        window_.SetFocus(height);
        Check(window_.crop_ == core::Crop{460, 0, 1000, 1080}, L"leaving the box applies it: " + Box(window_.crop_));
        TypeInto(height, L"500");
        window_.ApplyTypedFields();                 // as Create copy and Play preview do
        const std::optional<core::EncodeJob> job = window_.CurrentJob();
        Check(job && job->crop == core::Crop{460, 290, 1000, 500},
              L"typed but not entered, it still goes into the copy: " + (job ? Box(job->crop) : L"no job"));
        TypeInto(width, L"700");
        Choose(MainWindow::kCropOff);
        Check(window_.ActiveCrop().Empty() && !width->Visible() && window_.FocusedWidget() != width,
              L"Off drops what was being typed");
        Choose(tall);
        Check(window_.crop_ == core::Crop{656, 0, 608, 1080} && SizeShown() == L"608 1080", L"and 9:16 is as before");
        TypeInto(width, L"1280");
        Wait(0.4);
        Shot(window_, L"shot_crop_typing.png");
        window_.SimulateKey(VK_RETURN);
        window_.SetFocus(nullptr);
    }

    // Turns the wheel with the pointer on a point of a preview.
    void WheelOn(int side, double x, double y, int delta) {
        const LPARAM client = PointOn(side, x, y);
        POINT point{(short)LOWORD(client), (short)HIWORD(client)};
        ClientToScreen(window_.Handle(), &point);
        SendMessageW(window_.Handle(), WM_MOUSEWHEEL, MAKEWPARAM(0, delta), MAKELPARAM(point.x, point.y));
    }

    void WheelScaling() {
        const int off = MainWindow::kCropOff, free = MainWindow::kCropFree, tall = MainWindow::kCropFirstRatio + 1;
        const core::Crop full{656, 0, 608, 1080};
        Choose(tall);
        WheelOn(0, 960, 540, 120);
        Check(window_.crop_ == full, L"wheel up on the largest 9:16 changes nothing: " + Box(window_.crop_));
        WheelOn(0, 960, 540, -120);
        const core::Crop smaller = window_.crop_;
        const double middle = smaller.x + smaller.width / 2.0, level = smaller.y + smaller.height / 2.0;
        Check(window_.cropChoice_ == tall && smaller.width < 590 && smaller.width > 560 &&
                  std::fabs(smaller.width / (double)smaller.height - 9.0 / 16) < 0.003 && std::fabs(middle - 960) <= 2 &&
                  std::fabs(level - 540) <= 2 && BothShow(smaller),
              L"one notch down on START: " + Box(smaller) + L", still 9:16, same middle");
        WheelOn(1, 960, 540, 120);
        Check(window_.crop_ == full, L"one notch up on END brings it back exactly: " + Box(window_.crop_));
        WheelOn(0, 960, 540, -60);
        WheelOn(0, 960, 540, -60);
        Check(window_.crop_ == smaller, L"two half notches make one: " + Box(window_.crop_));
        for (int i = 0; i < 60; ++i) WheelOn(1, 960, 540, -120);
        const core::Crop least = window_.crop_;
        Check(least.width == core::kSmallestCrop && least.height == 284 && window_.cropChoice_ == tall,
              L"all the way down: " + Box(least));
        WheelOn(1, 960, 540, 120);
        Check(window_.crop_.width > least.width, L"and the first notch up grows it again: " + Box(window_.crop_));
        const core::Crop before = window_.crop_;
        WheelOn(0, 100, 540, 120);
        Check(window_.crop_ == before, L"the wheel outside the box leaves it alone");
        Choose(tall);                       // back to a box that has the squares in it
        WheelOn(0, 960, 540, -240);
        CheckShaded(L"after the wheel");

        TypeInto(window_.cropWidth_, L"400");
        window_.SimulateKey(VK_RETURN);
        TypeInto(window_.cropHeight_, L"300");
        window_.SimulateKey(VK_RETURN);
        window_.SetFocus(nullptr);
        DragOn(0, 960, 540, -3000, -3000);
        Check(window_.crop_ == core::Crop{0, 0, 400, 300}, L"a 400 x 300 box in the corner: " + Box(window_.crop_));
        for (int i = 0; i < 12; ++i) WheelOn(0, 100, 100, 120);
        const core::Crop grown = window_.crop_;
        Check(grown.x == 0 && grown.y == 0 && grown.width > 650 &&
                  std::fabs(grown.width / (double)grown.height - 4.0 / 3) < 0.006,
              L"grows from the corner, inside the picture, in shape: " + Box(grown));
        for (int i = 0; i < 12; ++i) WheelOn(0, 100, 100, -120);
        Check(window_.crop_ == core::Crop{0, 0, 400, 300}, L"and back: " + Box(window_.crop_));

        // A box a pixel or two off its shape, as a side edge can leave it, comes back exactly too.
        Choose(tall);
        TypeInto(window_.cropWidth_, L"580");
        window_.SimulateKey(VK_RETURN);
        TypeInto(window_.cropHeight_, L"1030");
        window_.SimulateKey(VK_RETURN);
        window_.SetFocus(nullptr);
        const core::Crop uneven = window_.crop_;
        WheelOn(0, 960, 540, -120);
        WheelOn(0, 960, 540, 120);
        Check(window_.cropChoice_ == tall && uneven == core::Crop{670, 24, 580, 1030} && window_.crop_ == uneven,
              L"580 x 1030 as 9:16, a notch down and up: " + Box(window_.crop_));

        Choose(off);
        Choose(free);
        WheelOn(0, 960, 540, -120);
        Check(window_.cropChoice_ == free && window_.crop_.width < 1920 && window_.crop_.height < 1080 &&
                  !window_.ActiveCrop().Empty(),
              L"Free around everything shrinks: " + Box(window_.crop_));
        Choose(tall);
    }

    void Cropping() {
        Log(L"--- crop");
        CropShapes();
        const int off = MainWindow::kCropOff, free = MainWindow::kCropFree, first = MainWindow::kCropFirstRatio;
        const int tall = first + 1, square = first + 2;
        Check(window_.cropChoice_ == off && window_.ActiveCrop().Empty() && !window_.cropWidth_->Visible(),
              L"off to begin with");
        window_.SetFrame(0, 255);
        window_.SetFrame(1, 346);

        Choose(tall);
        CheckCropState(L"9:16 chosen", tall, {656, 0, 608, 1080});
        Check(window_.cropWidth_->Visible() && SizeShown() == L"608 1080", L"size shown: " + SizeShown());
        CheckShaded(L"9:16");
        Shot(window_, L"shot_crop_tall.png");

        PreviewView* preview = window_.cards_[0].preview;
        auto cursorAt = [&](double x, double y) {
            const ui::Rect picture = preview->PictureRect();
            return preview->CursorAt((float)(picture.x + picture.w * x / 1920), (float)(picture.y + picture.h * y / 1080));
        };
        Check(cursorAt(1258, 1072) == ui::Cursor::SizeFalling && cursorAt(1258, 8) == ui::Cursor::SizeRising &&
                  cursorAt(660, 540) == ui::Cursor::SizeAcross && cursorAt(960, 4) == ui::Cursor::SizeDown &&
                  cursorAt(960, 540) == ui::Cursor::Move && cursorAt(100, 540) == ui::Cursor::Hand,
              L"cursors over corners, edges, inside and outside the box");

        DragOn(1, 960, 540, -500, 0);
        CheckCropState(L"moved on END", tall, {156, 0, 608, 1080});
        Check(window_.active_ == 1, L"dragging on END makes it the end the arrows move");
        CheckShaded(L"moved");
        DragOn(0, 460, 540, 510, 0);
        Check(window_.crop_ == core::Crop{656, 0, 608, 1080}, L"moved near the middle it snaps there: " + Box(window_.crop_));

        Choose(free);
        CheckCropState(L"Free keeps the box", free, {656, 0, 608, 1080});
        Choose(off);
        Check(window_.ActiveCrop().Empty() && window_.cards_[0].preview->crop_.Empty() &&
                  !window_.cropWidth_->Visible() && !window_.cropHeight_->Visible(),
              L"Off removes it");
        Choose(free);
        CheckCropState(L"Free from Off starts around everything", free, {0, 0, 1920, 1080});
        Check(window_.ActiveCrop().Empty(), L"which crops nothing");

        DragOn(0, 1912, 1072, -835, 0);
        CheckCropState(L"corner dragged on START snaps to 1:1", square, {0, 0, 1080, 1080});
        DragOn(1, 8, 8, 108, 108);
        CheckCropState(L"corner dragged on END keeps 1:1", square, {108, 108, 972, 972});
        DragOn(0, 1072, 600, 200, 0);
        CheckCropState(L"right edge dragged: no shape", free, {108, 108, 1172, 972});
        const core::Crop before = window_.crop_;
        DragOn(0, 1700, 540, -300, 100);
        Check(window_.crop_ == before, L"dragging outside the box leaves it alone");
        Wait(0.4);
        Shot(window_, L"shot_crop_free.png");

        const D2D1_SIZE_F size{window_.Width(), window_.Height()};
        Choose(tall);
        window_.Resize(600, 400);
        Check(window_.cropHeight_->Bounds().Right() <= window_.Width() &&
                  window_.cropWidth_->Bounds().x > window_.cropChoices_.back()->Bounds().Right() &&
                  window_.cropTitle_->Bounds().y > window_.cards_[0].steps[0]->Bounds().Bottom() &&
                  window_.trimTitle_->Bounds().y > window_.cropChoices_[0]->Bounds().Bottom(),
              core::Format(L"the row fits the smallest window, %.0f x %.0f", window_.Width(), window_.Height()));
        CheckShaded(L"smallest");
        Shot(window_, L"shot_crop_smallest.png");
        window_.Resize(size.width, size.height);
        Wait(0.5);

        TypedSizes();
        WheelScaling();

        // The copy and the player both get the box.
        window_.SetFrame(0, 30);
        window_.SetFrame(1, 329);
        window_.sizeField_->SetText(L"8");
        const std::wstring output = core::Join(folder_, L"selftest-cropped.mp4");
        window_.StartEncoding(*window_.CurrentJob(), output);
        Check(!window_.cropChoices_[0]->Enabled(), L"the row is locked while encoding");
        Until([&] { return !window_.encoding_; }, 300);
        const core::VideoPtr copy = core::Video::Open(output);
        Check(core::FileSize(output) <= 8'000'000 && copy->Count() == 300 && copy->width == 608 && copy->height == 1080,
              core::Format(L"cropped copy: %lld bytes, %d frames, %dx%d (expect 300, 608x1080)", core::FileSize(output),
                           copy->Count(), copy->width, copy->height));

        window_.playButton_->onClick();
        if (!window_.player_) {
            Check(false, L"the player did not open");
            return;
        }
        PlayerWindow& player = Preview();
        const bool playing = Until([&] { return player.CurrentMode() == Mode::Playing; }, 120);
        const core::VideoPtr rendered = window_.files_.clip;
        Check(playing && rendered && rendered->width == 608 && rendered->height == 1080,
              core::Format(L"player renders %dx%d", rendered ? rendered->width : 0, rendered ? rendered->height : 0));
        Wait(0.5);
        player.Toggle();
        player.Seek(255 - 30, false);
        UntilStill(255 - 30);
        Wait(0.2);
        const int seen = NumberOnScreen(PlayerPicture(), window_.crop_);
        Check(seen == (255 & 0xf0), core::Format(L"player shows the cropped source frame 255: %d (expect %d)", seen, 255 & 0xf0));
        Shot(player, L"shot_crop_player.png");
        Choose(square);
        Wait(0.4);
        Check(player.note_->Text().starts_with(L"settings changed"), L"after changing the crop: " + player.note_->Text());
        player.Close();
        Until([&] { return !window_.player_; }, 5);

        window_.Load(video_);
        Until([&] { return !window_.loading_; });
        Check(window_.cropChoice_ == off && window_.ActiveCrop().Empty() && BothShow({}), L"opening a video turns it off");
        window_.SetFrame(0, 30);
        window_.SetFrame(1, 329);
        Wait(0.5);
    }

    // ---- player

    PlayerWindow& Preview() { return *window_.player_; }

    // The player's picture, on screen.
    RECT PlayerPicture() {
        PlayerWindow& player = Preview();
        const core::Video& clip = *window_.files_.clip;
        const PlayerWindow::Area area = player.WantedArea();
        const RECT fit = media::FitInside(clip.width, clip.height, clip.rotation, area.width, area.height, area.enlarge);
        RECT whole = OnScreen(player, player.SurfaceBounds());
        return {whole.left + fit.left, whole.top + fit.top, whole.left + fit.right, whole.top + fit.bottom};
    }

    // Whether the screen shows the frame `offset` of the copy (which starts at the source's
    // frame frames_[0]).
    void CheckPlayerShows(int offset, const wchar_t* what) {
        Wait(0.15);
        const int seen = NumberOnScreen(PlayerPicture()), expected = window_.frames_[0] + offset;
        Check(seen == expected, core::Format(L"%ls: screen shows source frame %d (expect %d)", what, seen, expected));
    }

    bool UntilStill(int offset) {
        return Until([&] {
            return Preview().CurrentMode() == Mode::Stopped && Preview().engine_->Frame() == offset;
        }, 10);
    }

    // Milliseconds to put another frame of the copy on screen.
    double TimeSeek(int offset) {
        const Clock::time_point start = Clock::now();
        Preview().Seek(offset, false);
        return UntilStill(offset) ? Since(start) : -1;
    }

    void MeasurePlayback(const wchar_t* name) {
        PlayerWindow& player = Preview();
        player.Restart();
        Until([&] { return player.CurrentMode() == Mode::Playing; }, 10);
        Wait(0.3);
        const int drawn = player.engine_->Drawn(), dropped = player.engine_->Dropped();
        const Clock::time_point start = Clock::now();
        Wait(2.5);
        const double seconds = Since(start) / 1000;
        const int frame = std::max(0, player.engine_->Frame());
        const double drift = window_.files_.clip->times[frame] - player.engine_->SoundPosition();
        const PlayerWindow::Area area = player.WantedArea();
        Log(core::Format(L"%ls (%dx%d): %.1f frames/s, %d dropped, picture minus sound %+.0f ms", name, area.width,
                         area.height, (player.engine_->Drawn() - drawn) / seconds, player.engine_->Dropped() - dropped,
                         drift * 1000));
        const std::wstring problem = player.engine_->SoundProblem();
        if (!problem.empty()) Log(L"  sound problem: " + problem);
    }

    void Player() {
        Log(L"--- preview player");
        Clock::time_point start = Clock::now();
        window_.playButton_->onClick();
        if (!window_.player_) {
            Check(false, L"the player did not open");
            return;
        }
        PlayerWindow& player = Preview();
        Wait(0.15);
        Shot(player, L"shot_rendering.png");
        Check(Until([&] { return player.CurrentMode() == Mode::Playing; }, 120),
              core::Format(L"rendered and playing after %.0f ms", Since(start)));
        const core::VideoPtr clip = window_.files_.clip;
        Log(core::Format(L"copy: %.2f MB, %d frames, note \"%ls\"", window_.files_.size / (double)core::kMB,
                         clip->Count(), player.note_->Text().c_str()));
        Wait(1.0);
        MeasurePlayback(L"windowed");
        Shot(player, L"shot_player.png");

        player.Toggle();
        Wait(0.2);
        const int paused = player.offset_;
        Wait(0.5);
        Check(player.CurrentMode() == Mode::Stopped && player.offset_ == paused,
              core::Format(L"pause holds the position (%d)", paused));
        CheckPlayerShows(player.engine_->Frame(), L"paused");
        player.StepFrames(1);
        Check(UntilStill(paused + 1), core::Format(L"step forward: %d -> %d", paused, player.offset_));
        CheckPlayerShows(paused + 1, L"after the step");

        std::vector<double> times;
        for (int i = 0; i < 20; ++i) times.push_back(TimeSeek(player.offset_ - 1));
        Log(L"20 steps back: " + Summary(times));
        CheckPlayerShows(player.offset_, L"after stepping back");
        times.clear();
        for (int i = 0; i < 20; ++i) times.push_back(TimeSeek(player.offset_ + 1));
        Log(L"20 steps forward: " + Summary(times));
        times.clear();
        std::mt19937 random(3);
        std::wstring each;
        int wrong = 0;
        for (int i = 0; i < 20; ++i) {
            const int target = (int)(random() % clip->Count());
            const int from = player.offset_;
            times.push_back(TimeSeek(target));
            each += core::Format(L"%.0f/%d>%d ", times.back(), from, target);
            if (i % 4 == 0) {
                Wait(0.1);
                const int seen = NumberOnScreen(PlayerPicture());
                if (seen != window_.frames_[0] + target) {
                    ++wrong;
                    Log(core::Format(L"    wanted %d, screen shows %d", window_.frames_[0] + target, seen));
                }
            }
        }
        Log(core::Format(L"20 random seeks (%zu keyframes): ", clip->keyFrames.size()) + Summary(times));
        Log(L"  ms/from>to: " + each);
        Check(wrong == 0, core::Format(L"seeks showing the wrong frame: %d", wrong));

        // Dragging along the seek bar: the picture follows.
        const int before = player.engine_->Drawn();
        start = Clock::now();
        for (int i = 0; i <= 60; ++i) {
            player.Scrub(0.1 + 0.8 * i / 60, false);
            Wait(0.016);
        }
        Log(core::Format(L"dragged the seek bar for %.0f ms: %d pictures shown", Since(start),
                         player.engine_->Drawn() - before));
        player.Scrub(0.5, true);
        const int half = (int)std::lround(0.5 * (clip->Count() - 1));
        Check(UntilStill(half), core::Format(L"seek bar released at 50%%: %d of %d", player.offset_, clip->Count()));
        CheckPlayerShows(half, L"after the drag");

        player.Jump(-10);
        Check(UntilStill(0), core::Format(L"Left jumps back 10 s: %d (expect 0, the copy is shorter)", player.offset_));
        player.Jump(1.0);
        const int second = (int)std::lround(clip->fps);
        Check(UntilStill(second), core::Format(L"jump +1 s: %d (expect %d)", player.offset_, second));

        player.ToggleFullscreen();
        Wait(0.8);
        MeasurePlayback(L"fullscreen");
        POINT pointer, pointerAfter;
        GetCursorPos(&pointer);
        player.Restart();
        Wait(3.4);
        GetCursorPos(&pointerAfter);
        if (pointer.x != pointerAfter.x || pointer.y != pointerAfter.y)
            Log(L"  not checked: the mouse moved, which keeps the fullscreen controls up");
        else
            Check(!player.controlsShown_, L"controls hidden in fullscreen while playing");
        Shot(player, L"shot_fullscreen.png");
        player.SimulateKey(VK_SPACE);
        Wait(0.3);
        Check(player.controlsShown_ && player.CurrentMode() == Mode::Stopped, L"Space pauses and brings them back");
        CheckPlayerShows(player.engine_->Frame(), L"paused in fullscreen");
        Shot(player, L"shot_fullscreen_paused.png");
        player.SimulateKey(VK_ESCAPE);
        Wait(0.8);
        Check(!player.fullscreen_, core::Format(L"Esc leaves fullscreen: %.0f x %.0f", player.Width(), player.Height()));
        CheckPlayerShows(player.offset_, L"back in the window");

        // Playing to the end stops there; PLAY then starts again.
        player.Seek(clip->Count() - 30, true);
        Check(Until([&] { return player.CurrentMode() == Mode::Stopped && player.offset_ == 0; }, 10),
              L"stops at the end");

        const std::wstring path = clip->path;
        const double level = window_.files_.sound ? Loudness(*window_.files_.sound) : 0;
        start = Clock::now();
        player.volume_->SetPercent(50);
        player.VolumeChanged(0.5);
        Until([&] { return window_.files_.soundKey == window_.audio_.Key() && player.CurrentMode() != Mode::Rendering; }, 60);
        Wait(0.5);
        Check(window_.files_.clip->path == path && window_.masterSlider_->Percent() == 50,
              core::Format(L"volume 50%%: %+.1f dB after %.0f ms, picture kept, main slider %d%%",
                           window_.files_.sound ? Loudness(*window_.files_.sound) - level : 0.0, Since(start),
                           window_.masterSlider_->Percent()));
        Check(player.CurrentMode() == Mode::Stopped, L"still paused after the volume change");

        auto wheel = [&](int delta) {
            SendMessageW(player.Handle(), WM_MOUSEWHEEL, MAKEWPARAM(0, delta), 0);
            return window_.masterSlider_->Percent();
        };
        const int up = wheel(120), upAgain = wheel(120), down = wheel(-120), downAgain = wheel(-120);
        Check(up == 55 && upAgain == 60 && down == 55 && downAgain == 50,
              core::Format(L"wheel: %d %d %d %d (expect 55 60 55 50)", up, upAgain, down, downAgain));
        const int half1 = wheel(60), half2 = wheel(60);
        Check(half1 == 50 && half2 == 55, core::Format(L"two half notches: %d %d (expect 50 55)", half1, half2));
        wheel(-120);
        Wait(0.6);
        Until([&] { return window_.files_.soundKey == window_.audio_.Key() && player.CurrentMode() != Mode::Rendering; }, 60);

        window_.SetFrame(0, 60);
        Wait(0.4);
        Check(player.note_->Text().starts_with(L"settings changed"), L"after moving the start: " + player.note_->Text());
        player.SimulateKey(VK_SPACE);
        Check(Until([&] { return player.CurrentMode() == Mode::Playing; }, 120) && window_.files_.clip->path != path,
              core::Format(L"rendered again: %d frames", window_.files_.clip->Count()));
        Wait(0.5);
        player.Toggle();
        CheckPlayerShows(player.engine_->Frame(), L"new copy");

        previewFolder_ = window_.files_.Folder();
        player.Close();
        Until([&] { return !window_.player_; }, 5);
        window_.playButton_->onClick();
        if (!window_.player_) {
            Check(false, L"the player did not open again");
            return;
        }
        const Mode mode = Preview().CurrentMode();
        Check(mode == Mode::Buffering || mode == Mode::Playing, L"reopening reuses the render");
        Until([&] { return Preview().CurrentMode() == Mode::Playing; }, 10);
        Wait(0.5);
        Preview().Toggle();
        CheckPlayerShows(Preview().engine_->Frame(), L"reopened");
        Preview().Close();
        Until([&] { return !window_.player_; }, 5);
    }

    void Closing() {
        Log(L"--- closing");
        const std::wstring folder = previewFolder_;
        window_.Destroy();
        Check(!folder.empty() && GetFileAttributesW(folder.c_str()) == INVALID_FILE_ATTRIBUTES,
              L"temporary preview folder removed");
        Log(core::Format(L"checks failed: %d", failures_));
    }

    std::wstring video_, report_, folder_, previewFolder_;
    std::string text_;
    int failures_ = 0;
    MainWindow window_;
};

int RunSelfTest(const std::wstring& video, const std::wstring& report, bool onlyScreenAllowed) {
    static RECT other{};
    EnumDisplayMonitors(nullptr, nullptr, FindOtherMonitor, reinterpret_cast<LPARAM>(&other));
    if (other.right != other.left) {
        ui::TestPlacement().workArea = [](const RECT&) { return other; };
    } else if (!onlyScreenAllowed) {
        // Without a second monitor the test would cover the main one: refuse.
        std::ofstream(report, std::ios::binary) << "no second monitor: not running\r\n";
        return 2;
    }
    ui::TestPlacement().neverActivate = true;
    ui::TestPlacement().topmost = true;
    core::update::LatestAddress().clear();          // never ask GitHub, or show its offer
    // The test's size limits and right-click entries stay out of the user's own.
    core::Settings::FilePath() = core::TempFolder() + L"clipfitter-selftest-settings.json";
    DeleteFileW(core::Settings::FilePath().c_str());
    core::shell_menu::ClassesKey() = L"Software\\ClipFitter-selftest";
    RegDeleteTreeW(HKEY_CURRENT_USER, core::shell_menu::ClassesKey().c_str());

    // Never leave windows behind if something hangs.
    std::thread([] {
        Sleep(8 * 60 * 1000);
        TerminateProcess(GetCurrentProcess(), 3);
    }).detach();

    timeBeginPeriod(1);                 // so that waits are precise
    const int code = SelfTest(video, report).Run();
    timeEndPeriod(1);
    DeleteFileW(core::Settings::FilePath().c_str());
    return code;
}

}  // namespace app
