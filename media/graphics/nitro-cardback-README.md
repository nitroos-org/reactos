# NitroOS card backs

Source art for the card back that replaced the ReactOS logo in the card library (`dll/win32/cards`):

| File | What |
|---|---|
| `nitro-cardback.svg` | 70 x 110 vector master of the art inside the frame of the 72 x 112 card |
| `nitro-cardback-tall.svg` | 108 x 196 vector master for the 110 x 198 card of the Bavarian set |
| `nitro-cardback.py` | `nitro-cardback.py TREE` writes both SVGs and the two bitmaps from them |

Bitmaps written (same size, 8 bpp, 256-colour palette, bottom-up, uncompressed as the files they replace):
`dll/win32/cards/res/default/Background_1.bmp` (72 x 112, card back 1 of the default set, resource 54) and
`dll/win32/cards/res/bavarian/Ruecken1.bmp` (110 x 198, card back 1 of the Bavarian set). Nothing else in the
library changed: file names, resource ids and the other eleven backs of each set stay.

## How they were made

Everything is drawn by `nitro-cardback.py` from our own brand sources, no other image goes in:

* colours: `media/branding/src/palette.css` (deep, ink, harbor for the ground, lamp for the inner line, sky,
  violet, glow for the mark), written into the SVG as hex values;
* the N: the polygons of `media/branding/src/mark.svg` (stems 133..199 and 313..379, flame 133..379, the 8-unit
  gap between flame and stems made with the same mask), scaled to 56 % of the card width and centred;
* the ground: a diagonal gradient deep to ink with a soft violet glow behind the mark; a harbor frame line
  3 px inside the edge and a lamp-orange line 6 px inside the edge;
* `rsvg-convert` renders the SVG to pixels; the frame every card of the library has (one black outline pixel, a
  silver pixel on each side of every corner, a grey pixel diagonally inside it, the yellow corner key) is rebuilt
  pixel by pixel around the picture; the picture is reduced to at most 250 colours with the median cut of Pillow
  (no dithering) and the frame colours are kept exact.

The ReactOS credit in the games (About boxes, licence texts, authors) is untouched: only the picture changed.
