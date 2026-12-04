"""Rebuild the Homebrew Menu icon in a full-bleed wiliwili-inspired Switch style."""
import math
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parent.parent
SIZE = 1024


def lerp(a: float, b: float, t: float) -> float:
    return a + (b - a) * t


def lerp_rgb(c1: tuple[int, int, int], c2: tuple[int, int, int], t: float) -> tuple[int, int, int]:
    t = max(0.0, min(1.0, t))
    return (
        int(round(lerp(c1[0], c2[0], t))),
        int(round(lerp(c1[1], c2[1], t))),
        int(round(lerp(c1[2], c2[2], t))),
    )


def make_full_bleed_background() -> Image.Image:
    """Full-bleed vibrant Quark blue-cyan-mint gradient (no inner card box)."""
    small = 256
    bg = Image.new("RGB", (small, small))
    px = bg.load()
    top_col = (26, 200, 255)      # Electric Quark sky-cyan
    mid_col = (16, 118, 255)      # Vivid Quark azure
    bot_col = (18, 60, 236)       # Deep Quark royal blue
    mint_glow = (26, 224, 174)    # Subtle Quark mint-aqua accent

    for y in range(small):
        v = y / (small - 1)
        for x in range(small):
            u = x / (small - 1)
            t = max(0.0, min(1.0, 0.78 * v + 0.22 * u))
            if t < 0.52:
                r, g, b = lerp_rgb(top_col, mid_col, t / 0.52)
            else:
                r, g, b = lerp_rgb(mid_col, bot_col, (t - 0.52) / 0.48)

            # Soft mint-aqua radial bloom in upper-left.
            dist = math.hypot(u - 0.14, v - 0.12)
            glow = max(0.0, 1.0 - dist / 0.72) ** 2.2 * 0.30
            if glow > 0.0:
                r = int(round(lerp(r, mint_glow[0], glow)))
                g = int(round(lerp(g, mint_glow[1], glow)))
                b = int(round(lerp(b, mint_glow[2], glow)))

            # Subtle cyan rim glow near upper-right.
            dist2 = math.hypot(u - 0.88, v - 0.08)
            glow2 = max(0.0, 1.0 - dist2 / 0.55) ** 2.4 * 0.16
            if glow2 > 0.0:
                r = int(round(lerp(r, 110, glow2)))
                g = int(round(lerp(g, 232, glow2)))
                b = int(round(lerp(b, 255, glow2)))

            px[x, y] = (r, g, b)

    return bg.resize((SIZE, SIZE), Image.Resampling.BICUBIC).convert("RGBA")


def stroke_polyline(draw: ImageDraw.ImageDraw, pts: list[tuple[float, float]], color, width: int) -> None:
    r = width / 2.0
    for i in range(len(pts) - 1):
        draw.line((pts[i], pts[i + 1]), fill=color, width=width)
    for x, y in pts:
        draw.ellipse((x - r, y - r, x + r, y + r), fill=color)


def sample_cubic(
    a: tuple[float, float],
    b: tuple[float, float],
    c: tuple[float, float],
    d: tuple[float, float],
    steps: int = 40,
) -> list[tuple[float, float]]:
    pts = []
    for i in range(steps + 1):
        t = i / steps
        s = 1.0 - t
        pts.append((
            s**3 * a[0] + 3 * s * s * t * b[0] + 3 * s * t * t * c[0] + t**3 * d[0],
            s**3 * a[1] + 3 * s * s * t * b[1] + 3 * s * t * t * c[1] + t**3 * d[1],
        ))
    return pts


def mirror_x(pts: list[tuple[float, float]]) -> list[tuple[float, float]]:
    return [(SIZE - x, y) for x, y in pts]


def make_joycon_watermark() -> Image.Image:
    """Clean single-stroke translucent Switch Joy-Con Grip silhouette inspired by wiliwili."""
    # Draw opaque white strokes on a grayscale mask first so joints never double-blend alpha!
    mask = Image.new("L", (SIZE, SIZE), 0)
    d = ImageDraw.Draw(mask)
    sw = 34
    white = 255

    # Left Joy-Con outer D-contour (top-inner -> top-outer rounded -> outer side -> bottom-outer rounded -> bottom-inner)
    # Matching wiliwili's iconic Comfort Grip silhouette with zero overlapping double strokes.
    left_outer: list[tuple[float, float]] = []
    left_outer += [(402, 240)]
    left_outer += sample_cubic((402, 240), (324, 212), (242, 206), (194, 266), 32)
    left_outer += sample_cubic((194, 266), (150, 322), (96, 540), (88, 636), 36)
    left_outer += sample_cubic((88, 636), (80, 738), (154, 804), (244, 804), 32)
    left_outer += sample_cubic((244, 804), (294, 804), (326, 774), (344, 718), 24)
    # Straight inner edge of left Joy-Con rail up to top corner
    left_outer += [(402, 240)]
    stroke_polyline(d, left_outer, white, sw)

    # Right Joy-Con (exact mirror)
    stroke_polyline(d, mirror_x(left_outer), white, sw)

    # Top bridge bar & clean inner center arch between the two Joy-Con rails (zero overlap)
    stroke_polyline(d, [(396, 258), (628, 258)], white, sw)
    center_arch = [(346, 694)]
    center_arch += sample_cubic((346, 694), (378, 430), (414, 344), (470, 344), 28)
    center_arch += [(554, 344)]
    center_arch += sample_cubic((554, 344), (610, 344), (646, 430), (678, 694), 28)
    stroke_polyline(d, center_arch, white, sw)

    # Subtle Joy-Con stick & button details (exact wiliwili layout: left stick upper, right stick lower)
    def ring(cx: float, cy: float, r: float) -> None:
        d.ellipse((cx - r, cy - r, cx + r, cy + r), outline=white, width=22)

    def dot(cx: float, cy: float, r: float = 16.0) -> None:
        d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=white)

    # Left Joy-Con: analog stick upper-left, D-pad dots below
    ring(268, 354, 46)
    dot(244, 488); dot(228, 578); dot(188, 524); dot(282, 542)

    # Right Joy-Con: ABXY dots upper-right, analog stick below
    dot(SIZE - 266, 314); dot(SIZE - 252, 398); dot(SIZE - 304, 348); dot(SIZE - 214, 364)
    ring(SIZE - 242, 534, 46)

    # Convert crisp monochrome mask to uniform 18% white translucent watermark.
    soft_mask = mask.filter(ImageFilter.GaussianBlur(1.2)).point(lambda p: int(p * 46 / 255))
    layer = Image.new("RGBA", (SIZE, SIZE), (255, 255, 255, 0))
    layer.putalpha(soft_mask)
    return layer


