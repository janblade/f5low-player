"""Draws the F5 mark: src/player/f5player.ico and docs/images/logo.svg.   python tools/make_icon.py   (Pillow)
The title bar's is drawn by src/ui/Art.cpp from the same shapes."""
import io, math, pathlib, struct

from PIL import Image, ImageDraw

ROOT = pathlib.Path(__file__).resolve().parent.parent
WIDTH, HEIGHT = 362, 484
F = [(0, 0), (362, 0), (362, 80), (80, 80), (80, 161), (220, 161), (140, 242), (80, 242), (80, 375), (0, 375)]


def arc(radius, start, end):
    angles = [start + (end - start) * i / 48 for i in range(49)]
    return [(round(201 + radius * math.cos(a), 1), round(323 + radius * math.sin(a), 1)) for a in angles]


FIVE = arc(161, math.atan2(-153, 52), math.pi / 2) + [(0, 484), (0, 404)] + arc(81, math.pi / 2, -math.pi / 2) + [(181, 242)]
ORANGE, CYAN, DARK = "#ff6a13", "#25e0f0", "#0d0c0c"


def draw(size):
    big = size * 8
    scale = big * (.78 if size < 40 else .7) / HEIGHT
    left, top = (big - WIDTH * scale) / 2, (big - HEIGHT * scale) / 2
    image = Image.new("RGBA", (big, big))
    pen = ImageDraw.Draw(image)
    pen.rounded_rectangle((0, 0, big - 1, big - 1), big * .2, fill=DARK)
    for shape, colour in ((F, ORANGE), (FIVE, CYAN)):
        pen.polygon([(left + x * scale, top + y * scale) for x, y in shape], fill=colour)
    return image.resize((size, size), Image.LANCZOS)


def path(shape):
    return "M" + "L".join(f"{x:g} {y:g}" for x, y in shape) + "Z"


if __name__ == "__main__":
    pictures = []
    for size in (16, 20, 24, 32, 40, 48, 64, 256):
        data = io.BytesIO()
        draw(size).save(data, "PNG")
        pictures.append((size, data.getvalue()))
    at, entries = 6 + 16 * len(pictures), b""
    for size, data in pictures:
        entries += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), at)
        at += len(data)
    (ROOT / "src/player/f5player.ico").write_bytes(struct.pack("<HHH", 0, 1, len(pictures)) + entries + b"".join(d for _, d in pictures))
    (ROOT / "docs/images/logo.svg").write_text(
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="-165 -104 692 692"><rect x="-165" y="-104" width="692" height="692" rx="138" fill="{DARK}"/>'
        f'<path fill="{ORANGE}" d="{path(F)}"/><path fill="{CYAN}" d="{path(FIVE)}"/></svg>\n', encoding="utf-8", newline="\n")
    print("Art.cpp:", path(F), path(FIVE), sep="\n")
