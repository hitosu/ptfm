#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Vasily Kazantsev
"""The landing's images (specs/site.md), from what site/tools/ makes:

  python3 -I site/tools/images.py screens DIR     DIR/*.ppm (site/tools/shots.c's) -> site/screens/*.png
  python3 -I site/tools/images.py hero HERO.png   hero.html's picture -> site/img/hero.webp (2400 px), hero-phone.webp
                                                  (the FM-1 cropped close, 1200 px) and og.jpg (1200 x 630, for link
                                                  previews)
  python3 -I site/tools/images.py video THUMB.png NAME
                                                  a video's YouTube thumbnail (1280 x 720) -> site/img/NAME.webp
                                                  (640 px, the video card's picture at twice its size)
  python3 -I site/tools/images.py card            site/img/card.png (240 x 240), the picture of the firmware's card in
                                                  The Firmware Hub's catalogue (fmhub.json): the logo, PT/FM's two
                                                  names, tracker rows in the engines' colours and the version
                                                  (fw/VERSION: made again at every release), drawn in the FM-1's own
                                                  fonts and colours: not a real screen
"""
import sys
from pathlib import Path

from PIL import Image

SITE = Path(__file__).resolve().parents[1]
CROP_PHONE = (.20, .08, .92, .92)         # fractions of the picture: the FM-1 close, for narrow screens
CROP_OG = (.20, .04, 1.0, .787)           # 1200 x 630's shape out of a 16 : 9 picture
# the card: the header's text is Terminus 8x16 (assets/fonts/ter-u16n.bdf, as the FM-1 draws it) in 8-pixel cells from
# x 2, rows 0-15, on black
CARD_LOGO = ((255, 125, 115), (131, 234, 238), (246, 226, 115), (131, 234, 131), (238, 133, 238))  # the start
                                                # screen's PT/FM, a colour a letter
CARD_ENGINES = ((255, 125, 115), (131, 234, 238), (131, 234, 131), (246, 226, 115), (238, 133, 238), (123, 141, 255))
                                                # the engines' colours (ENG_COL): DX7, JUNO-106, TB-303, SAMPLER, FUSION,
                                                # CHIP
CARD_WHITE, CARD_GREY, CARD_DIM = (246, 246, 238), (180, 182, 172), (90, 93, 90)
CARD_DEEP, CARD_BAND = (16, 24, 57), (16, 24, 57)                       # the deep blue: the logo's shadow, the cursor's row
CARD_ROWS = ("C-4 A-2 E-1 --- G-5 C-5", "E-4 --- G-1 C-3 B-4 E-5", "G-4 C-3 === D-3 --- G-5")


def crop(im, box):
    w, h = im.size
    return im.crop((round(box[0] * w), round(box[1] * h), round(box[2] * w), round(box[3] * h)))


def scaled(im, width):
    return im.resize((width, round(im.size[1] * width / im.size[0])), Image.LANCZOS)


def screens(src):
    out = SITE / "screens"
    out.mkdir(exist_ok=True)
    for p in sorted(Path(src).glob("*.ppm")):
        dest = out / (p.stem + ".png")
        Image.open(p).convert("RGB").save(dest, optimize=True)
        print(dest, dest.stat().st_size, "B")


def hero(src):
    out = SITE / "img"
    out.mkdir(exist_ok=True)
    im = Image.open(src).convert("RGB")
    for name, pic in (("hero.webp", scaled(im, 2400)), ("hero-phone.webp", scaled(crop(im, CROP_PHONE), 1200))):
        pic.save(out / name, "WEBP", quality=82, method=6)
    scaled(crop(im, CROP_OG), 1200).resize((1200, 630), Image.LANCZOS).save(out / "og.jpg", quality=86, optimize=True)
    for name in ("hero.webp", "hero-phone.webp", "og.jpg"):
        print(out / name, (out / name).stat().st_size, "B")


