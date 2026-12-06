#pragma once

// Cropping the picture: the box that is kept, the common shapes it can take, and how dragging
// changes it.
namespace core {

// The part of the picture that is kept, in the video's pixels as they are displayed (turned the
// right way up). All four numbers are even, as H.264 requires.
struct Crop {
    int x = 0, y = 0, width = 0, height = 0;

    bool Empty() const { return width <= 0 || height <= 0; }
    bool operator==(const Crop&) const = default;
};

struct AspectRatio {
    const wchar_t* name;
    int width, height;
};

inline constexpr AspectRatio kAspectRatios[] = {
    {L"16:9", 16, 9}, {L"9:16", 9, 16}, {L"1:1", 1, 1}, {L"4:5", 4, 5}, {L"4:3", 4, 3}, {L"21:9", 21, 9},
};
inline constexpr int kAspectRatioCount = (int)(sizeof kAspectRatios / sizeof kAspectRatios[0]);

// A crop is never narrower or lower than this (or than the picture itself).
inline constexpr int kSmallestCrop = 160;

// The whole picture.
Crop WholeFrame(int frameWidth, int frameHeight);

// The largest box of this shape, in the middle of the picture.
Crop CentredCrop(const AspectRatio& ratio, int frameWidth, int frameHeight);

// The index in kAspectRatios of the shape a box of this size has, or -1.
int ShapeOf(int width, int height);

// A box of this size around the middle of `box`, as near to that as it can be: even numbers, no
// smaller than the smallest crop, inside the picture.
Crop ResizedCrop(const Crop& box, int width, int height, int frameWidth, int frameHeight);

struct ScaledCrop {
    Crop crop;
    double factor = 1;      // the one used, after the limits
};

// `box` made `factor` times as large about its middle, with the shape `shape` (width over
// height), as far as the picture and the smallest crop allow.
ScaledCrop ScaleCrop(const Crop& box, double factor, double shape, int frameWidth, int frameHeight);

// What of a crop box is dragged: -1 the left or top edge, +1 the right or bottom one, 0 neither.
// Dragging neither moves the whole box.
struct CropGrip {
    int horizontal = 0, vertical = 0;

    bool Moves() const { return horizontal == 0 && vertical == 0; }
};

struct DraggedCrop {
    Crop crop;
    int ratio = -1;         // the index in kAspectRatios it snapped to when resized, or -1
};

// The box `start` after dragging that part of it by (dx, dy) pixels. A box being resized snaps
// to the common shapes, and one being moved to the middle of the picture, when it comes within
// `snap` pixels of them.
DraggedCrop DragCrop(const Crop& start, CropGrip grip, double dx, double dy, double snap, int frameWidth,
                     int frameHeight);

}  // namespace core
