/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Fills follow the smoothing mode of the graphics object
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The smoothing modes are documented as box filters over the samples of a pixel: 8 x 4 for HighQuality and AntiAlias,
 * 8 x 8 for mode 5, and no smoothing for None. A pixel that a shape covers in part takes that part of the colour, so the
 * coverage of all pixels together is the area of the shape, whatever the place of the samples is. Without smoothing a
 * pixel is painted or not. Four polygons, 24 ellipses and twelve curves are compared with what Windows 10 paints.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <objbase.h>
#include <gdiplus.h>
#include <math.h>

#define W 40
#define H 30
#define SMOOTH_8X8 ((SmoothingMode)5)

typedef struct
{
    const char *name;
    GpPointF points[4];
    INT count;
    double area;
    double tolerance;   /* In pixels: the samples decide about the outline */
} SHAPE;

static const SHAPE g_shapes[] =
{
    { "bar half a pixel wide", { { 5.25f, 3.0f }, { 5.75f, 3.0f }, { 5.75f, 23.0f }, { 5.25f, 23.0f } }, 4, 10.0, 0.3 },
    { "bar half a pixel high", { { 3.0f, 5.25f }, { 33.0f, 5.25f }, { 33.0f, 5.75f }, { 3.0f, 5.75f } }, 4, 15.0, 0.3 },
    { "thin triangle", { { 2.0f, 2.0f }, { 38.0f, 4.0f }, { 2.0f, 5.0f } }, 3, 54.0, 1.0 },
    { "triangle", { { 3.0f, 1.0f }, { 36.0f, 12.5f }, { 7.5f, 28.0f } }, 3, 419.625, 3.0 },
};

static DWORD *g_bits;
static HDC g_hdc;

static int Coverage(const DWORD *Pixels, BOOL UseDc, int Index)
{
    return UseDc ? 255 - (Pixels[Index] & 0xff) : Pixels[Index] >> 24;
}

static void TestShape(const SHAPE *Shape, SmoothingMode Mode, PixelOffsetMode Offset, BOOL UseDc)
{
    static DWORD Pixels[W * H];
    GpBitmap *Bitmap = NULL;
    GpGraphics *Graphics = NULL;
    GpSolidFill *Brush = NULL;
    GpPath *Path = NULL;
    double Sum = 0;
    int i, Partial = 0, Levels = Mode == SMOOTH_8X8 ? 64 : 32, OffLevel = 0;

    for (i = 0; i < W * H; i++)
    {
        Pixels[i] = 0;
        g_bits[i] = 0xffffff;
    }

    if (UseDc)
    {
        ok_int(GdipCreateFromHDC(g_hdc, &Graphics), Ok);
    }
    else
    {
        ok_int(GdipCreateBitmapFromScan0(W, H, W * 4, PixelFormat32bppARGB, (BYTE *)Pixels, &Bitmap), Ok);
        ok_int(GdipGetImageGraphicsContext((GpImage *)Bitmap, &Graphics), Ok);
    }
    ok_int(GdipCreateSolidFill(0xff000000, &Brush), Ok);
    ok_int(GdipCreatePath(FillModeAlternate, &Path), Ok);
    ok_int(GdipAddPathPolygon(Path, Shape->points, Shape->count), Ok);

    ok_int(GdipSetSmoothingMode(Graphics, Mode), Ok);
    ok_int(GdipSetPixelOffsetMode(Graphics, Offset), Ok);
    ok_int(GdipFillPath(Graphics, (GpBrush *)Brush, Path), Ok);

    GdipDeletePath(Path);
    GdipDeleteBrush((GpBrush *)Brush);
    GdipDeleteGraphics(Graphics);
    if (Bitmap)
        GdipDisposeImage((GpImage *)Bitmap);
    GdiFlush();

    for (i = 0; i < W * H; i++)
    {
        int Value = Coverage(UseDc ? g_bits : Pixels, UseDc, i);
        double Level = Value * Levels / 255.0;

        Sum += Value / 255.0;
        if (Value != 0 && Value != 255)
            Partial++;
        if (fabs(Level - floor(Level + 0.5)) > Levels / 255.0 + 0.001)
            OffLevel++;
    }

    if (Mode == SmoothingModeNone)
    {
        ok(Partial == 0, "%s, %s, offset %d, no smoothing: %d pixels painted in part\n",
           UseDc ? "DC" : "bitmap", Shape->name, Offset, Partial);
        return;
    }

    ok(Partial > 0, "%s, %s, mode %d, offset %d: no pixel painted in part\n",
       UseDc ? "DC" : "bitmap", Shape->name, Mode, Offset);
    ok(OffLevel == 0, "%s, %s, mode %d, offset %d: %d pixels are no multiple of 1/%d\n",
       UseDc ? "DC" : "bitmap", Shape->name, Mode, Offset, OffLevel, Levels);
    ok(fabs(Sum - Shape->area) <= Shape->tolerance, "%s, %s, mode %d, offset %d: %.2f pixels painted, expected %.2f\n",
       UseDc ? "DC" : "bitmap", Shape->name, Mode, Offset, Sum, Shape->area);
}

