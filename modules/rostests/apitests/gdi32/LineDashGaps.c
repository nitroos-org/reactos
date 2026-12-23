/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Dashed lines of width 1: the gaps in the background colour, and the pattern over several lines
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * Measured on Windows 10 (memory DC with a 32 bpp DIB section of 128 x 128 pixels, start point 64,64, pen colour
 * 200,100,50, background colour 32,64,160, R2_COPYPEN). Each expected string lists the pixels that differ from the
 * cleared background in raster order as "x,y" relative to the start point and a letter: P pen colour, B background colour.
 *  - PS_DASH, PS_DOT, PS_DASHDOT and PS_DASHDOTDOT pens of CreatePen paint the gaps of their pattern in the background
 *    colour in OPAQUE mode and leave them in TRANSPARENT mode; the cosmetic PS_ALTERNATE and PS_USERSTYLE pens of ExtCreatePen
 *    leave the gaps in both.
 *  - The raster operation applies to the gap pixels with the background colour (COPYPEN: the background colour, XORPEN:
 *    background XOR colour, NOT: inverted).
 *  - LineTo goes on with the pattern of the line before it; a MoveTo starts it again at its point.
 *  - Polyline goes on with the pattern over its segments. Rectangle (null brush) draws its outline from the top right
 *    corner to the left, down, to the right and up, as one pattern.
 *  - Polyline and PolylineTo go on with the pattern of the lines before them (a MoveTo started it again) and use up the
 *    pattern for the lines after them, also when they do not move the current position. A Polygon draws its edges as one
 *    pattern that starts at its first point, whatever lines came before it. The fill of a Rectangle with a dashed pen
 *    lies inside the outline: the gaps of the outline show the background colour of the DC (opaque mode) or the surface.
 * The 16 and 8 bpp lines assert only that the gap pixel gets the background colour there too (the pattern positions are
 * those of the measured lines).
 */
#define DIM 128
#define AX 64
#define AY 64
#define PENCOLOR RGB(200, 100, 50)
#define BKCOLOR RGB(32, 64, 160)
#define BACKGROUND 0x00707070
#define FILLCOLOR RGB(10, 200, 10)
#define FILLCOLORVALUE 0x000AC80A

typedef struct
{
    int kind;   /* 0: line from the start point to dx1,dy1 (length 30 etc.), 1: two lines, 2: polyline, 3: rectangle */
    int style;  /* DASH, DOT, DASHDOT, DASHDOTDOT, ALTERNATE, USER 3-1 */
    int a, b, c, d, e; /* kind 0: direction a,b, length c; kind 1: first line a,b, second line c,d, e = MoveTo between */
    int transparent;
    const char *name;
    const char *expected;
} CASE;

