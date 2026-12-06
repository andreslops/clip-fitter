#include "core/crop.h"

#include <algorithm>
#include <cmath>

namespace core {
namespace {

int Even(double value) { return 2 * (int)std::lround(value / 2); }
int EvenBelow(int value) { return value & ~1; }

// Where one side of the box can go while the opposite side stays: the sizes it can have.
struct Range {
    int smallest, largest;

    double Clamp(double size) const { return std::clamp(size, (double)smallest, (double)largest); }
    bool Allows(double size) const { return size > smallest - 1 && size < largest + 1; }
};

// The sizes along one axis, for a box that starts at `position` and is `size` long in a picture
// `frame` long, when the edge `direction` is dragged.
Range SizesAlong(int position, int size, int direction, int frame) {
    const int largest = direction > 0 ? EvenBelow(frame) - position : direction < 0 ? position + size : size;
    return {std::min({kSmallestCrop, EvenBelow(frame), largest}), largest};
}

DraggedCrop Move(const Crop& start, double dx, double dy, double snap, int frameWidth, int frameHeight) {
    auto along = [snap](int position, int size, double change, int frame) {
        const int room = EvenBelow(frame) - size;
        const double middle = (frame - size) / 2.0;
        double wanted = position + change;
        if (std::fabs(wanted - middle) <= snap) wanted = middle;
        return std::clamp(Even(wanted), 0, std::max(0, room));
    };
    Crop moved = start;
    moved.x = along(start.x, start.width, dx, frameWidth);
    moved.y = along(start.y, start.height, dy, frameHeight);
    return {moved, -1};
}

}  // namespace

Crop WholeFrame(int frameWidth, int frameHeight) { return {0, 0, EvenBelow(frameWidth), EvenBelow(frameHeight)}; }

Crop CentredCrop(const AspectRatio& ratio, int frameWidth, int frameHeight) {
    Crop crop = WholeFrame(frameWidth, frameHeight);
    if ((long long)frameWidth * ratio.height >= (long long)frameHeight * ratio.width)
        crop.width = std::min(crop.width, Even((double)crop.height * ratio.width / ratio.height));
    else
        crop.height = std::min(crop.height, Even((double)crop.width * ratio.height / ratio.width));
    crop.x = EvenBelow((frameWidth - crop.width) / 2);
    crop.y = EvenBelow((frameHeight - crop.height) / 2);
    return crop;
}

int ShapeOf(int width, int height) {
    for (int i = 0; i < kAspectRatioCount; ++i) {
        const double ratio = (double)kAspectRatios[i].width / kAspectRatios[i].height;
        // One side follows from the other, rounded to even.
        if (Even(height * ratio) == width || Even(width / ratio) == height) return i;
    }
    return -1;
}

Crop ResizedCrop(const Crop& box, int width, int height, int frameWidth, int frameHeight) {
    auto along = [](int position, int size, int wanted, int frame, int& newPosition, int& newSize) {
        const int whole = EvenBelow(frame);
        newSize = std::clamp(Even(std::min(wanted, whole)), std::min(kSmallestCrop, whole), whole);
        newPosition = std::clamp(EvenBelow((int)(position + (size - newSize) / 2.0)), 0, whole - newSize);
    };
    Crop resized;
    along(box.x, box.width, width, frameWidth, resized.x, resized.width);
    along(box.y, box.height, height, frameHeight, resized.y, resized.height);
    return resized;
}

ScaledCrop ScaleCrop(const Crop& box, double factor, double shape, int frameWidth, int frameHeight) {
    // At its own size it is the box itself. One sized by a side edge can be a pixel or two off the
    // shape, which working it out again would change.
    if (std::fabs(factor - 1) < 1e-9) return {box, 1};
    const int wholeWidth = EvenBelow(frameWidth), wholeHeight = EvenBelow(frameHeight);
    const double widest = std::min((double)wholeWidth, wholeHeight * shape);
    const double narrowest = std::min(widest, std::max((double)std::min(kSmallestCrop, wholeWidth),
                                                       std::min(kSmallestCrop, wholeHeight) * shape));
    const double width = std::clamp(box.width * factor, narrowest, widest);
    Crop scaled;
    // The shorter side follows from the rounded longer one, as when a shape is chosen.
    if (shape >= 1) {
        scaled.width = std::min(wholeWidth, Even(width));
        scaled.height = std::min(wholeHeight, Even(scaled.width / shape));
    } else {
        scaled.height = std::min(wholeHeight, Even(width / shape));
        scaled.width = std::min(wholeWidth, Even(scaled.height * shape));
    }
    scaled.x = std::clamp(Even(box.x + (box.width - scaled.width) / 2.0), 0, wholeWidth - scaled.width);
    scaled.y = std::clamp(Even(box.y + (box.height - scaled.height) / 2.0), 0, wholeHeight - scaled.height);
    return {scaled, width / box.width};
}

DraggedCrop DragCrop(const Crop& start, CropGrip grip, double dx, double dy, double snap, int frameWidth,
                     int frameHeight) {
    if (grip.Moves()) return Move(start, dx, dy, snap, frameWidth, frameHeight);

    const Range widths = SizesAlong(start.x, start.width, grip.horizontal, frameWidth);
    const Range heights = SizesAlong(start.y, start.height, grip.vertical, frameHeight);
    // The size the pointer asks for.
    const double width = grip.horizontal ? widths.Clamp(start.width + grip.horizontal * dx) : start.width;
    const double height = grip.vertical ? heights.Clamp(start.height + grip.vertical * dy) : start.height;

    // The nearest common shape within reach, if any.
    int snapped = -1;
    double nearest = snap, snappedWidth = width, snappedHeight = height;
    for (int i = 0; i < kAspectRatioCount; ++i) {
        const double ratio = (double)kAspectRatios[i].width / kAspectRatios[i].height;
        double w = width, h = height, distance;
        if (grip.horizontal && grip.vertical) {
            // A corner: the closest point on the line of boxes with this shape.
            h = (width * ratio + height) / (ratio * ratio + 1);
            distance = std::hypot(width - h * ratio, height - h);
            h = std::min({h, (double)heights.largest, widths.largest / ratio});
            w = h * ratio;
        } else if (grip.horizontal) {
            w = height * ratio;
            distance = std::fabs(width - w);
        } else {
            h = width / ratio;
            distance = std::fabs(height - h);
        }
        const bool fits = (!grip.horizontal || widths.Allows(w)) && (!grip.vertical || heights.Allows(h));
        if (distance > nearest || !fits) continue;
        snapped = i;
        nearest = distance;
        snappedWidth = w;
        snappedHeight = h;
    }

    Crop crop = start;
    if (grip.horizontal) crop.width = (int)widths.Clamp(Even(snappedWidth));
    if (grip.vertical) crop.height = (int)heights.Clamp(Even(snappedHeight));
    if (snapped >= 0 && grip.horizontal && grip.vertical) {
        // A snapped corner: the shorter side follows from the rounded longer one, so that it
        // comes out the same as choosing that shape does.
        const AspectRatio& shape = kAspectRatios[snapped];
        if (shape.width >= shape.height)
            crop.height = (int)heights.Clamp(Even((double)crop.width * shape.height / shape.width));
        else
            crop.width = (int)widths.Clamp(Even((double)crop.height * shape.width / shape.height));
    }
    // The side that was not dragged stays where it was.
    if (grip.horizontal < 0) crop.x = start.x + start.width - crop.width;
    if (grip.vertical < 0) crop.y = start.y + start.height - crop.height;
    return {crop, snapped};
}

}  // namespace core