typedef struct
{
    SmoothingMode mode;
    PixelOffsetMode offset;
    int shape;              /* In g_drawn */
    int x, y;               /* Of the first pixel that is painted */
    const char *rows[14];   /* The coverage of the pixels, 00 to ff */
} PICTURE;

static const struct
{
    const char *name;
    GpPointF points[4];
    int count;
} g_drawn[] =
{
    { "thin triangle", { { 2.0f, 2.0f }, { 20.0f, 4.0f }, { 2.0f, 5.0f } }, 3 },
    { "triangle", { { 3.0f, 1.0f }, { 21.0f, 7.3f }, { 6.6f, 14.2f } }, 3 },
    { "small square", { { 5.4f, 5.4f }, { 5.65f, 5.4f }, { 5.65f, 5.65f }, { 5.4f, 5.65f } }, 4 },
    { "narrow bar", { { 5.25f, 3.0f }, { 5.75f, 3.0f }, { 5.75f, 6.0f }, { 5.25f, 6.0f } }, 4 },
};

/* What Windows 10 paints */
static const PICTURE g_pictures[] =
{
    {
        SmoothingModeAntiAlias, PixelOffsetModeNone, 0, 2, 2,
        {
            "20403000000000000000000000000000000000", "80ffffffffbfbf8f8060403000000000000000",
            "80ffffffffffffffffffffffffff8080504020", "40808080804040404020000000000000000000",
        }
    },
    {
        SmoothingModeAntiAlias, PixelOffsetModeNone, 1, 3, 1,
        {
            "18100000000000000000000000000000000000", "30ffaf58080000000000000000000000000000",
            "00effffff79f50000000000000000000000000", "009fffffffffffef9740000000000000000000",
            "0060ffffffffffffffffdf8f28000000000000", "0020ffffffffffffffffffffffd78020000000",
            "0000cfffffffffffffffffffffffffffcf6818", "00008fffffffffffffffffffffffffffe77008",
            "000048ffffffffffffffffffffffdf70080000", "000008f7ffffffffffffffffdf600000000000",
            "000000bfffffffffffffcf6000000000000000", "00000078ffffffffcf50000000000000000000",
            "00000030ffffbf480000000000000000000000", "00000000a74000000000000000000000000000",
        }
    },
    { SmoothingModeAntiAlias, PixelOffsetModeNone, 2, 6, 6, { "10" } },
    { SmoothingModeAntiAlias, PixelOffsetModeNone, 3, 5, 3, { "2020", "4040", "4040", "2020" } },
    {
        SmoothingModeAntiAlias, PixelOffsetModeHalf, 0, 2, 2,
        {
            "bfbf8f806040300000000000000000000000", "ffffffffffffffffffbfbf8f806040300000",
            "ffffffffdfbfbfbfbf808080806040404040",
        }
    },
    {
        SmoothingModeAntiAlias, PixelOffsetModeHalf, 1, 3, 1,
        {
            "876010000000000000000000000000000000", "8ffff7a75800000000000000000000000000",
            "48ffffffffef9f4800000000000000000000", "08f7ffffffffffffe7973000000000000000",
            "00bfffffffffffffffffffdf802800000000", "0078ffffffffffffffffffffffffd7702000",
            "0030ffffffffffffffffffffffffffffff70", "0000efffffffffffffffffffffffffaf3000",
            "00009fffffffffffffffffffff9f28000000", "000060ffffffffffffffff9f200000000000",
            "000020fffffffffff78f1800000000000000", "000000cfffffef8f18000000000000000000",
            "0000008fef80100000000000000000000000", "000000181000000000000000000000000000",
        }
    },
    { SmoothingModeAntiAlias, PixelOffsetModeHalf, 2, 5, 5, { "10" } },
    { SmoothingModeAntiAlias, PixelOffsetModeHalf, 3, 5, 3, { "80", "80", "80" } },
    {
        SMOOTH_8X8, PixelOffsetModeNone, 0, 2, 2,
        {
            "3054381c000000000000000000000000000000", "80ffffffffdfc3a78b7054381c000000000000",
            "80fffffffffffffffffffff7dfdf9f83502c10", "40807860604040282010000000000000000000",
        }
    },
    {
        SMOOTH_8X8, PixelOffsetModeNone, 1, 3, 1,
        {
            "201c0000000000000000000000000000000000", "2cffc364140000000000000000000000000000",
            "00e7fffffbb35c0c0000000000000000000000", "009ffffffffffff7a350040000000000000000",
            "005cffffffffffffffffeb9b40000000000000", "0018ffffffffffffffffffffffe38f30000000",
            "0000cfffffffffffffffffffffffffffdb8018", "000087ffffffffffffffffffffffffffdb6004",
            "000044ffffffffffffffffffffffcf60040000", "000008f7ffffffffffffffffcf500000000000",
            "000000b7ffffffffffffbf4c00000000000000", "00000074ffffffffbf40000000000000000000",
            "0000002cffffaf340000000000000000000000", "000000009b3000000000000000000000000000",
        }
    },
    { SMOOTH_8X8, PixelOffsetModeNone, 2, 6, 6, { "10" } },
    { SMOOTH_8X8, PixelOffsetModeNone, 3, 5, 3, { "2020", "4040", "4040", "2020" } },
    {
        SMOOTH_8X8, PixelOffsetModeHalf, 0, 2, 2,
        {
            "dfc3a78b7054381c00000000000000000000", "ffffffffffffffffffdfc3a78b7054381c00",
            "ffffe7dfcfbfb79f9f808068605040382020",
        }
    },
    {
        SMOOTH_8X8, PixelOffsetModeHalf, 1, 3, 1,
        {
            "977018000000000000000000000000000000", "87fffbbb640c000000000000000000000000",
            "44fffffffff7af5408000000000000000000", "08f7fffffffffffff39f4404000000000000",
            "00b7ffffffffffffffffffeb8f3c00000000", "0074ffffffffffffffffffffffffdf833000",
            "002cfffffffffffffffffffffffffffffb70", "0000e7fffffffffffffffffffffffb9f2400",
            "00009ffffffffffffffffffff78f1c000000", "00005cfffffffffffffff38f180000000000",
            "000018ffffffffffef801000000000000000", "000000cfffffe77c10000000000000000000",
            "00000087e770080000000000000000000000", "000000180800000000000000000000000000",
        }
    },
    { SMOOTH_8X8, PixelOffsetModeHalf, 2, 5, 5, { "10" } },
    { SMOOTH_8X8, PixelOffsetModeHalf, 3, 5, 3, { "80", "80", "80" } },
};