def glyphs(path):
    """a BDF's cells: {code: (width, rows as ints, a row's bits padded to whole bytes)}"""
    out, w, code, rows = {}, 0, None, None
    for line in path.read_text(encoding="latin-1").splitlines():
        p = line.split()
        if not p:
            continue
        if p[0] == "ENCODING":
            code = int(p[1])
        elif p[0] == "BBX":
            w = int(p[1])
        elif p[0] == "BITMAP":
            rows = []
        elif p[0] == "ENDCHAR":
            out[code], rows = (w, rows, 8 * ((w + 7) // 8)), None
        elif rows is not None:
            rows.append(int(p[0], 16))
    return out


def text(im, font, x, y, s, colour, scale=1):
    """s at x, y in a BDF font's cells, each pixel scale x scale; returns the end x"""
    for ch in s:
        w, rows, bits = font[ord(ch)]
        for r, v in enumerate(rows):
            for c in range(w):
                if v >> (bits - 1 - c) & 1:
                    im.paste(colour, (x + c * scale, y + r * scale, x + (c + 1) * scale, y + (r + 1) * scale))
        x += w * scale
    return x


def card():
    """240 x 240, the FM-1's own fonts and colours: PT/FM five times Terminus 8x16 in the start screen's letter colours
    on a deep-blue shadow; under it VERSION and fw/VERSION's number in Terminus 12x24 bold, yellow (the hub's own
    version line can lag behind: made again at every release); POCKET TRACKER / FUSION MACHINE in Terminus 12x24 bold;
    three tracker rows, a column an engine in its colour (DX7, JUNO-106, TB-303, SAMPLER, FUSION, CHIP), the middle one
    on the cursor's band; BY HITOSU"""
    s16 = glyphs(SITE.parent / "assets" / "fonts" / "ter-u16n.bdf")
    b24 = glyphs(SITE.parent / "assets" / "fonts" / "ter-u24b.bdf")
    im = Image.new("RGB", (240, 240), (0, 0, 0))
    for i, (ch, colour) in enumerate(zip("PT/FM", CARD_LOGO)):
        text(im, s16, 20 + 40 * i + 4, 3 + 4, ch, CARD_DEEP, 5)           # (the shadow, a pixel of 5 down and right)
    for i, (ch, colour) in enumerate(zip("PT/FM", CARD_LOGO)):
        text(im, s16, 20 + 40 * i, 3, ch, colour, 5)
    line = "VERSION " + (SITE.parent / "fw" / "VERSION").read_text().strip()
    text(im, b24, (240 - 12 * len(line)) // 2, 81, line, CARD_LOGO[2])     # (22 px clear above and below its ink)
    for k, line in enumerate(("POCKET TRACKER", "FUSION MACHINE")):
        text(im, b24, (240 - 12 * len(line)) // 2, 118 + 24 * k, line, CARD_WHITE)
    im.paste(CARD_BAND, (0, 186, 240, 202))                                 # the cursor's row
    for r, row in enumerate(CARD_ROWS):
        x = 28
        for c, cell in enumerate(row.split()):
            colour = CARD_DIM if cell == "---" else CARD_GREY if cell == "===" else CARD_ENGINES[c]
            x = text(im, s16, x, 170 + 16 * r, cell + " ", colour)
    text(im, s16, (240 - 8 * 9) // 2, 222, "BY HITOSU", CARD_GREY)
    dest = SITE / "img" / "card.png"
    im.save(dest, optimize=True)
    print(dest, dest.stat().st_size, "B")


def video(src, name):
    dest = SITE / "img" / (name + ".webp")
    scaled(Image.open(src).convert("RGB"), 640).save(dest, "WEBP", quality=82, method=6)
    print(dest, dest.stat().st_size, "B")


if __name__ == "__main__":
    if sys.argv[1:2] == ["video"] and len(sys.argv) == 4:
        video(sys.argv[2], sys.argv[3])
    elif sys.argv[1:] == ["card"]:
        card()
    elif len(sys.argv) == 3 and sys.argv[1] in ("screens", "hero"):
        (screens if sys.argv[1] == "screens" else hero)(sys.argv[2])
    else:
        raise SystemExit(__doc__)
