"""Draws icon.ico next to this script: an ASCII-tile crescent moon over a night sky, in a frame.

Run with Python 3 and Pillow:  python make_icon.py
Large sizes are drawn with tiles; small ones as a plain crescent so they stay readable.
"""
import os
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
SKY_TOP, SKY_BOTTOM = (15, 20, 56), (40, 56, 128)
FRAME = (84, 102, 184)
CREAMS = [(141, 136, 111), (170, 162, 133), (214, 204, 164), (232, 220, 174)]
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


def background(size):
    image = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    sky = Image.new("RGBA", (size, size))
    draw = ImageDraw.Draw(sky)
    for y in range(size):
        t = (y / (size - 1)) ** 1.4
        draw.line([(0, y), (size, y)], fill=tuple(int(a + (b - a) * t) for a, b in zip(SKY_TOP, SKY_BOTTOM)))
    radius = max(2, size // 6)
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, size - 1, size - 1], radius, fill=255)
    image.paste(sky, (0, 0), mask)
    edge = ImageDraw.Draw(image)
    width = max(1, size // 40)
    edge.rounded_rectangle([0, 0, size - 1, size - 1], radius, outline=FRAME + (255,), width=width)
    return image


def tiled(size):
    image = background(size)
    draw = ImageDraw.Draw(image)
    rows, columns = len(MOON), len(MOON[0])
    cell = size * 0.62 / rows
    left = (size - columns * cell) / 2 + cell * 0.6
    top = (size - rows * cell) / 2
    try:
        font = ImageFont.truetype("consolab.ttf", int(cell * 0.72))
    except OSError:
        font = None
    letters = ":t%%"
    # A soft glow behind the moon.
    glow = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    ImageDraw.Draw(glow).ellipse([left - cell, top - cell, left + columns * cell + cell, top + rows * cell + cell],
                                 fill=(232, 220, 174, 60))
    image.alpha_composite(glow.filter(ImageFilter.GaussianBlur(size / 14)))
    draw = ImageDraw.Draw(image)
    n = 0
    for r, line in enumerate(MOON):
        for c, mark in enumerate(line):
            if mark != "#":
                continue
            x, y = left + c * cell, top + r * cell
            draw.rectangle([x, y, x + cell * 0.88, y + cell * 0.88], fill=CREAMS[(r * 7 + c * 3) % 4])
            if font and size >= 96:
                draw.text((x + cell * 0.44, y + cell * 0.42), letters[n % 4], fill=(44, 42, 60), font=font, anchor="mm")
            n += 1
    # Two stars.
    for sx, sy, s in ((0.2, 0.22, 0.035), (0.3, 0.72, 0.025)):
        draw.rectangle([size * sx, size * sy, size * (sx + s), size * (sy + s)], fill=(219, 227, 255))
    return image


def crescent(size):
    big = 256
    image = background(big)
    moon = Image.new("L", (big, big), 0)
    d = ImageDraw.Draw(moon)
    d.ellipse([46, 40, 210, 204], fill=255)
    d.ellipse([92, 18, 250, 176], fill=0)
    image.paste((232, 220, 174, 255), (0, 0), moon)
    small = image.resize((size, size), Image.LANCZOS)
    return small


def main():
    sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
    images = [tiled(s) if s >= 64 else crescent(s) for s in sizes]
    out = os.path.join(HERE, "icon.ico")
    images[-1].save(out, format="ICO", sizes=[(s, s) for s in sizes], append_images=images[:-1])
    images[-1].save(os.path.join(HERE, "icon-256.png"))
    print("wrote", out)


if __name__ == "__main__":
    main()