static int HexDigit(char c)
{
    return c <= '9' ? c - '0' : c - 'a' + 10;
}

static void TestPicture(const PICTURE *Picture, BOOL UseDc)
{
    static DWORD Pixels[W * H];
    GpBitmap *Bitmap = NULL;
    GpGraphics *Graphics = NULL;
    GpSolidFill *Brush = NULL;
    int x, y, Row, Column, Value, Expected, Wrong = 0, FirstX = 0, FirstY = 0, FirstValue = 0, FirstExpected = 0;

    for (x = 0; x < W * H; x++)
    {
        Pixels[x] = 0;
        g_bits[x] = 0xffffff;
    }

    if (UseDc)
    {
        ok_int(GdipCreateFromHDC(g_hdc, &Graphics), Ok);
    }
    else
    {
        ok_int(GdipCreateBitmapFromScan0(W, H, W * 4, PixelFormat32bppARGB, (BYTE *)Pixels, &Bitmap), Ok);
        ok_int(GdipGetImageGraphicsContext((GpImage *)Bitmap, &Graphics), Ok);
    }
    ok_int(GdipCreateSolidFill(0xff000000, &Brush), Ok);
    ok_int(GdipSetSmoothingMode(Graphics, Picture->mode), Ok);
    ok_int(GdipSetPixelOffsetMode(Graphics, Picture->offset), Ok);
    ok_int(GdipFillPolygon(Graphics, (GpBrush *)Brush, g_drawn[Picture->shape].points, g_drawn[Picture->shape].count,
                           FillModeAlternate), Ok);
    GdipDeleteBrush((GpBrush *)Brush);
    GdipDeleteGraphics(Graphics);
    if (Bitmap)
        GdipDisposeImage((GpImage *)Bitmap);
    GdiFlush();

    for (y = 0; y < H; y++)
    {
        for (x = 0; x < W; x++)
        {
            Row = y - Picture->y;
            Column = x - Picture->x;
            Expected = 0;
            if (Row >= 0 && Row < (int)_countof(Picture->rows) && Picture->rows[Row] &&
                Column >= 0 && Column < (int)strlen(Picture->rows[Row]) / 2)
            {
                Expected = HexDigit(Picture->rows[Row][Column * 2]) * 16 + HexDigit(Picture->rows[Row][Column * 2 + 1]);
            }

            Value = Coverage(UseDc ? g_bits : Pixels, UseDc, y * W + x);
            if (Value != Expected && !Wrong++)
            {
                FirstX = x;
                FirstY = y;
                FirstValue = Value;
                FirstExpected = Expected;
            }
        }
    }
    ok(Wrong == 0, "%s, %s, mode %d, offset %d: %d pixels differ, the first at %d,%d: %02x, expected %02x\n",
       UseDc ? "DC" : "bitmap", g_drawn[Picture->shape].name, Picture->mode, Picture->offset, Wrong, FirstX, FirstY,
       FirstValue, FirstExpected);
}