static const CASE g_cases[] =
{
    { 0, 0, 1, 0, 30, 0, 0, 0,
        "line DASH E L=30 OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P 10,0P 11,0P 12,0P 13,0P 14,0P 15,0P 16,0P 17,0"
        "P 18,0B 19,0B 20,0B 21,0B 22,0B 23,0B 24,0P 25,0P 26,0P 27,0P 28,0P 29,0P" },
    { 0, 0, 0, 1, 30, 0, 0, 0,
        "line DASH S L=30 OPAQUE",
        "0,0P 0,1P 0,2P 0,3P 0,4P 0,5P 0,6P 0,7P 0,8P 0,9P 0,10P 0,11P 0,12P 0,13P 0,14P 0,15P 0,16P 0,17"
        "P 0,18B 0,19B 0,20B 0,21B 0,22B 0,23B 0,24P 0,25P 0,26P 0,27P 0,28P 0,29P" },
    { 0, 0, 1, 1, 30, 0, 0, 0,
        "line DASH SE L=30 OPAQUE",
        "0,0P 1,1P 2,2P 3,3P 4,4P 5,5P 6,6P 7,7P 8,8P 9,9P 10,10P 11,11P 12,12P 13,13P 14,14P 15,15P 16,1"
        "6P 17,17P 18,18B 19,19B 20,20B 21,21B 22,22B 23,23B 24,24P 25,25P 26,26P 27,27P 28,28P 29,29P" },
    { 0, 0, 1, -1, 30, 0, 0, 0,
        "line DASH NE L=30 OPAQUE",
        "29,-29P 28,-28P 27,-27P 26,-26P 25,-25P 24,-24P 23,-23B 22,-22B 21,-21B 20,-20B 19,-19B 18,-18B "
        "17,-17P 16,-16P 15,-15P 14,-14P 13,-13P 12,-12P 11,-11P 10,-10P 9,-9P 8,-8P 7,-7P 6,-6P 5,-5P 4,"
        "-4P 3,-3P 2,-2P 1,-1P 0,0P" },
    { 0, 0, -1, 0, 30, 0, 0, 0,
        "line DASH W L=30 OPAQUE",
        "-29,0P -28,0P -27,0P -26,0P -25,0P -24,0P -23,0B -22,0B -21,0B -20,0B -19,0B -18,0B -17,0P -16,0"
        "P -15,0P -14,0P -13,0P -12,0P -11,0P -10,0P -9,0P -8,0P -7,0P -6,0P -5,0P -4,0P -3,0P -2,0P -1,0"
        "P 0,0P" },
    { 0, 0, 0, -1, 30, 0, 0, 0,
        "line DASH N L=30 OPAQUE",
        "0,-29P 0,-28P 0,-27P 0,-26P 0,-25P 0,-24P 0,-23B 0,-22B 0,-21B 0,-20B 0,-19B 0,-18B 0,-17P 0,-16"
        "P 0,-15P 0,-14P 0,-13P 0,-12P 0,-11P 0,-10P 0,-9P 0,-8P 0,-7P 0,-6P 0,-5P 0,-4P 0,-3P 0,-2P 0,-1"
        "P 0,0P" },
    { 0, 0, 1, 0, 30, 0, 0, 1,
        "line DASH E L=30 OPAQUE (TRANSPARENT: no gap pixels)",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P 10,0P 11,0P 12,0P 13,0P 14,0P 15,0P 16,0P 17,0"
        "P 24,0P 25,0P 26,0P 27,0P 28,0P 29,0P" },
    { 0, 0, 0, 1, 30, 0, 0, 1,
        "line DASH S L=30 OPAQUE (TRANSPARENT: no gap pixels)",
        "0,0P 0,1P 0,2P 0,3P 0,4P 0,5P 0,6P 0,7P 0,8P 0,9P 0,10P 0,11P 0,12P 0,13P 0,14P 0,15P 0,16P 0,17"
        "P 0,24P 0,25P 0,26P 0,27P 0,28P 0,29P" },
    { 0, 1, 1, 0, 30, 0, 0, 0,
        "line DOT E L=30 OPAQUE",
        "0,0P 1,0P 2,0P 3,0B 4,0B 5,0B 6,0P 7,0P 8,0P 9,0B 10,0B 11,0B 12,0P 13,0P 14,0P 15,0B 16,0B 17,0"
        "B 18,0P 19,0P 20,0P 21,0B 22,0B 23,0B 24,0P 25,0P 26,0P 27,0B 28,0B 29,0B" },
    { 0, 1, 0, 1, 30, 0, 0, 0,
        "line DOT S L=30 OPAQUE",
        "0,0P 0,1P 0,2P 0,3B 0,4B 0,5B 0,6P 0,7P 0,8P 0,9B 0,10B 0,11B 0,12P 0,13P 0,14P 0,15B 0,16B 0,17"
        "B 0,18P 0,19P 0,20P 0,21B 0,22B 0,23B 0,24P 0,25P 0,26P 0,27B 0,28B 0,29B" },
    { 0, 1, 1, 1, 30, 0, 0, 0,
        "line DOT SE L=30 OPAQUE",
        "0,0P 1,1P 2,2P 3,3B 4,4B 5,5B 6,6P 7,7P 8,8P 9,9B 10,10B 11,11B 12,12P 13,13P 14,14P 15,15B 16,1"
        "6B 17,17B 18,18P 19,19P 20,20P 21,21B 22,22B 23,23B 24,24P 25,25P 26,26P 27,27B 28,28B 29,29B" },
    { 0, 1, 1, -1, 30, 0, 0, 0,
        "line DOT NE L=30 OPAQUE",
        "29,-29B 28,-28B 27,-27B 26,-26P 25,-25P 24,-24P 23,-23B 22,-22B 21,-21B 20,-20P 19,-19P 18,-18P "
        "17,-17B 16,-16B 15,-15B 14,-14P 13,-13P 12,-12P 11,-11B 10,-10B 9,-9B 8,-8P 7,-7P 6,-6P 5,-5B 4,"
        "-4B 3,-3B 2,-2P 1,-1P 0,0P" },
    { 0, 1, -1, 0, 30, 0, 0, 0,
        "line DOT W L=30 OPAQUE",
        "-29,0B -28,0B -27,0B -26,0P -25,0P -24,0P -23,0B -22,0B -21,0B -20,0P -19,0P -18,0P -17,0B -16,0"
        "B -15,0B -14,0P -13,0P -12,0P -11,0B -10,0B -9,0B -8,0P -7,0P -6,0P -5,0B -4,0B -3,0B -2,0P -1,0"
        "P 0,0P" },
    { 0, 1, 0, -1, 30, 0, 0, 0,
        "line DOT N L=30 OPAQUE",
        "0,-29B 0,-28B 0,-27B 0,-26P 0,-25P 0,-24P 0,-23B 0,-22B 0,-21B 0,-20P 0,-19P 0,-18P 0,-17B 0,-16"
        "B 0,-15B 0,-14P 0,-13P 0,-12P 0,-11B 0,-10B 0,-9B 0,-8P 0,-7P 0,-6P 0,-5B 0,-4B 0,-3B 0,-2P 0,-1"
        "P 0,0P" },
    { 0, 1, 1, 0, 30, 0, 0, 1,
        "line DOT E L=30 OPAQUE (TRANSPARENT: no gap pixels)",
        "0,0P 1,0P 2,0P 6,0P 7,0P 8,0P 12,0P 13,0P 14,0P 18,0P 19,0P 20,0P 24,0P 25,0P 26,0P" },
    { 0, 1, 0, 1, 30, 0, 0, 1,
        "line DOT S L=30 OPAQUE (TRANSPARENT: no gap pixels)",
        "0,0P 0,1P 0,2P 0,6P 0,7P 0,8P 0,12P 0,13P 0,14P 0,18P 0,19P 0,20P 0,24P 0,25P 0,26P" },
    { 0, 2, 1, 0, 30, 0, 0, 0,
        "line DASHDOT E L=30 OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0B 10,0B 11,0B 12,0B 13,0B 14,0B 15,0P 16,0P 17,0"
        "P 18,0B 19,0B 20,0B 21,0B 22,0B 23,0B 24,0P 25,0P 26,0P 27,0P 28,0P 29,0P" },
    { 0, 2, 0, 1, 30, 0, 0, 0,
        "line DASHDOT S L=30 OPAQUE",
        "0,0P 0,1P 0,2P 0,3P 0,4P 0,5P 0,6P 0,7P 0,8P 0,9B 0,10B 0,11B 0,12B 0,13B 0,14B 0,15P 0,16P 0,17"
        "P 0,18B 0,19B 0,20B 0,21B 0,22B 0,23B 0,24P 0,25P 0,26P 0,27P 0,28P 0,29P" },
    { 0, 2, 1, 1, 30, 0, 0, 0,
        "line DASHDOT SE L=30 OPAQUE",
        "0,0P 1,1P 2,2P 3,3P 4,4P 5,5P 6,6P 7,7P 8,8P 9,9B 10,10B 11,11B 12,12B 13,13B 14,14B 15,15P 16,1"
        "6P 17,17P 18,18B 19,19B 20,20B 21,21B 22,22B 23,23B 24,24P 25,25P 26,26P 27,27P 28,28P 29,29P" },
    { 0, 2, 1, -1, 30, 0, 0, 0,
        "line DASHDOT NE L=30 OPAQUE",
        "29,-29P 28,-28P 27,-27P 26,-26P 25,-25P 24,-24P 23,-23B 22,-22B 21,-21B 20,-20B 19,-19B 18,-18B "
        "17,-17P 16,-16P 15,-15P 14,-14B 13,-13B 12,-12B 11,-11B 10,-10B 9,-9B 8,-8P 7,-7P 6,-6P 5,-5P 4,"
        "-4P 3,-3P 2,-2P 1,-1P 0,0P" },
    { 0, 2, -1, 0, 30, 0, 0, 0,
        "line DASHDOT W L=30 OPAQUE",
        "-29,0P -28,0P -27,0P -26,0P -25,0P -24,0P -23,0B -22,0B -21,0B -20,0B -19,0B -18,0B -17,0P -16,0"
        "P -15,0P -14,0B -13,0B -12,0B -11,0B -10,0B -9,0B -8,0P -7,0P -6,0P -5,0P -4,0P -3,0P -2,0P -1,0"
        "P 0,0P" },
    { 0, 2, 0, -1, 30, 0, 0, 0,
        "line DASHDOT N L=30 OPAQUE",
        "0,-29P 0,-28P 0,-27P 0,-26P 0,-25P 0,-24P 0,-23B 0,-22B 0,-21B 0,-20B 0,-19B 0,-18B 0,-17P 0,-16"
        "P 0,-15P 0,-14B 0,-13B 0,-12B 0,-11B 0,-10B 0,-9B 0,-8P 0,-7P 0,-6P 0,-5P 0,-4P 0,-3P 0,-2P 0,-1"
        "P 0,0P" },
    { 0, 2, 1, 0, 30, 0, 0, 1,
        "line DASHDOT E L=30 OPAQUE (TRANSPARENT: no gap pixels)",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 15,0P 16,0P 17,0P 24,0P 25,0P 26,0P 27,0P 28,0P 29,"
        "0P" },
    { 0, 2, 0, 1, 30, 0, 0, 1,
        "line DASHDOT S L=30 OPAQUE (TRANSPARENT: no gap pixels)",
        "0,0P 0,1P 0,2P 0,3P 0,4P 0,5P 0,6P 0,7P 0,8P 0,15P 0,16P 0,17P 0,24P 0,25P 0,26P 0,27P 0,28P 0,2"
        "9P" },
    { 0, 3, 1, 0, 30, 0, 0, 0,
        "line DASHDOTDOT E L=30 OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0B 10,0B 11,0B 12,0P 13,0P 14,0P 15,0B 16,0B 17,0"
        "B 18,0P 19,0P 20,0P 21,0B 22,0B 23,0B 24,0P 25,0P 26,0P 27,0P 28,0P 29,0P" },
    { 0, 3, 0, 1, 30, 0, 0, 0,
        "line DASHDOTDOT S L=30 OPAQUE",
        "0,0P 0,1P 0,2P 0,3P 0,4P 0,5P 0,6P 0,7P 0,8P 0,9B 0,10B 0,11B 0,12P 0,13P 0,14P 0,15B 0,16B 0,17"
        "B 0,18P 0,19P 0,20P 0,21B 0,22B 0,23B 0,24P 0,25P 0,26P 0,27P 0,28P 0,29P" },
    { 0, 3, 1, 1, 30, 0, 0, 0,
        "line DASHDOTDOT SE L=30 OPAQUE",
        "0,0P 1,1P 2,2P 3,3P 4,4P 5,5P 6,6P 7,7P 8,8P 9,9B 10,10B 11,11B 12,12P 13,13P 14,14P 15,15B 16,1"
        "6B 17,17B 18,18P 19,19P 20,20P 21,21B 22,22B 23,23B 24,24P 25,25P 26,26P 27,27P 28,28P 29,29P" },
    { 0, 3, 1, -1, 30, 0, 0, 0,
        "line DASHDOTDOT NE L=30 OPAQUE",
        "29,-29P 28,-28P 27,-27P 26,-26P 25,-25P 24,-24P 23,-23B 22,-22B 21,-21B 20,-20P 19,-19P 18,-18P "
        "17,-17B 16,-16B 15,-15B 14,-14P 13,-13P 12,-12P 11,-11B 10,-10B 9,-9B 8,-8P 7,-7P 6,-6P 5,-5P 4,"
        "-4P 3,-3P 2,-2P 1,-1P 0,0P" },
    { 0, 3, -1, 0, 30, 0, 0, 0,
        "line DASHDOTDOT W L=30 OPAQUE",
        "-29,0P -28,0P -27,0P -26,0P -25,0P -24,0P -23,0B -22,0B -21,0B -20,0P -19,0P -18,0P -17,0B -16,0"
        "B -15,0B -14,0P -13,0P -12,0P -11,0B -10,0B -9,0B -8,0P -7,0P -6,0P -5,0P -4,0P -3,0P -2,0P -1,0"
        "P 0,0P" },
    { 0, 3, 0, -1, 30, 0, 0, 0,
        "line DASHDOTDOT N L=30 OPAQUE",
        "0,-29P 0,-28P 0,-27P 0,-26P 0,-25P 0,-24P 0,-23B 0,-22B 0,-21B 0,-20P 0,-19P 0,-18P 0,-17B 0,-16"
        "B 0,-15B 0,-14P 0,-13P 0,-12P 0,-11B 0,-10B 0,-9B 0,-8P 0,-7P 0,-6P 0,-5P 0,-4P 0,-3P 0,-2P 0,-1"
        "P 0,0P" },
    { 0, 3, 1, 0, 30, 0, 0, 1,
        "line DASHDOTDOT E L=30 OPAQUE (TRANSPARENT: no gap pixels)",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 12,0P 13,0P 14,0P 18,0P 19,0P 20,0P 24,0P 25,0P 26,"
        "0P 27,0P 28,0P 29,0P" },
    { 0, 3, 0, 1, 30, 0, 0, 1,
        "line DASHDOTDOT S L=30 OPAQUE (TRANSPARENT: no gap pixels)",
        "0,0P 0,1P 0,2P 0,3P 0,4P 0,5P 0,6P 0,7P 0,8P 0,12P 0,13P 0,14P 0,18P 0,19P 0,20P 0,24P 0,25P 0,2"
        "6P 0,27P 0,28P 0,29P" },
    { 0, 1, 1, 0, 14, 0, 0, 0,
        "line DOT E L=14 OPAQUE",
        "0,0P 1,0P 2,0P 3,0B 4,0B 5,0B 6,0P 7,0P 8,0P 9,0B 10,0B 11,0B 12,0P 13,0P" },
    { 0, 4, 1, 0, 8, 0, 0, 0,
        "line ALTERNATE E L=8 OPAQUE",
        "0,0P 2,0P 4,0P 6,0P" },
    { 0, 5, 1, 0, 12, 0, 0, 0,
        "line USER3-1 E L=12 OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P" },
    { 1, 0, 13, 0, 12, 0, 0, 0,
        "cont DASH E+E 13+12 LineTo-LineTo OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P 10,0P 11,0P 12,0P 13,0P 14,0P 15,0P 16,0P 17,0"
        "P 18,0B 19,0B 20,0B 21,0B 22,0B 23,0B 24,0P" },
    { 1, 0, 13, 0, 12, 0, 1, 0,
        "cont DASH E+E 13+12 MoveTo-between OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P 10,0P 11,0P 12,0P 13,0P 14,0P 15,0P 16,0P 17,0"
        "P 18,0P 19,0P 20,0P 21,0P 22,0P 23,0P 24,0P" },
    { 1, 0, 20, 0, 20, 0, 0, 0,
        "cont DASH E+E 20+20 LineTo-LineTo OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P 10,0P 11,0P 12,0P 13,0P 14,0P 15,0P 16,0P 17,0"
        "P 18,0B 19,0B 20,0B 21,0B 22,0B 23,0B 24,0P 25,0P 26,0P 27,0P 28,0P 29,0P 30,0P 31,0P 32,0P 33,0"
        "P 34,0P 35,0P 36,0P 37,0P 38,0P 39,0P" },
    { 1, 0, 20, 0, 20, 0, 1, 0,
        "cont DASH E+E 20+20 MoveTo-between OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P 10,0P 11,0P 12,0P 13,0P 14,0P 15,0P 16,0P 17,0"
        "P 18,0B 19,0B 20,0P 21,0P 22,0P 23,0P 24,0P 25,0P 26,0P 27,0P 28,0P 29,0P 30,0P 31,0P 32,0P 33,0"
        "P 34,0P 35,0P 36,0P 37,0P 38,0B 39,0B" },
    { 1, 0, 13, 0, 0, 12, 0, 0,
        "cont DASH E+S 13+12 LineTo-LineTo OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P 10,0P 11,0P 12,0P 13,0P 13,1P 13,2P 13,3P 13,4"
        "P 13,5B 13,6B 13,7B 13,8B 13,9B 13,10B 13,11P" },
    { 1, 0, 13, 0, 0, 12, 1, 0,
        "cont DASH E+S 13+12 MoveTo-between OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P 10,0P 11,0P 12,0P 13,0P 13,1P 13,2P 13,3P 13,4"
        "P 13,5P 13,6P 13,7P 13,8P 13,9P 13,10P 13,11P" },
    { 1, 1, 5, 0, 5, 0, 0, 0,
        "cont DOT E+E 5+5 LineTo-LineTo OPAQUE",
        "0,0P 1,0P 2,0P 3,0B 4,0B 5,0B 6,0P 7,0P 8,0P 9,0B" },
    { 1, 1, 5, 0, 5, 0, 1, 0,
        "cont DOT E+E 5+5 MoveTo-between OPAQUE",
        "0,0P 1,0P 2,0P 3,0B 4,0B 5,0P 6,0P 7,0P 8,0B 9,0B" },
    { 1, 2, 5, 0, 5, 0, 0, 0,
        "cont DASHDOT E+E 5+5 LineTo-LineTo OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0B" },
    { 1, 2, 5, 0, 5, 0, 1, 0,
        "cont DASHDOT E+E 5+5 MoveTo-between OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P" },
    { 1, 3, 5, 0, 5, 0, 0, 0,
        "cont DASHDOTDOT E+E 5+5 LineTo-LineTo OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0B" },
    { 1, 3, 5, 0, 5, 0, 1, 0,
        "cont DASHDOTDOT E+E 5+5 MoveTo-between OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P" },
    { 1, 4, 5, 0, 5, 0, 0, 0,
        "cont ALTERNATE E+E 5+5 LineTo-LineTo OPAQUE",
        "0,0P 2,0P 4,0P 6,0P 8,0P" },
    { 1, 4, 5, 0, 5, 0, 1, 0,
        "cont ALTERNATE E+E 5+5 MoveTo-between OPAQUE",
        "0,0P 2,0P 4,0P 5,0P 7,0P 9,0P" },
    { 1, 5, 5, 0, 5, 0, 0, 0,
        "cont USER3-1 E+E 5+5 LineTo-LineTo OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P" },
    { 1, 5, 5, 0, 5, 0, 1, 0,
        "cont USER3-1 E+E 5+5 MoveTo-between OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P" },
    { 2, 0, 0, 0, 0, 0, 0, 0,
        "poly DASH OPAQUE",
        "-44,-44P -43,-44P -42,-44P -41,-44P -40,-44P -39,-43P -38,-43P -37,-43P -36,-43P -35,-43P -34,-4"
        "3P -33,-43P -32,-43P -31,-42P -30,-42P -29,-42P -28,-42P -27,-42P -26,-42B -25,-42B -24,-42B -23"
        ",-41B -22,-41B -21,-41B -20,-41P -19,-41P -18,-41P -17,-41P -16,-41P -15,-40P -14,-40P -13,-40P "
        "-12,-40P -11,-40P -10,-40P -9,-40P -8,-40P -7,-39P -6,-39P -5,-39P -4,-39P -3,-38P -3,-37B -2,-3"
        "6B -2,-35B -1,-34B -1,-33B 0,-32B 1,-31P 1,-30P 2,-29P 2,-28P 3,-27P 3,-26P 4,-25P 5,-24P 5,-23P"
        " 6,-22P 6,-21P 7,-20P 7,-19P 8,-18P 9,-17P 9,-16P 10,-15P 10,-14P 11,-13B 11,-12B 12,-11B 13,-10"
        "B 13,-9B 14,-8B 14,-7P 15,-6P 15,-5P 14,-4P 15,-4P 16,-4P 9,-3P 10,-3P 11,-3P 12,-3P 13,-3P 4,-2"
        "P 5,-2P 6,-2P 7,-2P 8,-2P -1,-1B 0,-1B 1,-1B 2,-1P 3,-1P -6,0P -5,0P -4,0B -3,0B -2,0B -11,1P -1"
        "0,1P -9,1P -8,1P -7,1P -16,2P -15,2P -14,2P -13,2P -12,2P -21,3P -20,3P -19,3P -18,3P -17,3P -26"
        ",4B -25,4B -24,4B -23,4B -22,4P -31,5P -30,5P -29,5P -28,5B -27,5B -33,6P -32,6P" },
    { 3, 0, 0, 0, 0, 0, 0, 0,
        "rect DASH OPAQUE",
        "-44,-44P -43,-44P -42,-44B -41,-44B -40,-44B -39,-44B -38,-44B -37,-44B -36,-44P -35,-44P -34,-4"
        "4P -33,-44P -32,-44P -31,-44P -30,-44P -29,-44P -28,-44P -27,-44P -26,-44P -25,-44P -24,-44P -23"
        ",-44P -22,-44P -21,-44P -20,-44P -19,-44P -18,-44B -17,-44B -16,-44B -15,-44B -14,-44B -13,-44B "
        "-12,-44P -11,-44P -10,-44P -9,-44P -8,-44P -7,-44P -6,-44P -5,-44P -4,-44P -3,-44P -2,-44P -1,-4"
        "4P 0,-44P 1,-44P 2,-44P 3,-44P 4,-44P 5,-44P -44,-43P 5,-43P -44,-42P 5,-42P -44,-41P 5,-41P -44"
        ",-40P 5,-40P -44,-39P 5,-39P -44,-38P 5,-38P -44,-37P 5,-37P -44,-36P 5,-36P -44,-35P 5,-35P -44"
        ",-34P 5,-34P -44,-33P 5,-33P -44,-32P 5,-32P -44,-31P 5,-31B -44,-30P 5,-30B -44,-29P 5,-29B -44"
        ",-28P 5,-28B -44,-27B 5,-27B -44,-26B 5,-26B -44,-25B 5,-25P -44,-24B 5,-24P -44,-23B 5,-23P -44"
        ",-22B 5,-22P -44,-21P 5,-21P -44,-20P 5,-20P -44,-19P 5,-19P -44,-18P 5,-18P -44,-17P 5,-17P -44"
        ",-16P 5,-16P -44,-15P -43,-15P -42,-15P -41,-15P -40,-15P -39,-15P -38,-15P -37,-15P -36,-15P -3"
        "5,-15P -34,-15P -33,-15P -32,-15B -31,-15B -30,-15B -29,-15B -28,-15B -27,-15B -26,-15P -25,-15P"
        " -24,-15P -23,-15P -22,-15P -21,-15P -20,-15P -19,-15P -18,-15P -17,-15P -16,-15P -15,-15P -14,-"
        "15P -13,-15P -12,-15P -11,-15P -10,-15P -9,-15P -8,-15B -7,-15B -6,-15B -5,-15B -4,-15B -3,-15B "
        "-2,-15P -1,-15P 0,-15P 1,-15P 2,-15P 3,-15P 4,-15P 5,-15P" },
    { 2, 1, 0, 0, 0, 0, 0, 0,
        "poly DOT OPAQUE",
        "-44,-44P -43,-44P -42,-44P -41,-44B -40,-44B -39,-43B -38,-43P -37,-43P -36,-43P -35,-43B -34,-4"
        "3B -33,-43B -32,-43P -31,-42P -30,-42P -29,-42B -28,-42B -27,-42B -26,-42P -25,-42P -24,-42P -23"
        ",-41B -22,-41B -21,-41B -20,-41P -19,-41P -18,-41P -17,-41B -16,-41B -15,-40B -14,-40P -13,-40P "
        "-12,-40P -11,-40B -10,-40B -9,-40B -8,-40P -7,-39P -6,-39P -5,-39B -4,-39B -3,-38B -3,-37P -2,-3"
        "6P -2,-35P -1,-34B -1,-33B 0,-32B 1,-31P 1,-30P 2,-29P 2,-28B 3,-27B 3,-26B 4,-25P 5,-24P 5,-23P"
        " 6,-22B 6,-21B 7,-20B 7,-19P 8,-18P 9,-17P 9,-16B 10,-15B 10,-14B 11,-13P 11,-12P 12,-11P 13,-10"
        "B 13,-9B 14,-8B 14,-7P 15,-6P 15,-5P 14,-4B 15,-4B 16,-4B 9,-3B 10,-3B 11,-3P 12,-3P 13,-3P 4,-2"
        "B 5,-2P 6,-2P 7,-2P 8,-2B -1,-1P 0,-1P 1,-1P 2,-1B 3,-1B -6,0P -5,0P -4,0B -3,0B -2,0B -11,1P -1"
        "0,1B -9,1B -8,1B -7,1P -16,2B -15,2B -14,2B -13,2P -12,2P -21,3B -20,3B -19,3P -18,3P -17,3P -26"
        ",4B -25,4P -24,4P -23,4P -22,4B -31,5P -30,5P -29,5P -28,5B -27,5B -33,6B -32,6B" },
    { 3, 1, 0, 0, 0, 0, 0, 0,
        "rect DOT OPAQUE",
        "-44,-44P -43,-44P -42,-44B -41,-44B -40,-44B -39,-44P -38,-44P -37,-44P -36,-44B -35,-44B -34,-4"
        "4B -33,-44P -32,-44P -31,-44P -30,-44B -29,-44B -28,-44B -27,-44P -26,-44P -25,-44P -24,-44B -23"
        ",-44B -22,-44B -21,-44P -20,-44P -19,-44P -18,-44B -17,-44B -16,-44B -15,-44P -14,-44P -13,-44P "
        "-12,-44B -11,-44B -10,-44B -9,-44P -8,-44P -7,-44P -6,-44B -5,-44B -4,-44B -3,-44P -2,-44P -1,-4"
        "4P 0,-44B 1,-44B 2,-44B 3,-44P 4,-44P 5,-44P -44,-43P 5,-43B -44,-42B 5,-42B -44,-41B 5,-41B -44"
        ",-40B 5,-40P -44,-39P 5,-39P -44,-38P 5,-38P -44,-37P 5,-37B -44,-36B 5,-36B -44,-35B 5,-35B -44"
        ",-34B 5,-34P -44,-33P 5,-33P -44,-32P 5,-32P -44,-31P 5,-31B -44,-30B 5,-30B -44,-29B 5,-29B -44"
        ",-28B 5,-28P -44,-27P 5,-27P -44,-26P 5,-26P -44,-25P 5,-25B -44,-24B 5,-24B -44,-23B 5,-23B -44"
        ",-22B 5,-22P -44,-21P 5,-21P -44,-20P 5,-20P -44,-19P 5,-19B -44,-18B 5,-18B -44,-17B 5,-17B -44"
        ",-16B 5,-16P -44,-15P -43,-15P -42,-15P -41,-15B -40,-15B -39,-15B -38,-15P -37,-15P -36,-15P -3"
        "5,-15B -34,-15B -33,-15B -32,-15P -31,-15P -30,-15P -29,-15B -28,-15B -27,-15B -26,-15P -25,-15P"
        " -24,-15P -23,-15B -22,-15B -21,-15B -20,-15P -19,-15P -18,-15P -17,-15B -16,-15B -15,-15B -14,-"
        "15P -13,-15P -12,-15P -11,-15B -10,-15B -9,-15B -8,-15P -7,-15P -6,-15P -5,-15B -4,-15B -3,-15B "
        "-2,-15P -1,-15P 0,-15P 1,-15B 2,-15B 3,-15B 4,-15P 5,-15P" },
    { 2, 2, 0, 0, 0, 0, 0, 0,
        "poly DASHDOT OPAQUE",
        "-44,-44P -43,-44P -42,-44P -41,-44P -40,-44P -39,-43P -38,-43P -37,-43P -36,-43P -35,-43B -34,-4"
        "3B -33,-43B -32,-43B -31,-42B -30,-42B -29,-42P -28,-42P -27,-42P -26,-42B -25,-42B -24,-42B -23"
        ",-41B -22,-41B -21,-41B -20,-41P -19,-41P -18,-41P -17,-41P -16,-41P -15,-40P -14,-40P -13,-40P "
        "-12,-40P -11,-40B -10,-40B -9,-40B -8,-40B -7,-39B -6,-39B -5,-39P -4,-39P -3,-38P -3,-37B -2,-3"
        "6B -2,-35B -1,-34B -1,-33B 0,-32B 1,-31P 1,-30P 2,-29P 2,-28P 3,-27P 3,-26P 4,-25P 5,-24P 5,-23P"
        " 6,-22B 6,-21B 7,-20B 7,-19B 8,-18B 9,-17B 9,-16P 10,-15P 10,-14P 11,-13B 11,-12B 12,-11B 13,-10"
        "B 13,-9B 14,-8B 14,-7P 15,-6P 15,-5P 14,-4P 15,-4P 16,-4P 9,-3B 10,-3B 11,-3P 12,-3P 13,-3P 4,-2"
        "P 5,-2B 6,-2B 7,-2B 8,-2B -1,-1B 0,-1B 1,-1B 2,-1P 3,-1P -6,0P -5,0P -4,0B -3,0B -2,0B -11,1P -1"
        "0,1P -9,1P -8,1P -7,1P -16,2B -15,2B -14,2B -13,2P -12,2P -21,3P -20,3P -19,3B -18,3B -17,3B -26"
        ",4B -25,4B -24,4B -23,4B -22,4P -31,5P -30,5P -29,5P -28,5B -27,5B -33,6P -32,6P" },
    { 3, 2, 0, 0, 0, 0, 0, 0,
        "rect DASHDOT OPAQUE",
        "-44,-44P -43,-44P -42,-44B -41,-44B -40,-44B -39,-44B -38,-44B -37,-44B -36,-44P -35,-44P -34,-4"
        "4P -33,-44B -32,-44B -31,-44B -30,-44B -29,-44B -28,-44B -27,-44P -26,-44P -25,-44P -24,-44P -23"
        ",-44P -22,-44P -21,-44P -20,-44P -19,-44P -18,-44B -17,-44B -16,-44B -15,-44B -14,-44B -13,-44B "
        "-12,-44P -11,-44P -10,-44P -9,-44B -8,-44B -7,-44B -6,-44B -5,-44B -4,-44B -3,-44P -2,-44P -1,-4"
        "4P 0,-44P 1,-44P 2,-44P 3,-44P 4,-44P 5,-44P -44,-43P 5,-43B -44,-42P 5,-42B -44,-41P 5,-41B -44"
        ",-40P 5,-40P -44,-39P 5,-39P -44,-38P 5,-38P -44,-37P 5,-37P -44,-36B 5,-36P -44,-35B 5,-35P -44"
        ",-34B 5,-34P -44,-33B 5,-33P -44,-32B 5,-32P -44,-31B 5,-31B -44,-30P 5,-30B -44,-29P 5,-29B -44"
        ",-28P 5,-28B -44,-27B 5,-27B -44,-26B 5,-26B -44,-25B 5,-25P -44,-24B 5,-24P -44,-23B 5,-23P -44"
        ",-22B 5,-22B -44,-21P 5,-21B -44,-20P 5,-20B -44,-19P 5,-19B -44,-18P 5,-18B -44,-17P 5,-17B -44"
        ",-16P 5,-16P -44,-15P -43,-15P -42,-15P -41,-15B -40,-15B -39,-15B -38,-15B -37,-15B -36,-15B -3"
        "5,-15P -34,-15P -33,-15P -32,-15B -31,-15B -30,-15B -29,-15B -28,-15B -27,-15B -26,-15P -25,-15P"
        " -24,-15P -23,-15P -22,-15P -21,-15P -20,-15P -19,-15P -18,-15P -17,-15B -16,-15B -15,-15B -14,-"
        "15B -13,-15B -12,-15B -11,-15P -10,-15P -9,-15P -8,-15B -7,-15B -6,-15B -5,-15B -4,-15B -3,-15B "
        "-2,-15P -1,-15P 0,-15P 1,-15P 2,-15P 3,-15P 4,-15P 5,-15P" },
    { 2, 3, 0, 0, 0, 0, 0, 0,
        "poly DASHDOTDOT OPAQUE",
        "-44,-44P -43,-44P -42,-44P -41,-44P -40,-44P -39,-43P -38,-43P -37,-43P -36,-43P -35,-43B -34,-4"
        "3B -33,-43B -32,-43P -31,-42P -30,-42P -29,-42B -28,-42B -27,-42B -26,-42P -25,-42P -24,-42P -23"
        ",-41B -22,-41B -21,-41B -20,-41P -19,-41P -18,-41P -17,-41P -16,-41P -15,-40P -14,-40P -13,-40P "
        "-12,-40P -11,-40B -10,-40B -9,-40B -8,-40P -7,-39P -6,-39P -5,-39B -4,-39B -3,-38B -3,-37P -2,-3"
        "6P -2,-35P -1,-34B -1,-33B 0,-32B 1,-31P 1,-30P 2,-29P 2,-28P 3,-27P 3,-26P 4,-25P 5,-24P 5,-23P"
        " 6,-22B 6,-21B 7,-20B 7,-19P 8,-18P 9,-17P 9,-16B 10,-15B 10,-14B 11,-13P 11,-12P 12,-11P 13,-10"
        "B 13,-9B 14,-8B 14,-7P 15,-6P 15,-5P 14,-4P 15,-4P 16,-4P 9,-3B 10,-3B 11,-3P 12,-3P 13,-3P 4,-2"
        "B 5,-2P 6,-2P 7,-2P 8,-2B -1,-1P 0,-1P 1,-1P 2,-1B 3,-1B -6,0P -5,0P -4,0B -3,0B -2,0B -11,1P -1"
        "0,1P -9,1P -8,1P -7,1P -16,2B -15,2B -14,2B -13,2P -12,2P -21,3B -20,3B -19,3P -18,3P -17,3P -26"
        ",4B -25,4P -24,4P -23,4P -22,4B -31,5P -30,5P -29,5P -28,5B -27,5B -33,6P -32,6P" },
    { 3, 3, 0, 0, 0, 0, 0, 0,
        "rect DASHDOTDOT OPAQUE",
        "-44,-44P -43,-44P -42,-44B -41,-44B -40,-44B -39,-44P -38,-44P -37,-44P -36,-44B -35,-44B -34,-4"
        "4B -33,-44P -32,-44P -31,-44P -30,-44B -29,-44B -28,-44B -27,-44P -26,-44P -25,-44P -24,-44P -23"
        ",-44P -22,-44P -21,-44P -20,-44P -19,-44P -18,-44B -17,-44B -16,-44B -15,-44P -14,-44P -13,-44P "
        "-12,-44B -11,-44B -10,-44B -9,-44P -8,-44P -7,-44P -6,-44B -5,-44B -4,-44B -3,-44P -2,-44P -1,-4"
        "4P 0,-44P 1,-44P 2,-44P 3,-44P 4,-44P 5,-44P -44,-43P 5,-43B -44,-42P 5,-42B -44,-41P 5,-41B -44"
        ",-40P 5,-40P -44,-39P 5,-39P -44,-38P 5,-38P -44,-37P 5,-37P -44,-36B 5,-36P -44,-35B 5,-35P -44"
        ",-34B 5,-34P -44,-33P 5,-33P -44,-32P 5,-32P -44,-31P 5,-31B -44,-30B 5,-30B -44,-29B 5,-29B -44"
        ",-28B 5,-28P -44,-27P 5,-27P -44,-26P 5,-26P -44,-25P 5,-25B -44,-24B 5,-24B -44,-23B 5,-23B -44"
        ",-22B 5,-22P -44,-21P 5,-21P -44,-20P 5,-20P -44,-19P 5,-19B -44,-18P 5,-18B -44,-17P 5,-17B -44"
        ",-16P 5,-16P -44,-15P -43,-15P -42,-15P -41,-15B -40,-15B -39,-15B -38,-15P -37,-15P -36,-15P -3"
        "5,-15B -34,-15B -33,-15B -32,-15P -31,-15P -30,-15P -29,-15B -28,-15B -27,-15B -26,-15P -25,-15P"
        " -24,-15P -23,-15P -22,-15P -21,-15P -20,-15P -19,-15P -18,-15P -17,-15B -16,-15B -15,-15B -14,-"
        "15P -13,-15P -12,-15P -11,-15B -10,-15B -9,-15B -8,-15P -7,-15P -6,-15P -5,-15B -4,-15B -3,-15B "
        "-2,-15P -1,-15P 0,-15P 1,-15P 2,-15P 3,-15P 4,-15P 5,-15P" },
    { 2, 4, 0, 0, 0, 0, 0, 0,
        "poly ALTERNATE OPAQUE",
        "-44,-44P -42,-44P -40,-44P -38,-43P -36,-43P -34,-43P -32,-43P -30,-42P -28,-42P -26,-42P -24,-4"
        "2P -22,-41P -20,-41P -18,-41P -16,-41P -14,-40P -12,-40P -10,-40P -8,-40P -6,-39P -4,-39P -3,-37"
        "P -2,-35P -1,-33P 1,-31P 2,-29P 3,-27P 4,-25P 5,-23P 6,-21P 7,-19P 9,-17P 10,-15P 11,-13P 12,-11"
        "P 13,-9P 14,-7P 15,-5P 15,-4P 9,-3P 11,-3P 13,-3P 5,-2P 7,-2P -1,-1P 1,-1P 3,-1P -5,0P -3,0P -11"
        ",1P -9,1P -7,1P -15,2P -13,2P -21,3P -19,3P -17,3P -25,4P -23,4P -31,5P -29,5P -27,5P -33,6P" },
    { 3, 4, 0, 0, 0, 0, 0, 0,
        "rect ALTERNATE OPAQUE",
        "-43,-44P -41,-44P -39,-44P -37,-44P -35,-44P -33,-44P -31,-44P -29,-44P -27,-44P -25,-44P -23,-4"
        "4P -21,-44P -19,-44P -17,-44P -15,-44P -13,-44P -11,-44P -9,-44P -7,-44P -5,-44P -3,-44P -1,-44P"
        " 1,-44P 3,-44P 5,-44P -44,-43P 5,-42P -44,-41P 5,-40P -44,-39P 5,-38P -44,-37P 5,-36P -44,-35P 5"
        ",-34P -44,-33P 5,-32P -44,-31P 5,-30P -44,-29P 5,-28P -44,-27P 5,-26P -44,-25P 5,-24P -44,-23P 5"
        ",-22P -44,-21P 5,-20P -44,-19P 5,-18P -44,-17P 5,-16P -44,-15P -42,-15P -40,-15P -38,-15P -36,-1"
        "5P -34,-15P -32,-15P -30,-15P -28,-15P -26,-15P -24,-15P -22,-15P -20,-15P -18,-15P -16,-15P -14"
        ",-15P -12,-15P -10,-15P -8,-15P -6,-15P -4,-15P -2,-15P 0,-15P 2,-15P 4,-15P" },
    { 2, 5, 0, 0, 0, 0, 0, 0,
        "poly USER3-1 OPAQUE",
        "-44,-44P -43,-44P -42,-44P -41,-44P -40,-44P -39,-43P -38,-43P -37,-43P -36,-43P -32,-43P -31,-4"
        "2P -30,-42P -29,-42P -28,-42P -27,-42P -26,-42P -25,-42P -24,-42P -20,-41P -19,-41P -18,-41P -17"
        ",-41P -16,-41P -15,-40P -14,-40P -13,-40P -12,-40P -8,-40P -7,-39P -6,-39P -5,-39P -4,-39P -3,-3"
        "8P -3,-37P -2,-36P -2,-35P 1,-31P 1,-30P 2,-29P 2,-28P 3,-27P 3,-26P 4,-25P 5,-24P 5,-23P 7,-19P"
        " 8,-18P 9,-17P 9,-16P 10,-15P 10,-14P 11,-13P 11,-12P 12,-11P 14,-7P 15,-6P 15,-5P 14,-4P 15,-4P"
        " 16,-4P 11,-3P 12,-3P 13,-3P 4,-2P 5,-2P 6,-2P 7,-2P -1,-1P 0,-1P 1,-1P 2,-1P 3,-1P -6,0P -5,0P "
        "-11,1P -10,1P -9,1P -8,1P -7,1P -13,2P -12,2P -21,3P -20,3P -19,3P -18,3P -17,3P -25,4P -24,4P -"
        "23,4P -22,4P -31,5P -30,5P -29,5P -33,6P -32,6P" },
    { 3, 5, 0, 0, 0, 0, 0, 0,
        "rect USER3-1 OPAQUE",
        "-44,-44P -43,-44P -39,-44P -38,-44P -37,-44P -36,-44P -35,-44P -34,-44P -33,-44P -32,-44P -31,-4"
        "4P -27,-44P -26,-44P -25,-44P -24,-44P -23,-44P -22,-44P -21,-44P -20,-44P -19,-44P -15,-44P -14"
        ",-44P -13,-44P -12,-44P -11,-44P -10,-44P -9,-44P -8,-44P -7,-44P -3,-44P -2,-44P -1,-44P 0,-44P"
        " 1,-44P 2,-44P 3,-44P 4,-44P 5,-44P -44,-43P -44,-42P -44,-41P -44,-40P 5,-40P -44,-39P 5,-39P -"
        "44,-38P 5,-38P -44,-37P 5,-37P 5,-36P 5,-35P 5,-34P -44,-33P 5,-33P -44,-32P 5,-32P -44,-31P -44"
        ",-30P -44,-29P -44,-28P 5,-28P -44,-27P 5,-27P -44,-26P 5,-26P -44,-25P 5,-25P 5,-24P 5,-23P 5,-"
        "22P -44,-21P 5,-21P -44,-20P 5,-20P -44,-19P -44,-18P -44,-17P -44,-16P 5,-16P -44,-15P -43,-15P"
        " -42,-15P -38,-15P -37,-15P -36,-15P -35,-15P -34,-15P -33,-15P -32,-15P -31,-15P -30,-15P -26,-"
        "15P -25,-15P -24,-15P -23,-15P -22,-15P -21,-15P -20,-15P -19,-15P -18,-15P -14,-15P -13,-15P -1"
        "2,-15P -11,-15P -10,-15P -9,-15P -8,-15P -7,-15P -6,-15P -2,-15P -1,-15P 0,-15P 1,-15P 2,-15P 3,"
        "-15P 4,-15P 5,-15P" },
    { 4, 0, 0, 0, 0, 0, 0, 0,
        "LineTo, PolylineTo, LineTo DASH OPAQUE",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P 10,0P 11,0P 12,0P 13,0P 14,0P 15,0P 16,0P 17,0"
        "P 18,0B 19,0B 20,0B 35,0P 36,0P 21,1B 22,1B 34,1P 37,1P 38,1P 23,2B 24,2P 33,2P 39,2P 40,2P 41,2"
        "B 25,3P 32,3P 42,3B 43,3B 26,4P 27,4P 32,4P 44,4B 45,4B 46,4B 28,5P 29,5P 31,5P 47,5P 48,5P 30,6"
        "P 49,6P 50,6P 51,6P 52,7P 53,7P 54,8P 55,8P 56,8P 57,9P 58,9P 59,10P" },
    { 5, 0, 0, 0, 0, 0, 0, 0,
        "Polyline, LineTo DASH (the Polyline uses up the pattern) OPAQUE",
        "0,0P 1,0P 20,0P 2,1B 3,1B 4,1B 21,1P 22,1P 34,1P 5,2B 6,2B 7,2B 23,2P 24,2P 33,2P 8,3P 9,3P 10,3"
        "P 25,3P 32,3P 11,4P 12,4P 13,4P 26,4P 27,4P 32,4P 14,5P 15,5P 16,5P 28,5P 29,5P 31,5P 17,6P 18,6"
        "P 19,6P 30,6P 20,7P 21,7P 22,7P 23,8P 24,8P 25,8P 26,9B 27,9B 28,9B 29,10B 30,10B 31,10B 32,11P "
        "33,11P 34,11P 35,12P 36,12P 37,12P 38,13P 39,13P 40,13P 41,14P 42,14P 43,14P 44,15P 45,15P 46,15"
        "P 47,16P 48,16P 49,16P 50,17B 51,17B 52,17B 53,18B 54,18B 55,18B 56,19P 57,19P 58,19P 59,20P" },
    { 6, 0, 0, 0, 0, 0, 0, 0,
        "Polygon DASH OPAQUE (one pattern)",
        "0,0P 1,0P 2,0P 3,0P 1,1B 4,1P 5,1P 6,1P 7,1P 8,1P 9,1P 10,1P 1,2B 11,2P 12,2P 13,2P 14,2P 15,2P "
        "16,2P 2,3B 17,3P 18,3B 19,3B 20,3B 21,3B 22,3B 23,3B 2,4B 24,4P 25,4P 26,4P 27,4P 28,4P 29,4P 30"
        ",4P 3,5P 31,5P 32,5P 33,5P 34,5P 35,5P 36,5P 3,6P 37,6P 38,6P 39,6P 40,6P 4,7P 39,7P 4,8P 38,8B "
        "5,9P 37,9B 5,10P 36,10B 6,11P 35,11B 6,12P 34,12B 7,13P 33,13B 7,14P 32,14P 8,15P 31,15P 9,16P 3"
        "0,16P 9,17P 29,17P 10,18P 28,18P 10,19P 27,19P 11,20P 26,20P 11,21P 25,21P 12,22P 24,22P 12,23B "
        "23,23P 13,24B 22,24P 13,25B 21,25P 14,26B 20,26P 14,27B 19,27P 15,28B 18,28P 15,29P 17,29P 16,30"
        "P" },
    { 7, 0, 0, 0, 0, 0, 0, 0,
        "LineTo, Polygon DASH OPAQUE (the polygon starts the pattern again)",
        "0,0P 1,0P 2,0P 3,0P 4,0P 5,0P 6,0P 7,0P 8,0P 9,0P 10,0P 11,0P 12,0P 1,1B 4,1P 5,1P 6,1P 7,1P 8,1"
        "P 9,1P 10,1P 1,2B 11,2P 12,2P 13,2P 14,2P 15,2P 16,2P 2,3B 17,3P 18,3B 19,3B 20,3B 21,3B 22,3B 2"
        "3,3B 2,4B 24,4P 25,4P 26,4P 27,4P 28,4P 29,4P 30,4P 3,5P 31,5P 32,5P 33,5P 34,5P 35,5P 36,5P 3,6"
        "P 37,6P 38,6P 39,6P 40,6P 4,7P 39,7P 4,8P 38,8B 5,9P 37,9B 5,10P 36,10B 6,11P 35,11B 6,12P 34,12"
        "B 7,13P 33,13B 7,14P 32,14P 8,15P 31,15P 9,16P 30,16P 9,17P 29,17P 10,18P 28,18P 10,19P 27,19P 1"
        "1,20P 26,20P 11,21P 25,21P 12,22P 24,22P 12,23B 23,23P 13,24B 22,24P 13,25B 21,25P 14,26B 20,26P"
        " 14,27B 19,27P 15,28B 18,28P 15,29P 17,29P 16,30P" },
};

