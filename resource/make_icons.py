"""Draws the 知意输入法 (Zhiyi IME) icons.

  zhiyi.ico     app / installer icon: blue rounded square, white "知", gold four-point sparkle
                (the same mark the candidate window puts on the Laya recommendation)
  icon_zh.ico   language bar / tray: 中      icon_en.ico: 英      icon_c.ico: A (Caps Lock)
  icon_hant.ico 繁 (Traditional Chinese, issue #62)      icon_mixed.ico: 混 (混输)
  icon_mixed_en.ico, icon_mixed_hant.ico: 英 and 繁 over a line (混输 in 英文 and in 繁體)
                one set per taskbar theme (issue #56): no suffix on a light taskbar, _dark on a dark
                one, _accent on one showing the accent colour; the states share the colour

  python resource/make_icons.py               all icons
  python resource/make_icons.py --mode-only   only the 中/英/繁/混/A icons (zhiyi.ico untouched)
  --out DIR writes into DIR instead of resource/. Needs Pillow and the Microsoft YaHei / Segoe UI
  fonts.
"""
import argparse
import math
import os

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
FONTS = "C:/Windows/Fonts"
BLUE_TOP = (52, 140, 255)
BLUE_BOTTOM = (18, 92, 214)
# The taskbar icons, one colour per taskbar theme (user decision 2026-12-07): the brand blue
# #186EEB darkened on a light taskbar, a light brand blue on a dark one, white on the accent colour.
# tsf/src/indicator_theme.cpp has the same colours (it picks the set for high-contrast themes).
PALETTE = {
    "": (0x13, 0x63, 0xD8),
    "_dark": (0xA1, 0xC4, 0xF7),
    "_accent": (0xFF, 0xFF, 0xFF),
}
# Each colour must read (WCAG contrast >= 4.5) on these taskbar colours: Win11 / Win10 light,
# dark, and two blue accent taskbars. Windows 11's taskbar is translucent, so these are typical.
REFERENCE_BACKGROUNDS = {
    "": [(0xF3, 0xF3, 0xF3), (0xEE, 0xEE, 0xEE)],
    "_dark": [(0x20, 0x20, 0x20)],
    "_accent": [(0x00, 0x5F, 0xB8), (0x00, 0x3E, 0x92)],
}
MIN_CONTRAST = 4.5
GOLD = (255, 196, 46)
APP_SIZES = [256, 128, 96, 72, 64, 48, 32, 24, 16]
MODE_SIZES = [64, 48, 40, 32, 24, 20, 16]
SS = 4  # supersampling


def star(draw, cx, cy, r, fill, inner=0.3):
    pts = []
    for i in range(8):
        a = -math.pi / 2 + i * math.pi / 4
        rr = r if i % 2 == 0 else r * inner
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    draw.polygon(pts, fill=fill)


def centered_text(draw, box, text, font, fill):
    x0, y0, x1, y1 = box
    l, t, r, b = draw.textbbox((0, 0), text, font=font)
    draw.text(((x0 + x1 - (r - l)) / 2 - l, (y0 + y1 - (b - t)) / 2 - t), text, font=font, fill=fill)


def app_icon(size):
    n = size * SS
    img = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    # vertical gradient clipped to a rounded square
    grad = Image.new("RGBA", (n, n))
    gd = ImageDraw.Draw(grad)
    for y in range(n):
        t = y / max(1, n - 1)
        c = tuple(int(BLUE_TOP[i] + (BLUE_BOTTOM[i] - BLUE_TOP[i]) * t) for i in range(3))
        gd.line([(0, y), (n, y)], fill=c + (255,))
    mask = Image.new("L", (n, n), 0)
    pad = n * 0.04
    ImageDraw.Draw(mask).rounded_rectangle([pad, pad, n - pad, n - pad], radius=n * 0.22, fill=255)
    img.paste(grad, (0, 0), mask)
    d = ImageDraw.Draw(img)
    small = size <= 24
    # "知": slightly lower-left so the sparkle has room at the top-right
    font = ImageFont.truetype(os.path.join(FONTS, "msyhbd.ttc"), int(n * (0.62 if small else 0.54)))
    off = n * (0.03 if small else 0.06)
    centered_text(d, (pad - off, pad + off, n - pad - off, n - pad + off), "知", font, (255, 255, 255, 255))
    # sparkle inside the tile's top-right corner (and a small companion below it when there is room)
    r = n * (0.14 if small else 0.12)
    cx, cy = n - pad - r * 1.45, pad + r * 1.45
    star(d, cx, cy, r, GOLD + (255,))
    if size >= 48:
        star(d, cx + r * 0.25, cy + r * 1.75, r * 0.42, GOLD + (235,))
    return img.resize((size, size), Image.LANCZOS)