#define CURVE_BITMAP 640

typedef struct
{
    enum { CURVE_ELLIPSE, CURVE_S, CURVE_LOOP, CURVE_CORNER } kind;
    REAL x, y, w, h;
    SmoothingMode mode;
    INT sum;        /* Of the alpha of all pixels */
    DWORD hash;     /* FNV-1a over the alpha of all pixels */
} CURVE;

/* What Windows 10 fills with black on a transparent bitmap, with PixelOffsetModeHalf */
static const CURVE g_curves[] =
{
    { CURVE_ELLIPSE, 10.0f, 10.0f, 0.5f, 0.5f, SMOOTH_8X8, 32, 0x5d1b26a5 },
    { CURVE_ELLIPSE, 10.0f, 10.0f, 1.0f, 1.0f, SMOOTH_8X8, 128, 0x91bb7a45 },
    { CURVE_ELLIPSE, 10.0f, 10.0f, 2.0f, 2.0f, SMOOTH_8X8, 708, 0xaafca2e9 },
    { CURVE_ELLIPSE, 10.0f, 10.0f, 3.0f, 3.0f, SMOOTH_8X8, 1618, 0x3e13fdc3 },
    { CURVE_ELLIPSE, 10.0f, 10.0f, 5.0f, 5.0f, SMOOTH_8X8, 4931, 0xdfd50a06 },
    { CURVE_ELLIPSE, 10.0f, 10.0f, 7.0f, 7.0f, SMOOTH_8X8, 9503, 0x5f5a4bc4 },
    { CURVE_ELLIPSE, 10.0f, 10.0f, 8.0f, 8.0f, SMOOTH_8X8, 12516, 0x712814e1 },
    { CURVE_ELLIPSE, 10.0f, 10.0f, 12.0f, 12.0f, SMOOTH_8X8, 27968, 0x76df30b5 },
    { CURVE_ELLIPSE, 10.0f, 10.0f, 16.0f, 16.0f, SMOOTH_8X8, 50026, 0x14de70ab },
    { CURVE_ELLIPSE, 10.0f, 10.0f, 24.0f, 24.0f, SMOOTH_8X8, 114703, 0x13b2f024 },
    { CURVE_ELLIPSE, 10.0f, 10.0f, 40.0f, 40.0f, SMOOTH_8X8, 318260, 0x7e7b22b3 },
    { CURVE_ELLIPSE, 10.0f, 10.0f, 64.0f, 64.0f, SMOOTH_8X8, 815516, 0xfc58757b },
    { CURVE_ELLIPSE, 10.3f, 10.6f, 1.5f, 1.5f, SmoothingModeAntiAlias, 446, 0xc1f3e57b },
    { CURVE_ELLIPSE, 10.3f, 10.6f, 4.0f, 4.0f, SmoothingModeAntiAlias, 2917, 0xb5e49e46 },
    { CURVE_ELLIPSE, 10.3f, 10.6f, 9.0f, 9.0f, SmoothingModeAntiAlias, 15764, 0xa7d54ec1 },
    { CURVE_ELLIPSE, 10.3f, 10.6f, 14.0f, 14.0f, SmoothingModeAntiAlias, 38253, 0xd3153624 },
    { CURVE_ELLIPSE, 10.3f, 10.6f, 20.0f, 20.0f, SmoothingModeAntiAlias, 79037, 0xa4bed9b4 },
    { CURVE_ELLIPSE, 10.3f, 10.6f, 32.0f, 32.0f, SmoothingModeAntiAlias, 203844, 0xac3b0b39 },
    { CURVE_ELLIPSE, 10.3f, 10.6f, 56.0f, 56.0f, SmoothingModeAntiAlias, 624265, 0x435ea772 },
    { CURVE_ELLIPSE, 10.3f, 10.6f, 80.0f, 80.0f, SmoothingModeAntiAlias, 1277836, 0x86dbe81f },
    { CURVE_ELLIPSE, 12.0f, 11.0f, 4.0f, 3.0f, SMOOTH_8X8, 2152, 0x55248d85 },
    { CURVE_ELLIPSE, 12.0f, 11.0f, 12.0f, 9.0f, SMOOTH_8X8, 20982, 0x32a917ef },
    { CURVE_ELLIPSE, 12.0f, 11.0f, 33.0f, 21.0f, SMOOTH_8X8, 137818, 0x97734a15 },
    { CURVE_ELLIPSE, 12.0f, 11.0f, 60.0f, 40.0f, SMOOTH_8X8, 477508, 0xeb30bad9 },
    { CURVE_S, 12.0f, 11.0f, 4.0f, 3.0f, SMOOTH_8X8, 396, 0x273f4649 },
    { CURVE_S, 12.0f, 11.0f, 12.0f, 9.0f, SMOOTH_8X8, 3851, 0x9ecc9580 },
    { CURVE_S, 12.0f, 11.0f, 33.0f, 21.0f, SMOOTH_8X8, 25157, 0xc026583a },
    { CURVE_S, 12.0f, 11.0f, 60.0f, 40.0f, SMOOTH_8X8, 87969, 0x9d5a9270 },
    { CURVE_LOOP, 12.0f, 11.0f, 4.0f, 3.0f, SMOOTH_8X8, 682, 0x754b5d9b },
    { CURVE_LOOP, 12.0f, 11.0f, 12.0f, 9.0f, SMOOTH_8X8, 6224, 0x96c8eb9d },
    { CURVE_LOOP, 12.0f, 11.0f, 33.0f, 21.0f, SMOOTH_8X8, 40774, 0x98259c41 },
    { CURVE_LOOP, 12.0f, 11.0f, 60.0f, 40.0f, SMOOTH_8X8, 142107, 0x51e736b6 },
    { CURVE_CORNER, 12.0f, 11.0f, 4.0f, 3.0f, SMOOTH_8X8, 1287, 0x39efbcde },
    { CURVE_CORNER, 12.0f, 11.0f, 12.0f, 9.0f, SMOOTH_8X8, 12375, 0xd3327d6c },
    { CURVE_CORNER, 12.0f, 11.0f, 33.0f, 21.0f, SMOOTH_8X8, 79419, 0xfd02dad0 },
    { CURVE_CORNER, 12.0f, 11.0f, 60.0f, 40.0f, SMOOTH_8X8, 274794, 0xe82f5cc5 },
};