static DWORD *g_bits;

static HPEN MakePen(int style)
{
    LOGBRUSH lb;
    DWORD user[2] = { 3, 1 };

    lb.lbStyle = BS_SOLID;
    lb.lbColor = PENCOLOR;
    lb.lbHatch = 0;
    switch (style)
    {
        case 0: return CreatePen(PS_DASH, 1, PENCOLOR);
        case 1: return CreatePen(PS_DOT, 1, PENCOLOR);
        case 2: return CreatePen(PS_DASHDOT, 1, PENCOLOR);
        case 3: return CreatePen(PS_DASHDOTDOT, 1, PENCOLOR);
        case 4: return ExtCreatePen(PS_COSMETIC | PS_ALTERNATE, 1, &lb, 0, NULL);
        default: return ExtCreatePen(PS_COSMETIC | PS_USERSTYLE, 1, &lb, 2, user);
    }
}

static void Describe(char *buf, size_t size)
{
    int x, y;
    size_t len = 0;

    buf[0] = 0;
    for (y = 0; y < DIM; y++)
    {
        for (x = 0; x < DIM; x++)
        {
            DWORD v = g_bits[y * DIM + x] & 0xFFFFFF;
            char c;
            int n;

            if (v == BACKGROUND)
                continue;
            c = (v == 0xC86432) ? 'P' : (v == 0x2040A0) ? 'B' : 'X';
            n = snprintf(buf + len, size - len, "%s%d,%d%c", len ? " " : "", x - AX, y - AY, c);
            if (n < 0 || (size_t)n >= size - len)
                return;
            len += n;
        }
    }
}

