#!/usr/bin/env python3
"""Generate clean-room 1:1 native Halo 2 UI chrome PNG assets (8-bit RGBA, non-interlaced)."""

from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont


OUT_DIR = Path(__file__).resolve().parents[1] / "assets" / "ui"


def _save_rgba(img: Image.Image, path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    rgba = img.convert("RGBA")
    rgba.save(path, format="PNG", compress_level=6)


def _linear_grad_rgba(w: int, h: int, c0, c1, vertical: bool = True) -> Image.Image:
    if vertical:
        t = np.linspace(0.0, 1.0, h, dtype=np.float32)[:, None, None]
        arr = (1.0 - t) * np.array(c0, dtype=np.float32) + t * np.array(c1, dtype=np.float32)
        arr = np.broadcast_to(arr, (h, w, 4)).copy()
    else:
        t = np.linspace(0.0, 1.0, w, dtype=np.float32)[None, :, None]
        arr = (1.0 - t) * np.array(c0, dtype=np.float32) + t * np.array(c1, dtype=np.float32)
        arr = np.broadcast_to(arr, (h, w, 4)).copy()
    return Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), mode="RGBA")


def _load_small_font(size: int = 10):
    for name in ("consola.ttf", "lucon.ttf", "arial.ttf", "segoeui.ttf"):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            continue
    return ImageFont.load_default()


def make_backdrop(w: int = 960, h: int = 540) -> Image.Image:
    # Deep Halo 2 cobalt-midnight gradient with radial atmospheric bloom
    base = _linear_grad_rgba(w, h, (7, 22, 48, 240), (3, 10, 24, 246), vertical=True)
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    nx = (xx - w * 0.42) / (w * 0.58)
    ny = (yy - h * 0.34) / (h * 0.62)
    glow = np.exp(-(nx * nx + ny * ny) * 1.9)
    arr = np.array(base, dtype=np.float32)
    arr[:, :, 0] += glow * 16.0
    arr[:, :, 1] += glow * 48.0
    arr[:, :, 2] += glow * 92.0

    # Subtle radial vignette toward edges
    vx = (xx - w * 0.5) / (w * 0.5)
    vy = (yy - h * 0.5) / (h * 0.5)
    vig = np.clip(1.0 - 0.32 * (vx * vx + vy * vy), 0.55, 1.0)
    arr[:, :, :3] *= vig[:, :, None]
    img = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), mode="RGBA")

    overlay = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(overlay)

    # Subtle cyan technical grid
    for gx in range(0, w, 40):
        alpha = 26 if (gx % 120 == 0) else 11
        d.line([(gx, 0), (gx, h)], fill=(70, 175, 245, alpha), width=1)
    for gy in range(0, h, 40):
        alpha = 24 if (gy % 120 == 0) else 10
        d.line([(0, gy), (w, gy)], fill=(70, 175, 245, alpha), width=1)

    # Subtle horizontal scanline texture
    for sy in range(0, h, 3):
        d.line([(0, sy), (w, sy)], fill=(2, 8, 20, 28), width=1)

    # Telemetry tick rulers & coordinates (inspired by Halo 2 technical UI)
    font = _load_small_font(9)
    for gx in range(40, w - 20, 120):
        d.line([(gx, 4), (gx, 10)], fill=(120, 210, 255, 70), width=1)
        d.text((gx + 3, 2), f"{400 + gx // 2:04d}", fill=(120, 210, 255, 58), font=font)
    for gy in range(80, h - 40, 120):
        d.line([(4, gy), (10, gy)], fill=(120, 210, 255, 65), width=1)
        d.text((4, gy + 2), f"{gy:03d}", fill=(120, 210, 255, 48), font=font)

    # Crisp outer steel-cyan beveled border
    d.rectangle([0, 0, w - 1, h - 1], outline=(76, 178, 245, 210), width=2)
    d.rectangle([3, 3, w - 4, h - 4], outline=(165, 224, 255, 70), width=1)
    return Image.alpha_composite(img, overlay)