static void TestCurve(const CURVE *Curve, DWORD *Pixels)
{
    REAL x = Curve->x, y = Curve->y, w = Curve->w, h = Curve->h;
    GpBitmap *Bitmap = NULL;
    GpGraphics *Graphics = NULL;
    GpSolidFill *Brush = NULL;
    GpPath *Path = NULL;
    DWORD Hash = 2166136261u;
    INT i, Sum = 0;

    ZeroMemory(Pixels, CURVE_BITMAP * CURVE_BITMAP * sizeof(DWORD));
    ok_int(GdipCreateBitmapFromScan0(CURVE_BITMAP, CURVE_BITMAP, CURVE_BITMAP * 4, PixelFormat32bppARGB, (BYTE *)Pixels,
                                     &Bitmap), Ok);
    ok_int(GdipGetImageGraphicsContext((GpImage *)Bitmap, &Graphics), Ok);
    ok_int(GdipCreateSolidFill(0xff000000, &Brush), Ok);
    ok_int(GdipCreatePath(FillModeAlternate, &Path), Ok);
    GdipSetSmoothingMode(Graphics, Curve->mode);
    GdipSetPixelOffsetMode(Graphics, PixelOffsetModeHalf);
    switch (Curve->kind)
    {
    case CURVE_ELLIPSE:
        GdipAddPathEllipse(Path, x, y, w, h);
        break;
    case CURVE_S:
        GdipAddPathBezier(Path, x, y + h, x + w / 4, y, x + w * 4 / 5, y + h, x + w, y);
        break;
    case CURVE_LOOP:
        GdipAddPathBezier(Path, x, y + h, x + w * 3 / 2, y, x - w / 2, y, x + w, y + h);
        break;
    case CURVE_CORNER:
        GdipAddPathBezier(Path, x, y + h, x, y, x, y, x + w, y);
        break;
    }
    ok_int(GdipFillPath(Graphics, (GpBrush *)Brush, Path), Ok);
    GdipDeletePath(Path);
    GdipDeleteBrush((GpBrush *)Brush);
    GdipDeleteGraphics(Graphics);
    GdipDisposeImage((GpImage *)Bitmap);

    for (i = 0; i < CURVE_BITMAP * CURVE_BITMAP; i++)
    {
        Hash = (Hash ^ (Pixels[i] >> 24)) * 16777619u;
        Sum += Pixels[i] >> 24;
    }
    ok(Sum == Curve->sum && Hash == Curve->hash, "curve %d, %.1f x %.1f, mode %d: sum %d, hash 0x%08lx, expected %d, 0x%08lx\n",
       Curve->kind, w, h, Curve->mode, Sum, Hash, Curve->sum, Curve->hash);
}