/* One dashed line in a DIB section of 16 bpp (5-5-5) or 8 bpp (a colour table with the three colours): a pen pixel and a gap
   pixel of the line, the gap in the background colour of the DC */
static void TestGapDepth(int bpp)
{
    struct
    {
        BITMAPINFOHEADER bmih;
        RGBQUAD colors[4];
    } bmi;
    HDC sdc = GetDC(NULL), dc;
    HBITMAP bm, oldbm;
    BYTE *bits = NULL;
    HPEN pen, oldpen;
    int x, y, stride;
    DWORD penpix, gappix, bkpix;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmih.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmih.biWidth = DIM;
    bmi.bmih.biHeight = -DIM;
    bmi.bmih.biPlanes = 1;
    bmi.bmih.biBitCount = bpp;
    if (bpp == 8)
    {
        bmi.bmih.biClrUsed = 4;
        bmi.colors[1].rgbRed = 248;     /* the pen */
        bmi.colors[2].rgbBlue = 248;    /* the background colour of the DC */
        bmi.colors[3].rgbGreen = 248;   /* the surface */
    }
    stride = ((DIM * bpp + 31) / 32) * 4;
    dc = CreateCompatibleDC(sdc);
    bm = CreateDIBSection(sdc, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    ok(dc != NULL && bm != NULL && bits != NULL, "%d bpp: no DIB section\n", bpp);
    if (!dc || !bm || !bits)
        goto Exit;
    oldbm = SelectObject(dc, bm);

    if (bpp == 8)
    {
        penpix = 1;
        gappix = 2;
        bkpix = 3;
        FillMemory(bits, stride * DIM, 3);
    }
    else
    {
        penpix = 0x7C00;
        gappix = 0x001F;
        bkpix = 0x03E0;
        for (y = 0; y < DIM; y++)
            for (x = 0; x < DIM; x++)
                ((WORD *)(bits + y * stride))[x] = (WORD)bkpix;
    }
    SetBkMode(dc, OPAQUE);
    SetBkColor(dc, RGB(0, 0, 248));
    SetROP2(dc, R2_COPYPEN);
    pen = CreatePen(PS_DASH, 1, RGB(248, 0, 0));
    oldpen = SelectObject(dc, pen);
    MoveToEx(dc, AX, AY, NULL);
    LineTo(dc, AX + 30, AY);
    GdiFlush();
    if (bpp == 8)
    {
        ok(bits[AY * stride + AX + 2] == penpix, "%d bpp: pen pixel %lx, expected %lx\n", bpp, (DWORD)bits[AY * stride + AX + 2], penpix);
        ok(bits[AY * stride + AX + 20] == gappix, "%d bpp: gap pixel %lx, expected %lx\n", bpp, (DWORD)bits[AY * stride + AX + 20], gappix);
        ok(bits[AY * stride + AX + 26] == penpix, "%d bpp: second dash pixel %lx, expected %lx\n", bpp, (DWORD)bits[AY * stride + AX + 26], penpix);
    }
    else
    {
        WORD *row = (WORD *)(bits + AY * stride);

        ok(row[AX + 2] == penpix, "%d bpp: pen pixel %x, expected %lx\n", bpp, row[AX + 2], penpix);
        ok(row[AX + 20] == gappix, "%d bpp: gap pixel %x, expected %lx\n", bpp, row[AX + 20], gappix);
        ok(row[AX + 26] == penpix, "%d bpp: second dash pixel %x, expected %lx\n", bpp, row[AX + 26], penpix);
    }
    SelectObject(dc, oldpen);
    DeleteObject(pen);
    SelectObject(dc, oldbm);
Exit:
    if (bm)
        DeleteObject(bm);
    if (dc)
        DeleteDC(dc);
    ReleaseDC(NULL, sdc);
}

START_TEST(LineDashGaps)
{
    HDC sdc = GetDC(NULL), dc;
    BITMAPINFO bmi;
    HBITMAP bm, oldbm;
    void *bits = NULL;
    HPEN pens[6];
    static char got[16384];
    size_t i;
    int k;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = DIM;
    bmi.bmiHeader.biHeight = -DIM;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    dc = CreateCompatibleDC(sdc);
    bm = CreateDIBSection(sdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    ok(dc != NULL && bm != NULL && bits != NULL, "no DIB section\n");
    if (!dc || !bm || !bits)
        return;
    g_bits = bits;
    oldbm = SelectObject(dc, bm);
    for (k = 0; k < 6; k++)
        pens[k] = MakePen(k);
    SetROP2(dc, R2_COPYPEN);
    SetBkColor(dc, BKCOLOR);

    for (i = 0; i < ARRAYSIZE(g_cases); i++)
    {
        const CASE *cs = &g_cases[i];
        HGDIOBJ oldpen = SelectObject(dc, pens[cs->style]);
        int j;

        for (j = 0; j < DIM * DIM; j++)
            g_bits[j] = BACKGROUND;
        SetBkMode(dc, cs->transparent ? TRANSPARENT : OPAQUE);
        switch (cs->kind)
        {
            case 0:
                MoveToEx(dc, AX, AY, NULL);
                LineTo(dc, AX + cs->a * cs->c, AY + cs->b * cs->c);
                break;
            case 1:
            {
                int x1 = AX + cs->a, y1 = AY + cs->b;

                MoveToEx(dc, AX, AY, NULL);
                LineTo(dc, x1, y1);
                if (cs->e)
                    MoveToEx(dc, x1, y1, NULL);
                LineTo(dc, x1 + cs->c, y1 + cs->d);
                break;
            }
            case 2:
            {
                POINT pts[4] = { { 20, 20 }, { 60, 25 }, { 80, 60 }, { 30, 70 } };

                Polyline(dc, pts, 4);
                break;
            }
            case 4:
            case 5:
            {
                POINT pts[3] = { { AX + 20, AY }, { AX + 30, AY + 6 }, { AX + 35, AY } };
                HGDIOBJ oldbrush = SelectObject(dc, GetStockObject(NULL_BRUSH));

                MoveToEx(dc, AX, AY, NULL);
                if (cs->kind == 4)
                {
                    /* the pattern goes on over LineTo, PolylineTo and LineTo */
                    LineTo(dc, AX + 13, AY);
                    PolylineTo(dc, pts, 3);
                    LineTo(dc, AX + 60, AY + 10);
                }
                else
                {
                    /* a Polyline does not move the current position, but uses up the pattern */
                    Polyline(dc, pts, 3);
                    LineTo(dc, AX + 60, AY + 20);
                }
                SelectObject(dc, oldbrush);
                break;
            }
            case 6:
            case 7:
            {
                POINT pts[3] = { { AX, AY }, { AX + 40, AY + 6 }, { AX + 16, AY + 30 } };
                HGDIOBJ oldbrush = SelectObject(dc, GetStockObject(NULL_BRUSH));

                if (cs->kind == 7)
                {
                    MoveToEx(dc, AX, AY, NULL);
                    LineTo(dc, AX + 13, AY);
                }
                Polygon(dc, pts, 3);
                SelectObject(dc, oldbrush);
                break;
            }
            default:
            {
                HGDIOBJ oldbrush = SelectObject(dc, GetStockObject(NULL_BRUSH));

                Rectangle(dc, 20, 20, 70, 50);
                SelectObject(dc, oldbrush);
                break;
            }
        }
        GdiFlush();
        SelectObject(dc, oldpen);
        Describe(got, sizeof(got));
        ok(strcmp(got, cs->expected) == 0, "%s:\nexpected %s\ngot      %s\n", cs->name, cs->expected, got);
    }

    /* A Rectangle with a solid fill: the outline of the dashed pen is one pixel inside the box on the right and bottom, the fill
       covers the inside only, so the gaps of the outline show the background colour (opaque mode: the background colour of the
       DC) and nothing of the fill */
    for (k = 0; k < 2; k++)
    {
        HGDIOBJ oldpen = SelectObject(dc, pens[0]);
        HBRUSH fill = CreateSolidBrush(FILLCOLOR);
        HGDIOBJ oldbrush = SelectObject(dc, fill);
        int j, nfill = 0;
        DWORD gapleft, gaptop;

        for (j = 0; j < DIM * DIM; j++)
            g_bits[j] = BACKGROUND;
        SetBkMode(dc, k ? TRANSPARENT : OPAQUE);
        Rectangle(dc, AX, AY, AX + 40, AY + 20);
        GdiFlush();
        for (j = 0; j < DIM * DIM; j++)
            if ((g_bits[j] & 0xFFFFFF) == FILLCOLORVALUE)
                nfill++;
        gapleft = g_bits[(AY + 5) * DIM + AX] & 0xFFFFFF;
        gaptop = g_bits[AY * DIM + AX + 18] & 0xFFFFFF;
        ok(nfill == 684, "%s: %d fill pixels, expected 684\n", k ? "TRANSPARENT" : "OPAQUE", nfill);
        ok(gapleft == (k ? BACKGROUND : 0x002040A0), "%s: left edge gap pixel %06lx\n", k ? "TRANSPARENT" : "OPAQUE", gapleft);
        ok(gaptop == (k ? BACKGROUND : 0x002040A0), "%s: top edge gap pixel %06lx\n", k ? "TRANSPARENT" : "OPAQUE", gaptop);
        ok((g_bits[(AY + 3) * DIM + AX + 1] & 0xFFFFFF) == FILLCOLORVALUE, "%s: inside pixel not filled\n", k ? "TRANSPARENT" : "OPAQUE");
        SelectObject(dc, oldbrush);
        DeleteObject(fill);
        SelectObject(dc, oldpen);
    }
    SetBkMode(dc, OPAQUE);

    /* The gaps are painted in the background colour at the other colour depths too */
    TestGapDepth(16);
    TestGapDepth(8);

    /* The raster operation applies to the gap pixels with the background colour (opaque mode) */
    {
        static const struct { int rop2; DWORD pen; DWORD gap; } rops[] =
        {
            { R2_COPYPEN, 0x00C86432, 0x002040A0 },
            { R2_XORPEN, BACKGROUND ^ 0x00C86432, BACKGROUND ^ 0x002040A0 },
            { R2_NOT, ~BACKGROUND & 0x00FFFFFF, ~BACKGROUND & 0x00FFFFFF },
        };
        HGDIOBJ oldpen = SelectObject(dc, pens[0]);

        SetBkMode(dc, OPAQUE);
        for (i = 0; i < ARRAYSIZE(rops); i++)
        {
            int j;

            for (j = 0; j < DIM * DIM; j++)
                g_bits[j] = BACKGROUND;
            SetROP2(dc, rops[i].rop2);
            MoveToEx(dc, AX, AY, NULL);
            LineTo(dc, AX + 30, AY);
            GdiFlush();
            ok((g_bits[AY * DIM + AX + 2] & 0x00FFFFFF) == rops[i].pen, "rop2 %d: pen pixel %08lx, expected %08lx\n",
               rops[i].rop2, (g_bits[AY * DIM + AX + 2] & 0x00FFFFFF), rops[i].pen);
            ok((g_bits[AY * DIM + AX + 20] & 0x00FFFFFF) == rops[i].gap, "rop2 %d: gap pixel %08lx, expected %08lx\n",
               rops[i].rop2, (g_bits[AY * DIM + AX + 20] & 0x00FFFFFF), rops[i].gap);
        }
        SetROP2(dc, R2_COPYPEN);
        SelectObject(dc, oldpen);
    }

    SelectObject(dc, GetStockObject(BLACK_PEN));
    for (k = 0; k < 6; k++)
        DeleteObject(pens[k]);
    SelectObject(dc, oldbm);
    DeleteObject(bm);
    DeleteDC(dc);
    ReleaseDC(NULL, sdc);
}
