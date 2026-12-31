"""Draws src/app.ico: the mountain, with its flat line. Needs Pillow."""
from PIL import Image, ImageDraw
import math, pathlib

N = 1024
RED, DARK = (235, 98, 99), (25, 25, 25)

def height(x):
    bump = lambda c, w, h: h * math.exp(-((x - c) / w) ** 2)
    return bump(0.36, 0.10, 0.30) + bump(0.62, 0.115, 0.55)

def draw(size):
    img = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    mask = Image.new("L", (N, N), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, N - 1, N - 1), N * 0.2, fill=255)
    art = Image.new("RGBA", (N, N), DARK + (255,))
    base, scale = 0.76, 1.0
    pts = [(x / 200 * N, (base - height(x / 200) * scale) * N) for x in range(201)]
    shade = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    grad = ImageDraw.Draw(shade)
    for y in range(N):
        t = min(1, max(0, (base * N - y) / (0.55 * N)))
        grad.line((0, y, N, y), fill=RED + (int(50 + 150 * t),))
    area = Image.new("L", (N, N), 0)
    ImageDraw.Draw(area).polygon(pts + [(N, base * N), (0, base * N)], fill=255)
    art.paste(Image.alpha_composite(art, shade), (0, 0), area)
    width = int(N * (0.05 if size >= 48 else 0.08))
    d = ImageDraw.Draw(art)
    d.line(pts, fill=RED + (255,), width=width, joint="curve")
    img.paste(art, (0, 0), mask)
    return img.resize((size, size), Image.LANCZOS)

sizes = [16, 20, 24, 32, 40, 48, 64, 256]
frames = [draw(s) for s in sizes]
out = pathlib.Path(__file__).resolve().parent.parent / "src" / "app.ico"
frames[-1].save(out, format="ICO", sizes=[(s, s) for s in sizes], append_images=frames[:-1])
print(out, out.stat().st_size)
