"""Draws icon.ico next to this script: the original video as an outline, and the smaller copy
solid in its corner, on a black rounded square.

Run with Python 3 and Pillow:  python make_icon.py
Every size is drawn on its own pixel grid, so that even the smallest stays sharp.
"""
import os
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
BACKGROUND, EDGE = (11, 11, 12), (46, 46, 46)
ORIGINAL, COPY = (120, 120, 120), (235, 235, 235)
SMOOTH = 8                  # drawn this many times larger, then shrunk


def icon(size):
    big = size * SMOOTH
    image = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)

    def at(value):
        """A position given on a 256-pixel icon, on this size's pixel grid."""
        return round(value * size / 256) * SMOOTH

    def thickness(value):
        return max(1, round(value * size / 256)) * SMOOTH

    def box(left, top, right, bottom, radius, **style):
        draw.rounded_rectangle([at(left), at(top), at(right) - 1, at(bottom) - 1],
                               radius=min(at(radius), SMOOTH * size // 10), **style)

    box(8, 8, 248, 248, 52, fill=BACKGROUND, outline=EDGE, width=thickness(4))
    box(44, 62, 212, 182, 12, outline=ORIGINAL, width=thickness(9))
    box(110, 112, 212, 182, 12, fill=COPY)
    return image.resize((size, size), Image.BOX)


def main():
    sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
    images = [icon(s) for s in sizes]
    out = os.path.join(HERE, "icon.ico")
    images[-1].save(out, format="ICO", sizes=[(s, s) for s in sizes], append_images=images[:-1])
    images[-1].save(os.path.join(HERE, "icon-256.png"))
    print("wrote", out)


if __name__ == "__main__":
    main()
