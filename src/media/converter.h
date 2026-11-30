#pragma once
#include <vector>

#include "media/gpu.h"

struct AVFrame;
struct SwsContext;

namespace media {

// Draws decoded frames into BGRA textures: scaled, turned the right way up and in the right
// colours. Frames decoded on the graphics card stay there (its video processor does it).
// Not thread safe; the caller holds the device lock.
class Converter {
public:
    Converter() = default;
    ~Converter();
    Converter(const Converter&) = delete;
    Converter& operator=(const Converter&) = delete;

    // `frame` goes into `target` at `place` (pixels), turned `rotation` degrees clockwise; the
    // rest of the target is painted black.
    bool Draw(const AVFrame* frame, int rotation, ID3D11Texture2D* target, const RECT& place);

private:
    bool DrawOnCard(const AVFrame* frame, int rotation, ID3D11Texture2D* target, const RECT& place);
    bool DrawInMemory(const AVFrame* frame, int rotation, ID3D11Texture2D* target, const RECT& place);

    ComPtr<ID3D11VideoProcessorEnumerator> enumerator_;
    ComPtr<ID3D11VideoProcessor> processor_;
    UINT inputWidth_ = 0, inputHeight_ = 0, outputWidth_ = 0, outputHeight_ = 0;

    SwsContext* scaler_ = nullptr;
    std::vector<unsigned char> pixels_, turned_;
};

// Where a video of this size and rotation sits when fitted inside `width` x `height`.
RECT FitInside(int videoWidth, int videoHeight, int rotation, int width, int height, bool enlarge = true);

}  // namespace media
