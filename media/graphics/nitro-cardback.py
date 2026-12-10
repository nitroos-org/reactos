#!/usr/bin/env python3
"""nitro-cardback.py TREE

Writes the two NitroOS card backs of the card library (dll/win32/cards) and their vector masters:

  media/graphics/nitro-cardback.svg        70 x 110, the art inside the frame of a 72 x 112 card
  media/graphics/nitro-cardback-tall.svg   108 x 196, the art inside the frame of a 110 x 198 card
  dll/win32/cards/res/default/Background_1.bmp    72 x 112, 8 bpp, 256-colour palette
  dll/win32/cards/res/bavarian/Ruecken1.bmp      110 x 198, 8 bpp, 256-colour palette

The art is drawn here from the brand colours of media/branding/src/palette.css and the N of the mark
(media/branding/src/mark.svg: same polygons, same gap between flame and stems). Nothing else goes in: no
third-party image, no trace of any other logo. The frame (the one-pixel black outline, the silver and grey
corner pixels, the yellow corner key) is the frame every card of the library has, rebuilt pixel by pixel.
Needs rsvg-convert and Python 3 with Pillow."""
import os, subprocess, sys, io
from PIL import Image

ROOT = os.path.abspath(sys.argv[1])

DEEP, INK, HARBOR = '#1b1f3b', '#0b0e1f', '#2a2f66'
SKY, VIOLET, LAMP, GLOW = '#00c2ff', '#7b5cff', '#ff7a18', '#ffd23f'


def art(w, h):
    """SVG of the card back inside its frame: w x h pixels."""
    # the N of media/branding/src/mark.svg: x 133..379, y 122..390 on its 512 grid
    s = (w * 0.56) / 246.0
    cx, cy = w / 2.0, h / 2.0
    tx, ty = cx - 256 * s, cy - 256 * s
    inset = 3
    return f'''<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}">
  <defs>
    <linearGradient id="bg" gradientUnits="userSpaceOnUse" x1="0" y1="0" x2="{w}" y2="{h}"><stop offset="0" stop-color="{DEEP}"/><stop offset="1" stop-color="{INK}"/></linearGradient>
    <radialGradient id="gl" gradientUnits="userSpaceOnUse" cx="{cx}" cy="{cy}" r="{h * 0.5}"><stop offset="0" stop-color="{VIOLET}" stop-opacity="0.30"/><stop offset="1" stop-color="{VIOLET}" stop-opacity="0"/></radialGradient>
    <linearGradient id="sl" gradientUnits="userSpaceOnUse" x1="133" y1="390" x2="199" y2="122"><stop offset="0" stop-color="{SKY}"/><stop offset="1" stop-color="{VIOLET}"/></linearGradient>
    <linearGradient id="sr" gradientUnits="userSpaceOnUse" x1="313" y1="390" x2="379" y2="122"><stop offset="0" stop-color="{SKY}"/><stop offset="1" stop-color="{VIOLET}"/></linearGradient>
    <linearGradient id="fl" gradientUnits="userSpaceOnUse" x1="227.1" y1="273.9" x2="284.9" y2="238.1"><stop offset="0" stop-color="{LAMP}"/><stop offset="1" stop-color="{GLOW}"/></linearGradient>
    <mask id="k" maskUnits="userSpaceOnUse" x="0" y="0" width="512" height="512"><rect width="512" height="512" fill="#fff"/><polygon points="133,122 213,122 379,390 299,390" fill="#000" stroke="#000" stroke-width="16" stroke-linejoin="miter"/></mask>
  </defs>
  <rect width="{w}" height="{h}" fill="url(#bg)"/>
  <rect width="{w}" height="{h}" fill="url(#gl)"/>
  <rect x="{inset}.5" y="{inset}.5" width="{w - 2 * inset - 1}" height="{h - 2 * inset - 1}" rx="3" fill="none" stroke="{HARBOR}" stroke-width="1"/>
  <rect x="{inset + 3}.5" y="{inset + 3}.5" width="{w - 2 * inset - 7}" height="{h - 2 * inset - 7}" rx="2" fill="none" stroke="{LAMP}" stroke-width="1" stroke-opacity="0.85"/>
  <g transform="translate({tx:.3f} {ty:.3f}) scale({s:.5f})">
    <g mask="url(#k)">
      <polygon points="133,122 199,122 199,390 133,390" fill="url(#sl)"/>
      <polygon points="313,122 379,122 379,390 313,390" fill="url(#sr)"/>
    </g>
    <polygon points="133,122 213,122 379,390 299,390" fill="url(#fl)"/>
  </g>
</svg>
'''


def render(svgtext):
    out = subprocess.run(['rsvg-convert', '-f', 'png'], input=svgtext.encode(), stdout=subprocess.PIPE, check=True).stdout
    return Image.open(io.BytesIO(out)).convert('RGB')


def card(w, h, interior):
    """Frame of a card of w x h around the interior ((w-2) x (h-2) pixels)."""
    KEY, SILVER, GREY, BLACK = (255, 255, 0), (192, 192, 192), (128, 129, 130), (0, 0, 0)
    im = Image.new('RGB', (w, h), BLACK)
    im.paste(interior, (1, 1))
    p = im.load()
    for (x0, y0, dx, dy) in ((0, 0, 1, 1), (w - 1, 0, -1, 1), (0, h - 1, 1, -1), (w - 1, h - 1, -1, -1)):
        p[x0, y0] = KEY
        p[x0 + dx, y0] = SILVER
        p[x0, y0 + dy] = SILVER
        p[x0 + dx, y0 + dy] = GREY
    return im


def save_bmp(im, path):
    """8 bpp BMP with a 256-colour palette: the frame colours exact, the art reduced to what is left."""
    frame = {(255, 255, 0), (192, 192, 192), (128, 129, 130), (0, 0, 0)}
    p = im.load()
    w, h = im.size
    art_img = im.crop((2, 2, w - 2, h - 2)).quantize(colors=250, method=Image.MEDIANCUT, dither=Image.NONE)
    pal = art_img.getpalette()[:250 * 3]
    colours = [tuple(pal[i:i + 3]) for i in range(0, len(pal), 3)]
    colours = list(dict.fromkeys(colours))
    for c in sorted(frame):
        if c not in colours:
            colours.append(c)
    assert len(colours) <= 256, len(colours)
    index = {c: i for i, c in enumerate(colours)}
    flat = []
    for y in range(h):
        for x in range(w):
            c = p[x, y]
            if c in index:
                flat.append(index[c])
            else:
                flat.append(min(range(len(colours)), key=lambda i: sum((colours[i][k] - c[k]) ** 2 for k in range(3))))
    out = Image.new('P', (w, h))
    out.putdata(flat)
    out.putpalette([v for c in colours for v in c] + [0] * (3 * (256 - len(colours))))
    out.save(path, format='BMP')


for (name, w, h, bmp) in (('nitro-cardback.svg', 72, 112, 'dll/win32/cards/res/default/Background_1.bmp'),
                          ('nitro-cardback-tall.svg', 110, 198, 'dll/win32/cards/res/bavarian/Ruecken1.bmp')):
    svgtext = art(w - 2, h - 2)
    with open(os.path.join(ROOT, 'media/graphics', name), 'w', newline='\n') as f:
        f.write(svgtext)
    save_bmp(card(w, h, render(svgtext)), os.path.join(ROOT, bmp))
    print('wrote', name, bmp)