def draw_bezier(
    draw: ImageDraw.ImageDraw,
    a: tuple[float, float],
    b: tuple[float, float],
    c: tuple[float, float],
    d: tuple[float, float],
    ox: float,
    oy: float,
    scale: float,
    width: int,
    first: tuple[int, int, int, int],
    last: tuple[int, int, int, int],
) -> None:
    steps = 72
    r = width / 2.0
    prev = None
    for i in range(steps + 1):
        t = i / steps
        s = 1.0 - t
        x = s**3 * a[0] + 3 * s * s * t * b[0] + 3 * s * t * t * c[0] + t**3 * d[0]
        y = s**3 * a[1] + 3 * s * s * t * b[1] + 3 * s * t * t * c[1] + t**3 * d[1]
        pt = (ox + x * scale, oy + y * scale)
        col = tuple(int(round(u * s + v * t)) for u, v in zip(first, last))
        if prev is not None:
            draw.line((prev, pt), fill=col, width=width)
        draw.ellipse((pt[0] - r, pt[1] - r, pt[0] + r, pt[1] + r), fill=col)
        prev = pt


def make_foreground_emblem() -> tuple[Image.Image, Image.Image]:
    """Pure-white bold Quark Cloud centered directly over the full-bleed background."""
    fg = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    d = ImageDraw.Draw(fg)

    # Optically centered hero cloud (x in [3, 39] mid=21, y in [1, 29] mid=15).
    scale = 20.6
    ox = SIZE / 2.0 - 20.5 * scale
    oy = SIZE / 2.0 - 15.0 * scale
    w = 68

    white = (255, 255, 255, 255)
    ice_mint = (188, 255, 238, 255)

    # Outer cloud curves (pure crisp white)
    draw_bezier(d, (16, 29), (10, 29), (3, 30), (3, 22), ox, oy, scale, w, white, white)
    draw_bezier(d, (3, 22), (3, 16), (8, 13), (11, 12), ox, oy, scale, w, white, white)
    draw_bezier(d, (11, 12), (11, 4), (19, 1), (25, 5), ox, oy, scale, w, white, white)
    draw_bezier(d, (25, 5), (28, 7), (29, 10), (29, 13), ox, oy, scale, w, white, white)
    draw_bezier(d, (29, 13), (39, 16), (38, 29), (28, 29), ox, oy, scale, w, white, white)
    draw_bezier(d, (28, 29), (25, 29), (23, 29), (22, 29), ox, oy, scale, w, white, white)

    # Inner Quark drop loop (luminous ice-mint sheen into pure white)
    draw_bezier(d, (11, 13), (14, 11), (18, 13), (20, 17), ox, oy, scale, w, ice_mint, white)
    draw_bezier(d, (20, 17), (24, 25), (12, 28), (10, 21), ox, oy, scale, w, white, ice_mint)
    draw_bezier(d, (10, 21), (9, 19), (10, 16), (11, 13), ox, oy, scale, w, ice_mint, ice_mint)

    # Soft directional blue-tinted drop shadow under the white foreground emblem.
    alpha = fg.getchannel("A")
    shadow_mask = alpha.filter(ImageFilter.GaussianBlur(22))
    shadow = Image.new("RGBA", (SIZE, SIZE), (6, 26, 128, 0))
    scaled_mask = shadow_mask.point(lambda p: int(p * 0.34))
    shadow.putalpha(scaled_mask)
    shifted_shadow = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    shifted_shadow.alpha_composite(shadow, (0, 14))

    return shifted_shadow, fg


def main() -> None:
    canvas = make_full_bleed_background()
    canvas.alpha_composite(make_joycon_watermark())
    shadow, fg = make_foreground_emblem()
    canvas.alpha_composite(shadow)
    canvas.alpha_composite(fg)

    out_path = ROOT / "art" / "icon.jpg"
    out_path.parent.mkdir(exist_ok=True)
    canvas.convert("RGB").resize((256, 256), Image.Resampling.LANCZOS).save(
        out_path, format="JPEG", quality=92, optimize=True
    )
    print(f"Generated {out_path} ({out_path.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
