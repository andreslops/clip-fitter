#include "media/gpu.h"

#include <d3d10.h>

#include <algorithm>
#include <thread>

extern "C" {
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
}

namespace media {
namespace {

void LockDevice(void* mutex) { static_cast<std::recursive_mutex*>(mutex)->lock(); }
void UnlockDevice(void* mutex) { static_cast<std::recursive_mutex*>(mutex)->unlock(); }

void Create(Gpu& gpu) {
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    HRESULT result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, ARRAYSIZE(levels),
                                       D3D11_SDK_VERSION, &gpu.device, nullptr, &gpu.context);
    gpu.hardware = SUCCEEDED(result);
    if (!gpu.hardware) {
        D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                          ARRAYSIZE(levels), D3D11_SDK_VERSION, &gpu.device, nullptr, &gpu.context);
    }
    if (!gpu.device) return;

    ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(gpu.device.As(&multithread))) multithread->SetMultithreadProtected(TRUE);
    ComPtr<IDXGIDevice> dxgi;
    gpu.device.As(&dxgi);
    dxgi->GetAdapter(&gpu.adapter);
    gpu.adapter->GetParent(IID_PPV_ARGS(&gpu.factory));

    if (!gpu.hardware) return;
    gpu.device.As(&gpu.videoDevice);
    gpu.context.As(&gpu.videoContext);
    gpu.context.As(&gpu.videoContext1);

    AVBufferRef* reference = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (!reference) return;
    auto* context = reinterpret_cast<AVHWDeviceContext*>(reference->data);
    auto* d3d = static_cast<AVD3D11VADeviceContext*>(context->hwctx);
    d3d->device = gpu.device.Get();
    d3d->device->AddRef();          // libavutil releases it
    d3d->lock = LockDevice;
    d3d->unlock = UnlockDevice;
    d3d->lock_ctx = &gpu.mutex;
    if (av_hwdevice_ctx_init(reference) < 0) {
        av_buffer_unref(&reference);
        return;
    }
    gpu.decoding = reference;
}

}  // namespace

Gpu& GetGpu() {
    static Gpu* gpu = new Gpu;      // never destroyed: worker threads may outlive main
    static std::once_flag once;
    std::call_once(once, [] { Create(*gpu); });
    return *gpu;
}

void WarmGpu() {
    std::thread([] { GetGpu(); }).detach();
}

Pace::~Pace() {
    if (reached_) CloseHandle(reached_);
}

void Pace::FrameSubmitted(int ahead) {
    Gpu& gpu = GetGpu();
    if (usable_ && !fence_) {
        ComPtr<ID3D11Device5> device;
        reached_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        usable_ = reached_ && SUCCEEDED(gpu.device.As(&device)) &&
                  SUCCEEDED(device->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)));
    }
    if (!usable_) return;
    {
        GpuLock lock(gpu.mutex);
        ComPtr<ID3D11DeviceContext4> context;
        if (FAILED(gpu.context.As(&context)) || FAILED(context->Signal(fence_.Get(), ++submitted_))) return;
        context->Flush();
    }
    if (submitted_ <= (UINT64)ahead) return;
    const UINT64 needed = submitted_ - ahead;
    if (fence_->GetCompletedValue() >= needed) return;
    if (SUCCEEDED(fence_->SetEventOnCompletion(needed, reached_))) WaitForSingleObject(reached_, 100);
}

ComPtr<IDXGISwapChain1> CreateVideoSwapChain(int width, int height) {
    Gpu& gpu = GetGpu();
    DXGI_SWAP_CHAIN_DESC1 description{};
    description.Width = std::max(1, width);
    description.Height = std::max(1, height);
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 4;    // with fewer, showing pictures in quick succession blocks for refreshes
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    ComPtr<IDXGISwapChain1> chain;
    GpuLock lock(gpu.mutex);
    if (gpu.factory) gpu.factory->CreateSwapChainForComposition(gpu.device.Get(), &description, nullptr, &chain);
    return chain;
}

ComPtr<ID3D11Texture2D> CreatePictureTexture(int width, int height) {
    D3D11_TEXTURE2D_DESC description{};
    description.Width = std::max(1, width);
    description.Height = std::max(1, height);
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_DEFAULT;
    description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> texture;
    GetGpu().device->CreateTexture2D(&description, nullptr, &texture);
    return texture;
}

}  // namespace media