def make_header_bar(w: int = 920, h: int = 56) -> Image.Image:
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    grad = _linear_grad_rgba(w, h, (26, 72, 132, 238), (10, 32, 68, 232), vertical=True)
    mask = Image.new("L", (w, h), 0)
    md = ImageDraw.Draw(mask)
    # Angled Halo 2 header bar with beveled bottom-right notch
    poly = [(0, 6), (6, 0), (w - 22, 0), (w, 18), (w, h - 6), (w - 14, h - 6),
            (w - 24, h - 14), (24, h - 14), (12, h - 4), (0, h - 4)]
    md.polygon(poly, fill=255)
    img.paste(grad, (0, 0), mask)

    d = ImageDraw.Draw(img)
    # Specular sheen along upper third
    sheen = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    sd = ImageDraw.Draw(sheen)
    sd.rectangle([6, 2, w - 24, 16], fill=(155, 222, 255, 34))
    img = Image.alpha_composite(img, sheen)
    d = ImageDraw.Draw(img)

    # Diagonal technical hatch accent on far right
    for rx in range(w - 120, w - 28, 12):
        d.line([(rx, 10), (rx - 14, h - 18)], fill=(115, 204, 255, 36), width=3)

    d.line(poly + [poly[0]], fill=(102, 200, 255, 220), width=2)
    d.line([(8, 2), (w - 24, 2)], fill=(210, 240, 255, 160), width=1)
    # Glowing lower cyan lip
    d.line([(24, h - 14), (w - 24, h - 14)], fill=(115, 214, 255, 235), width=2)
    return img


def make_tab_pill(w: int = 144, h: int = 32, active: bool = False) -> Image.Image:
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    pad = 2
    pts = [(pad + 8, pad), (w - pad - 8, pad), (w - pad, pad + 8),
           (w - pad, h - pad - 8), (w - pad - 8, h - pad),
           (pad + 8, h - pad), (pad, h - pad - 8), (pad, pad + 8)]

    if active:
        gd = ImageDraw.Draw(glow)
        gd.polygon(pts, fill=(48, 186, 255, 120), outline=(140, 232, 255, 200))
        glow = glow.filter(ImageFilter.GaussianBlur(2.5))
        img = Image.alpha_composite(img, glow)
        fill_grad = _linear_grad_rgba(w, h, (40, 122, 204, 238), (18, 62, 122, 232), vertical=True)
        edge = (158, 234, 255, 250)
    else:
        fill_grad = _linear_grad_rgba(w, h, (16, 42, 82, 205), (9, 25, 52, 205), vertical=True)
        edge = (82, 152, 214, 175)

    mask = Image.new("L", (w, h), 0)
    ImageDraw.Draw(mask).polygon(pts, fill=255)
    img.paste(fill_grad, (0, 0), mask)

    d = ImageDraw.Draw(img)
    d.line(pts + [pts[0]], fill=edge, width=2 if active else 1)
    if active:
        d.line([(pad + 10, pad + 2), (w - pad - 10, pad + 2)], fill=(230, 248, 255, 200), width=1)
        # Signature warm amber Halo 2 active pip bar at bottom
        d.rectangle([w // 4, h - 5, w * 3 // 4, h - 3], fill=(250, 198, 72, 245))
    return img


def make_row_select(w: int = 580, h: int = 30) -> Image.Image:
    # Translucent cyan-blue bar with iconic Halo 2 glowing left '[' bracket and right fade
    arr = np.zeros((h, w, 4), dtype=np.float32)
    tx = np.linspace(0.0, 1.0, w, dtype=np.float32)[None, :]
    fade = np.clip(1.0 - (tx ** 1.65) * 0.88, 0.08, 1.0)
    ty = np.linspace(0.0, 1.0, h, dtype=np.float32)[:, None]
    vert = 0.82 + 0.25 * (1.0 - np.abs(ty - 0.45) * 1.8)
    alpha = np.clip(fade * vert * 188.0, 0, 235)
    arr[:, :, 0] = 32.0 + 38.0 * (1.0 - tx)
    arr[:, :, 1] = 112.0 + 82.0 * (1.0 - tx)
    arr[:, :, 2] = 198.0 + 52.0 * (1.0 - tx)
    arr[:, :, 3] = alpha
    img = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), mode="RGBA")

    glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    gd.line([(2, 1), (13, 1)], fill=(140, 232, 255, 255), width=3)
    gd.line([(2, h - 2), (13, h - 2)], fill=(140, 232, 255, 255), width=3)
    gd.line([(2, 1), (2, h - 2)], fill=(165, 240, 255, 255), width=4)
    glow = glow.filter(ImageFilter.GaussianBlur(1.5))
    img = Image.alpha_composite(img, glow)

    d = ImageDraw.Draw(img)
    d.line([(2, 1), (w - 1, 1)], fill=(130, 224, 255, 135), width=1)
    d.line([(2, h - 2), (w - 1, h - 2)], fill=(96, 188, 245, 95), width=1)
    # Crisp glowing cyan left '[' bracket
    d.line([(2, 1), (14, 1)], fill=(210, 246, 255, 255), width=2)
    d.line([(2, h - 2), (14, h - 2)], fill=(210, 246, 255, 255), width=2)
    d.line([(2, 1), (2, h - 2)], fill=(224, 250, 255, 255), width=3)
    return img