def mode_icon(size, text, font_file, scale, colour, line=False):
    n = size * SS
    # Only the glyph's coverage is drawn and shrunk; every pixel then gets the exact colour, so the
    # edge never blends toward black (a grey fringe around a white glyph) and the filter's
    # overshoot cannot shift the colour.
    mask = Image.new("L", (n, n), 0)
    d = ImageDraw.Draw(mask)
    font = ImageFont.truetype(os.path.join(FONTS, font_file), int(n * scale))
    thick = max(1, round(size / 12)) * SS if line else 0  # whole pixels: a sharp line
    centered_text(d, (0, 0, n, n - thick - (SS if line else 0)), text, font, 255)
    if line:
        d.rectangle((SS, n - thick, n - SS - 1, n - 1), fill=255)
    img = Image.new("RGBA", (size, size), colour + (0,))
    img.putalpha(mask.resize((size, size), Image.LANCZOS))
    return img


def luminance(rgb):
    def channel(c):
        c = c / 255
        return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
    r, g, b = (channel(c) for c in rgb)
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def contrast(a, b):
    la, lb = luminance(a), luminance(b)
    return (max(la, lb) + 0.05) / (min(la, lb) + 0.05)


def check_palette():
    for suffix, colour in PALETTE.items():
        for background in REFERENCE_BACKGROUNDS[suffix]:
            ratio = contrast(colour, background)
            assert ratio >= MIN_CONTRAST, (
                f"icon colour #{bytes(colour).hex()} ({suffix or 'light'}) on "
                f"#{bytes(background).hex()}: contrast {ratio:.2f} < {MIN_CONTRAST}")


def save_ico(path, images):
    images = sorted(images, key=lambda im: -im.width)
    images[0].save(path, format="ICO", sizes=[(im.width, im.height) for im in images],
                   append_images=images[1:])


MODE_ICONS = (("icon_zh", "中", "msyhbd.ttc", 0.92, False),
              ("icon_en", "英", "msyhbd.ttc", 0.92, False),
              ("icon_hant", "繁", "msyhbd.ttc", 0.92, False),
              ("icon_mixed", "混", "msyhbd.ttc", 0.92, False),
              ("icon_mixed_en", "英", "msyhbd.ttc", 0.84, True),
              ("icon_mixed_hant", "繁", "msyhbd.ttc", 0.84, True),
              ("icon_c", "A", "segoeuib.ttf", 0.95, False))


def main():
    parser = argparse.ArgumentParser(description="Draws the Zhiyi IME icons.")
    parser.add_argument("--mode-only", action="store_true",
                        help="only the taskbar 中/英/繁/混/A icons, not zhiyi.ico")
    parser.add_argument("--out", default=HERE, help="output folder (default: resource/)")
    args = parser.parse_args()
    check_palette()
    os.makedirs(args.out, exist_ok=True)
    if not args.mode_only:
        save_ico(os.path.join(args.out, "zhiyi.ico"), [app_icon(s) for s in APP_SIZES])
    for suffix, colour in PALETTE.items():
        for name, text, font, scale, line in MODE_ICONS:
            save_ico(os.path.join(args.out, name + suffix + ".ico"),
                     [mode_icon(s, text, font, scale, colour, line) for s in MODE_SIZES])
    print("icons written to", args.out)


if __name__ == "__main__":
    main()