START_TEST(FillSmoothing)
{
    DWORD *CurvePixels;
    static const SmoothingMode Modes[] = { SmoothingModeNone, SmoothingModeHighQuality, SmoothingModeAntiAlias, SMOOTH_8X8 };
    static const PixelOffsetMode Offsets[] = { PixelOffsetModeNone, PixelOffsetModeHalf };
    struct GdiplusStartupInput Input = { 1, NULL, FALSE, FALSE };
    BITMAPINFO Info = { { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB } };
    ULONG_PTR Token;
    HBITMAP hbm, hbmOld;
    int Shape, Mode, Offset, UseDc;

    ok_int(GdiplusStartup(&Token, &Input, NULL), Ok);
    g_hdc = CreateCompatibleDC(NULL);
    hbm = CreateDIBSection(g_hdc, &Info, DIB_RGB_COLORS, (void **)&g_bits, NULL, 0);
    ok(hbm != NULL, "No DIB section\n");
    if (hbm)
    {
        hbmOld = SelectObject(g_hdc, hbm);
        for (UseDc = 0; UseDc < 2; UseDc++)
            for (Shape = 0; Shape < _countof(g_pictures); Shape++)
                TestPicture(&g_pictures[Shape], UseDc);
        for (UseDc = 0; UseDc < 2; UseDc++)
            for (Mode = 0; Mode < _countof(Modes); Mode++)
                for (Offset = 0; Offset < _countof(Offsets); Offset++)
                    for (Shape = 0; Shape < _countof(g_shapes); Shape++)
                        TestShape(&g_shapes[Shape], Modes[Mode], Offsets[Offset], UseDc);
        SelectObject(g_hdc, hbmOld);
        DeleteObject(hbm);
    }
    DeleteDC(g_hdc);

    CurvePixels = malloc(CURVE_BITMAP * CURVE_BITMAP * sizeof(DWORD));
    ok(CurvePixels != NULL, "No memory\n");
    if (CurvePixels)
    {
        for (Shape = 0; Shape < _countof(g_curves); Shape++)
            TestCurve(&g_curves[Shape], CurvePixels);
        free(CurvePixels);
    }
    GdiplusShutdown(Token);
}
