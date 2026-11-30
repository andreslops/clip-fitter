#pragma once
#include <windows.h>

#include <d3d11_4.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#include <mutex>

struct AVBufferRef;

// The graphics card's device, which decodes and scales video. Starting it takes about a fifth
// of a second, so that happens in the background once the window is on screen.
namespace media {

using Microsoft::WRL::ComPtr;

struct Gpu {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VideoDevice> videoDevice;          // null without video support
    ComPtr<ID3D11VideoContext> videoContext;
    ComPtr<ID3D11VideoContext1> videoContext1;      // may be null
    ComPtr<IDXGIFactory2> factory;
    ComPtr<IDXGIAdapter> adapter;
    bool hardware = false;                          // false: no usable graphics card (WARP)
    AVBufferRef* decoding = nullptr;                // for libavcodec's D3D11VA decoding

    // Everything that uses the device takes this; libavcodec takes it too.
    std::recursive_mutex mutex;
};

// Creates the device on first use (from any thread).
Gpu& GetGpu();
// Starts creating it on a background thread.
void WarmGpu();

using GpuLock = std::lock_guard<std::recursive_mutex>;

// Keeps a decoding thread in step with the graphics card. A decode call returns long before the
// card has done the work, so a thread left to itself queues up frames far ahead, and anything
// else sent to the card, such as a picture to be shown, waits behind all of them.
class Pace {
public:
    // How far a thread may run ahead: more while someone waits for what it is decoding, so that
    // the card is never idle; less while it works in the background, so that others get in.
    static constexpr int kWaitedFor = 8, kBackground = 2;

    Pace() = default;
    ~Pace();
    Pace(const Pace&) = delete;
    Pace& operator=(const Pace&) = delete;

    // Call after each frame's work: waits while more than `ahead` frames are unfinished.
    void FrameSubmitted(int ahead);

private:
    ComPtr<ID3D11Fence> fence_;
    HANDLE reached_ = nullptr;
    UINT64 submitted_ = 0;
    bool usable_ = true;
};

// A swap chain for a video layer of a window (opaque, no vsync wait).
ComPtr<IDXGISwapChain1> CreateVideoSwapChain(int width, int height);
// A BGRA texture the video processor can draw into.
ComPtr<ID3D11Texture2D> CreatePictureTexture(int width, int height);

}  // namespace media
