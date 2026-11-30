#include "media/converter.h"

#include <algorithm>
#include <cmath>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

namespace media {
namespace {

bool Is601(const AVFrame* frame) {
    // Untagged video is treated as BT.601, as FFmpeg does.
    return frame->colorspace != AVCOL_SPC_BT709 && frame->colorspace != AVCOL_SPC_BT2020_NCL &&
           frame->colorspace != AVCOL_SPC_BT2020_CL;
}

bool Is2020(const AVFrame* frame) {
    return frame->colorspace == AVCOL_SPC_BT2020_NCL || frame->colorspace == AVCOL_SPC_BT2020_CL;
}

void Clear(ID3D11Texture2D* target) {
    Gpu& gpu = GetGpu();
    ComPtr<ID3D11RenderTargetView> view;
    if (FAILED(gpu.device->CreateRenderTargetView(target, nullptr, &view))) return;
    const float black[4] = {0, 0, 0, 1};
    gpu.context->ClearRenderTargetView(view.Get(), black);
}

}  // namespace

RECT FitInside(int videoWidth, int videoHeight, int rotation, int width, int height, bool enlarge) {
    if (rotation == 90 || rotation == 270) std::swap(videoWidth, videoHeight);
    double zoom = std::min(width / (double)videoWidth, height / (double)videoHeight);
    if (!enlarge) zoom = std::min(zoom, 1.0);
    int w = std::clamp((int)std::lround(videoWidth * zoom), 1, std::max(1, width));
    int h = std::clamp((int)std::lround(videoHeight * zoom), 1, std::max(1, height));
    int left = (width - w) / 2, top = (height - h) / 2;
    return {left, top, left + w, top + h};
}

Converter::~Converter() { sws_freeContext(scaler_); }

bool Converter::Draw(const AVFrame* frame, int rotation, ID3D11Texture2D* target, const RECT& place) {
    if (!target || !frame || place.right <= place.left || place.bottom <= place.top) return false;
    return frame->format == AV_PIX_FMT_D3D11 ? DrawOnCard(frame, rotation, target, place)
                                             : DrawInMemory(frame, rotation, target, place);
}

bool Converter::DrawOnCard(const AVFrame* frame, int rotation, ID3D11Texture2D* target, const RECT& place) {
    Gpu& gpu = GetGpu();
    if (!gpu.videoDevice || !gpu.videoContext) return false;
    auto* source = reinterpret_cast<ID3D11Texture2D*>(frame->data[0]);
    const UINT slice = (UINT)(intptr_t)frame->data[1];
    D3D11_TEXTURE2D_DESC input{}, output{};
    source->GetDesc(&input);
    target->GetDesc(&output);

    if (!processor_ || input.Width != inputWidth_ || input.Height != inputHeight_ || output.Width != outputWidth_ ||
        output.Height != outputHeight_) {
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
        content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        content.InputWidth = input.Width;
        content.InputHeight = input.Height;
        content.OutputWidth = output.Width;
        content.OutputHeight = output.Height;
        content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        enumerator_.Reset();
        processor_.Reset();
        if (FAILED(gpu.videoDevice->CreateVideoProcessorEnumerator(&content, &enumerator_)) ||
            FAILED(gpu.videoDevice->CreateVideoProcessor(enumerator_.Get(), 0, &processor_)))
            return false;
        inputWidth_ = input.Width;
        inputHeight_ = input.Height;
        outputWidth_ = output.Width;
        outputHeight_ = output.Height;
        gpu.videoContext->VideoProcessorSetStreamAutoProcessingMode(processor_.Get(), 0, FALSE);
        gpu.videoContext->VideoProcessorSetStreamFrameFormat(processor_.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
    }

    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputDescription{};
    inputDescription.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    inputDescription.Texture2D.ArraySlice = slice;
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputDescription{};
    outputDescription.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11VideoProcessorInputView> inputView;
    ComPtr<ID3D11VideoProcessorOutputView> outputView;
    if (FAILED(gpu.videoDevice->CreateVideoProcessorInputView(source, enumerator_.Get(), &inputDescription, &inputView)) ||
        FAILED(gpu.videoDevice->CreateVideoProcessorOutputView(target, enumerator_.Get(), &outputDescription, &outputView)))
        return false;

    ID3D11VideoContext* video = gpu.videoContext.Get();
    const RECT picture{0, 0, frame->width, frame->height};
    const RECT whole{0, 0, (LONG)output.Width, (LONG)output.Height};
    video->VideoProcessorSetStreamSourceRect(processor_.Get(), 0, TRUE, &picture);
    video->VideoProcessorSetStreamDestRect(processor_.Get(), 0, TRUE, &place);
    video->VideoProcessorSetOutputTargetRect(processor_.Get(), TRUE, &whole);
    const D3D11_VIDEO_COLOR black{};
    D3D11_VIDEO_COLOR background{};
    background.RGBA = {0, 0, 0, 1};
    video->VideoProcessorSetOutputBackgroundColor(processor_.Get(), FALSE, &background);
    video->VideoProcessorSetStreamRotation(processor_.Get(), 0, rotation != 0,
                                           (D3D11_VIDEO_PROCESSOR_ROTATION)(rotation / 90));

    const bool full = frame->color_range == AVCOL_RANGE_JPEG;
    if (gpu.videoContext1) {
        DXGI_COLOR_SPACE_TYPE space;
        if (Is2020(frame))
            space = full ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P2020 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P2020;
        else if (Is601(frame))
            space = full ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601;
        else
            space = full ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709;
        gpu.videoContext1->VideoProcessorSetStreamColorSpace1(processor_.Get(), 0, space);
        gpu.videoContext1->VideoProcessorSetOutputColorSpace1(processor_.Get(), DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    } else {
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE from{}, to{};
        from.YCbCr_Matrix = Is601(frame) ? 0 : 1;
        from.Nominal_Range = full ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255 : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        to.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
        video->VideoProcessorSetStreamColorSpace(processor_.Get(), 0, &from);
        video->VideoProcessorSetOutputColorSpace(processor_.Get(), &to);
    }

    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.pInputSurface = inputView.Get();
    return SUCCEEDED(video->VideoProcessorBlt(processor_.Get(), outputView.Get(), 0, 1, &stream));
}

bool Converter::DrawInMemory(const AVFrame* frame, int rotation, ID3D11Texture2D* target, const RECT& place) {
    const bool sideways = rotation == 90 || rotation == 270;
    const int placeWidth = place.right - place.left, placeHeight = place.bottom - place.top;
    // The size before turning.
    const int width = sideways ? placeHeight : placeWidth, height = sideways ? placeWidth : placeHeight;

    scaler_ = sws_getCachedContext(scaler_, frame->width, frame->height, (AVPixelFormat)frame->format, width, height,
                                   AV_PIX_FMT_BGRA, SWS_BICUBIC, nullptr, nullptr, nullptr);
    if (!scaler_) return false;
    const int* matrix = sws_getCoefficients(Is2020(frame) ? SWS_CS_BT2020 : Is601(frame) ? SWS_CS_ITU601 : SWS_CS_ITU709);
    sws_setColorspaceDetails(scaler_, matrix, frame->color_range == AVCOL_RANGE_JPEG, sws_getCoefficients(SWS_CS_DEFAULT), 1,
                             0, 1 << 16, 1 << 16);
    const int stride = width * 4;
    pixels_.resize((size_t)stride * height + 64);
    unsigned char* planes[4] = {pixels_.data()};
    int strides[4] = {stride};
    sws_scale(scaler_, frame->data, frame->linesize, 0, frame->height, planes, strides);

    const unsigned char* result = pixels_.data();
    if (rotation != 0) {
        turned_.resize((size_t)placeWidth * placeHeight * 4);
        const uint32_t* from = reinterpret_cast<const uint32_t*>(pixels_.data());
        uint32_t* to = reinterpret_cast<uint32_t*>(turned_.data());
        for (int y = 0; y < placeHeight; ++y) {
            for (int x = 0; x < placeWidth; ++x) {
                int sx = x, sy = y;
                if (rotation == 90) {
                    sx = y;
                    sy = height - 1 - x;
                } else if (rotation == 180) {
                    sx = width - 1 - x;
                    sy = height - 1 - y;
                } else {
                    sx = width - 1 - y;
                    sy = x;
                }
                to[(size_t)y * placeWidth + x] = from[(size_t)sy * width + sx];
            }
        }
        result = turned_.data();
    }

    Clear(target);
    const D3D11_BOX box{(UINT)place.left, (UINT)place.top, 0, (UINT)place.right, (UINT)place.bottom, 1};
    GetGpu().context->UpdateSubresource(target, 0, &box, result, placeWidth * 4, 0);
    return true;
}

}  // namespace media