def make_info_card(w: int = 320, h: int = 340) -> Image.Image:
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    c = 12
    pts = [(c, 1), (w - 2, 1), (w - 2, h - c - 1), (w - c - 1, h - 2), (1, h - 2), (1, c)]
    grad = _linear_grad_rgba(w, h, (11, 30, 62, 222), (6, 18, 40, 232), vertical=True)
    mask = Image.new("L", (w, h), 0)
    ImageDraw.Draw(mask).polygon(pts, fill=255)
    img.paste(grad, (0, 0), mask)

    d = ImageDraw.Draw(img)
    # Header sub-band inside card
    hmask = Image.new("L", (w, h), 0)
    ImageDraw.Draw(hmask).polygon(pts, fill=255)
    hdr = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    ImageDraw.Draw(hdr).rectangle([0, 0, w, 40], fill=(32, 82, 144, 155))
    img = Image.alpha_composite(img, Image.composite(hdr, Image.new("RGBA", (w, h), (0, 0, 0, 0)), hmask))

    d = ImageDraw.Draw(img)
    d.line([(10, 40), (w - 10, 40)], fill=(120, 206, 255, 195), width=1)
    # Beveled light-steel Halo 2 outer border
    d.line(pts + [pts[0]], fill=(138, 196, 238, 225), width=2)
    d.line([(c + 2, 4), (w - 5, 4)], fill=(215, 240, 255, 110), width=1)
    # Corner accent ticks
    d.line([(8, h - 10), (28, h - 10)], fill=(115, 214, 255, 180), width=2)
    d.rectangle([w - 30, 14, w - 14, 26], outline=(138, 220, 255, 160), width=1)
    return img


def make_footer_bar(w: int = 920, h: int = 42) -> Image.Image:
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    pts = [(0, 8), (14, 0), (w - 14, 0), (w, 8), (w, h - 1), (0, h - 1)]
    grad = _linear_grad_rgba(w, h, (16, 48, 92, 235), (6, 20, 44, 242), vertical=True)
    mask = Image.new("L", (w, h), 0)
    ImageDraw.Draw(mask).polygon(pts, fill=255)
    img.paste(grad, (0, 0), mask)

    d = ImageDraw.Draw(img)
    d.line(pts + [pts[0]], fill=(92, 182, 240, 210), width=1)
    d.line([(16, 1), (w - 16, 1)], fill=(165, 228, 255, 210), width=2)
    return img


def make_dialog_frame(w: int = 520, h: int = 220) -> Image.Image:
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    c = 16
    pts = [(c, 2), (w - 3, 2), (w - 3, h - c - 2), (w - c - 2, h - 3), (2, h - 3), (2, c)]
    glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    ImageDraw.Draw(glow).line(pts + [pts[0]], fill=(72, 188, 255, 190), width=5)
    glow = glow.filter(ImageFilter.GaussianBlur(3.0))
    img = Image.alpha_composite(img, glow)

    grad = _linear_grad_rgba(w, h, (12, 34, 70, 246), (5, 16, 36, 250), vertical=True)
    mask = Image.new("L", (w, h), 0)
    ImageDraw.Draw(mask).polygon(pts, fill=255)
    img.paste(grad, (0, 0), mask)

    hdr = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    ImageDraw.Draw(hdr).rectangle([0, 0, w, 46], fill=(32, 86, 152, 210))
    img = Image.alpha_composite(img, Image.composite(hdr, Image.new("RGBA", (w, h), (0, 0, 0, 0)), mask))

    d = ImageDraw.Draw(img)
    d.line([(12, 46), (w - 12, 46)], fill=(125, 216, 255, 235), width=2)
    d.line(pts + [pts[0]], fill=(142, 216, 255, 245), width=2)
    d.line([(c + 2, 5), (w - 6, 5)], fill=(220, 244, 255, 140), width=1)
    return img


def main() -> None:
    assets = {
        "h2_backdrop.png": make_backdrop(),
        "h2_header_bar.png": make_header_bar(),
        "h2_tab_pill.png": make_tab_pill(active=False),
        "h2_tab_pill_active.png": make_tab_pill(active=True),
        "h2_row_select.png": make_row_select(),
        "h2_info_card.png": make_info_card(),
        "h2_footer_bar.png": make_footer_bar(),
        "h2_dialog_frame.png": make_dialog_frame(),
    }
    for name, img in assets.items():
        path = OUT_DIR / name
        _save_rgba(img, path)
        print(f"Wrote {path} ({img.size[0]}x{img.size[1]} RGBA)")


if __name__ == "__main__":
    main()
