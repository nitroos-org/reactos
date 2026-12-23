/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lines of width 1 with each of the 16 raster operations on DIB sections of 1, 4, 8, 16 (555 and 565),
 *              24 and 32 bits per pixel and on a compatible bitmap of a monochrome memory DC; the pixels a line
 *              writes lie inside the clip region and the surface
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Self-consistency only, nothing here is measured on Windows (on a palette surface the operation is applied to the stored
 * index and on a 16 bpp 555 surface to all 16 bits, bit 15 included, as BitBlt and PatBlt of this tree do). For every surface and every ROP2 code two things must
 * agree on the pixels that a copy line covers:
 *  - the line gives what PatBlt of one pixel gives with the equivalent ROP3 and a brush of the pen colour, and
 *  - it gives the documented arithmetic of the operation on the stored pixel values (the palette indices of a
 *    palette surface), where the pen value is what a copy line stores.
 * A second line gives the operation applied twice, and no other pixel changes. The second test draws lines that
 * start or end outside the bitmap, run along its first and last row and column, have negative coordinates, are
 * clipped by a region of several rectangles, or lie on a bitmap one pixel high; no pixel outside the clip region
 * changes, and the memory around the pixels of the DIB section (it is made on a section with guard bytes on both
 * sides, and the unused bytes at the end of a row) is not touched.
 */

#include "precomp.h"

#define PEN RGB(200, 100, 50)
#define GUARD 4096

typedef struct
{
    const char *name;
    int bpp;
    int kind;       /* 0: DIB section, 1: compatible bitmap of a monochrome memory DC */
    int b565;
    int bottomup;
} FMT;

static const FMT g_fmts[] =
{
    { "dib1", 1, 0, 0, 0 },
    { "dib4", 4, 0, 0, 0 },
    { "dib8", 8, 0, 0, 0 },
    { "dib8-bottom-up", 8, 0, 0, 1 },
    { "dib16-555", 16, 0, 0, 0 },
    { "dib16-565", 16, 0, 1, 0 },
    { "dib24", 24, 0, 0, 0 },
    { "dib32", 32, 0, 0, 0 },
    { "ddb1", 1, 1, 0, 0 },
    { "ddb1-createbitmap", 1, 2, 0, 0 },
};

static const DWORD g_rop3[16] =
{
    0x000042, 0x0500A9, 0x0A0329, 0x0F0001, 0x500325, 0x550009, 0x5A0049, 0x5F00E9,
    0xA000C9, 0xA50065, 0xAA0029, 0xAF0229, 0xF00021, 0xF50225, 0xFA0089, 0xFF0062
};

static const char *g_ropname[16] =
{
    "BLACK", "NOTMERGEPEN", "MASKNOTPEN", "NOTCOPYPEN", "MASKPENNOT", "NOT", "XORPEN", "NOTMASKPEN",
    "MASKPEN", "NOTXORPEN", "NOP", "MERGENOTPEN", "COPYPEN", "MERGEPENNOT", "MERGEPEN", "WHITE"
};

typedef struct
{
    const FMT *fmt;
    int w, h, stride;
    DWORD mask;         /* the bits of a pixel (32 bpp: the 24 bits of a colour) */
    HDC dc;
    HBITMAP bm, old;
    BYTE *bits;
    HANDLE hMap;
    BYTE *view;         /* the section, with GUARD bytes of 0xA5 before and after the pixels */
    int cbBits;
    HDC xdc;            /* DIB section that carries pixels to and from a compatible bitmap */
    HBITMAP xbm, xold;
    BYTE *xbits;
    int xstride;
} ENV;

typedef struct
{
    BITMAPINFOHEADER hdr;
    RGBQUAD pal[256];
} INFO;

static void InitInfo(INFO *bi, int w, int h, int bpp, int b565, int bottomup)
{
    int i;

    memset(bi, 0, sizeof(*bi));
    bi->hdr.biSize = sizeof(BITMAPINFOHEADER);
    bi->hdr.biWidth = w;
    bi->hdr.biHeight = bottomup ? h : -h;
    bi->hdr.biPlanes = 1;
    bi->hdr.biBitCount = bpp;
    bi->hdr.biCompression = BI_RGB;
    if (bpp == 16 && b565)
    {
        DWORD *m = (DWORD *)bi->pal;

        bi->hdr.biCompression = BI_BITFIELDS;
        m[0] = 0xF800;
        m[1] = 0x07E0;
        m[2] = 0x001F;
    }
    if (bpp == 1)
    {
        bi->pal[0].rgbRed = bi->pal[0].rgbGreen = bi->pal[0].rgbBlue = 0;
        bi->pal[1].rgbRed = bi->pal[1].rgbGreen = bi->pal[1].rgbBlue = 255;
        bi->hdr.biClrUsed = 2;
    }
    else if (bpp == 4)
    {
        static const BYTE vga[16][3] =
        {
            { 0, 0, 0 }, { 128, 0, 0 }, { 0, 128, 0 }, { 128, 128, 0 }, { 0, 0, 128 }, { 128, 0, 128 },
            { 0, 128, 128 }, { 192, 192, 192 }, { 128, 128, 128 }, { 255, 0, 0 }, { 0, 255, 0 }, { 255, 255, 0 },
            { 0, 0, 255 }, { 255, 0, 255 }, { 0, 255, 255 }, { 255, 255, 255 }
        };

        for (i = 0; i < 16; i++)
        {
            bi->pal[i].rgbRed = vga[i][0];
            bi->pal[i].rgbGreen = vga[i][1];
            bi->pal[i].rgbBlue = vga[i][2];
        }
        bi->hdr.biClrUsed = 16;
    }
    else if (bpp == 8)
    {
        for (i = 0; i < 256; i++)
        {
            bi->pal[i].rgbRed = (i & 7) * 36;
            bi->pal[i].rgbGreen = ((i >> 3) & 7) * 36;
            bi->pal[i].rgbBlue = ((i >> 6) & 3) * 85;
        }
        bi->hdr.biClrUsed = 256;
    }
}

static DWORD GetPx(const BYTE *bits, int stride, int bpp, int x, int y)
{
    const BYTE *row = bits + (size_t)y * stride;

    switch (bpp)
    {
        case 1: return (row[x >> 3] >> (7 - (x & 7))) & 1;
        case 4: return (x & 1) ? (row[x >> 1] & 0xF) : (row[x >> 1] >> 4);
        case 8: return row[x];
        case 16: return *(const WORD *)(row + x * 2);
        case 24: return row[x * 3] | (row[x * 3 + 1] << 8) | (row[x * 3 + 2] << 16);
        default: return *(const DWORD *)(row + x * 4) & 0xFFFFFF;
    }
}

static void PutPx(BYTE *bits, int stride, int bpp, int x, int y, DWORD v)
{
    BYTE *row = bits + (size_t)y * stride;

    switch (bpp)
    {
        case 1: row[x >> 3] = (row[x >> 3] & ~(0x80 >> (x & 7))) | ((v & 1) ? (0x80 >> (x & 7)) : 0); break;
        case 4:
            if (x & 1) row[x >> 1] = (row[x >> 1] & 0xF0) | (v & 0xF);
            else row[x >> 1] = (row[x >> 1] & 0x0F) | ((v & 0xF) << 4);
            break;
        case 8: row[x] = (BYTE)v; break;
        case 16: *(WORD *)(row + x * 2) = (WORD)v; break;
        case 24: row[x * 3] = (BYTE)v; row[x * 3 + 1] = (BYTE)(v >> 8); row[x * 3 + 2] = (BYTE)(v >> 16); break;
        default: *(DWORD *)(row + x * 4) = v & 0xFFFFFF; break;
    }
}

/* The row index of a line of the picture in the memory of the bitmap */
static int MemRow(const ENV *e, int y)
{
    return e->fmt->bottomup ? e->h - 1 - y : y;
}

static BOOL EnvCreate(ENV *e, const FMT *f, int w, int h)
{
    INFO bi;
    void *bits = NULL;
    int rowbytes, used;

    memset(e, 0, sizeof(*e));
    e->fmt = f;
    e->w = w;
    e->h = h;
    e->mask = (f->bpp >= 24) ? 0xFFFFFF : ((1u << f->bpp) - 1);
    e->stride = ((w * f->bpp + 31) / 32) * 4;
    e->dc = CreateCompatibleDC(NULL);
    if (!e->dc)
        return FALSE;
    if (f->kind == 0)
    {
        e->cbBits = e->stride * h;
        InitInfo(&bi, w, h, f->bpp, f->b565, f->bottomup);
        e->hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, GUARD + e->cbBits + GUARD, NULL);
        if (e->hMap)
        {
            e->view = MapViewOfFile(e->hMap, FILE_MAP_ALL_ACCESS, 0, 0, 0);
            if (e->view)
                memset(e->view, 0xA5, GUARD + e->cbBits + GUARD);
            e->bm = CreateDIBSection(e->dc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, e->hMap, GUARD);
        }
        if (!e->bm)
        {
            /* no caller section: no guard bytes */
            if (e->view)
                UnmapViewOfFile(e->view);
            if (e->hMap)
                CloseHandle(e->hMap);
            e->view = NULL;
            e->hMap = NULL;
            bits = NULL;
            e->bm = CreateDIBSection(e->dc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
        }
        if (!e->bm || !bits)
            return FALSE;
        e->bits = bits;
        e->old = SelectObject(e->dc, e->bm);
        /* the bytes of a row that no pixel uses */
        rowbytes = (w * f->bpp + 7) / 8;
        used = rowbytes;
        (void)used;
    }
    else
    {
        HDC dc2;
        BITMAP bmi;

        e->bm = (f->kind == 2) ? CreateBitmap(w, h, 1, 1, NULL) : CreateCompatibleBitmap(e->dc, w, h);
        if (!e->bm)
            return FALSE;
        e->old = SelectObject(e->dc, e->bm);
        memset(&bmi, 0, sizeof(bmi));
        GetObjectW(e->bm, sizeof(bmi), &bmi);
        if (bmi.bmBitsPixel * bmi.bmPlanes != 1)
        {
            trace("%s: the bitmap has %d bits per pixel, %d planes: not a monochrome bitmap\n", f->name, bmi.bmBitsPixel,
                  bmi.bmPlanes);
            return FALSE;
        }
        dc2 = CreateCompatibleDC(NULL);
        e->xdc = dc2;
        e->xstride = e->stride;
        InitInfo(&bi, w, h, 1, 0, 0);
        e->xbm = CreateDIBSection(dc2, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
        if (!e->xbm || !bits)
            return FALSE;
        e->xbits = bits;
        e->xold = SelectObject(dc2, e->xbm);
    }
    return TRUE;
}

static void EnvDestroy(ENV *e)
{
    if (e->dc)
    {
        if (e->old)
            SelectObject(e->dc, e->old);
        DeleteDC(e->dc);
    }
    if (e->bm)
        DeleteObject(e->bm);
    if (e->xdc)
    {
        SelectObject(e->xdc, e->xold);
        DeleteDC(e->xdc);
    }
    if (e->xbm)
        DeleteObject(e->xbm);
    if (e->view)
        UnmapViewOfFile(e->view);
    if (e->hMap)
        CloseHandle(e->hMap);
}

/* the pixel values (0 .. mask) of the whole surface, row by row of the picture */
static void EnvWrite(ENV *e, const DWORD *px)
{
    int x, y;

    if (e->fmt->kind == 0)
    {
        for (y = 0; y < e->h; y++)
            for (x = 0; x < e->w; x++)
                PutPx(e->bits, e->stride, e->fmt->bpp, x, MemRow(e, y), px[y * e->w + x]);
        GdiFlush();
    }
    else
    {
        for (y = 0; y < e->h; y++)
            for (x = 0; x < e->w; x++)
                PutPx(e->xbits, e->xstride, 1, x, y, px[y * e->w + x]);
        GdiFlush();
        {
            /* the background is put in whole: not through the clip region that the line is drawn with */
            HRGN saved = CreateRectRgn(0, 0, 0, 0);
            int had = GetClipRgn(e->dc, saved);

            SelectClipRgn(e->dc, NULL);
            BitBlt(e->dc, 0, 0, e->w, e->h, e->xdc, 0, 0, SRCCOPY);
            if (had == 1)
                SelectClipRgn(e->dc, saved);
            DeleteObject(saved);
        }
    }
}

static void EnvRead(ENV *e, DWORD *px)
{
    int x, y;

    if (e->fmt->kind == 0)
    {
        GdiFlush();
        for (y = 0; y < e->h; y++)
            for (x = 0; x < e->w; x++)
                px[y * e->w + x] = GetPx(e->bits, e->stride, e->fmt->bpp, x, MemRow(e, y));
    }
    else
    {
        {
            HRGN saved = CreateRectRgn(0, 0, 0, 0);
            int had = GetClipRgn(e->dc, saved);

            SelectClipRgn(e->dc, NULL);
            BitBlt(e->xdc, 0, 0, e->w, e->h, e->dc, 0, 0, SRCCOPY);
            if (had == 1)
                SelectClipRgn(e->dc, saved);
            DeleteObject(saved);
        }
        GdiFlush();
        for (y = 0; y < e->h; y++)
            for (x = 0; x < e->w; x++)
                px[y * e->w + x] = GetPx(e->xbits, e->xstride, 1, x, y);
    }
}

/* Is the memory around and between the pixels as it was made? */
static int GuardBad(const ENV *e)
{
    int i, bad = 0, rowbytes = (e->w * e->fmt->bpp + 7) / 8, y;

    if (!e->view)
        return 0;
    for (i = 0; i < GUARD; i++)
    {
        if (e->view[i] != 0xA5)
            bad++;
        if (e->view[GUARD + e->cbBits + i] != 0xA5)
            bad++;
    }
    for (y = 0; y < e->h; y++)
        for (i = rowbytes; i < e->stride; i++)
            if (e->view[GUARD + y * e->stride + i] != 0xA5)
                bad++;
    return bad;
}

static DWORD Rop2(int rop, DWORD p, DWORD d, DWORD m)
{
    DWORD r;

    switch (rop)
    {
        case R2_BLACK: r = 0; break;
        case R2_NOTMERGEPEN: r = ~(d | p); break;
        case R2_MASKNOTPEN: r = d & ~p; break;
        case R2_NOTCOPYPEN: r = ~p; break;
        case R2_MASKPENNOT: r = p & ~d; break;
        case R2_NOT: r = ~d; break;
        case R2_XORPEN: r = d ^ p; break;
        case R2_NOTMASKPEN: r = ~(d & p); break;
        case R2_MASKPEN: r = d & p; break;
        case R2_NOTXORPEN: r = ~(d ^ p); break;
        case R2_NOP: r = d; break;
        case R2_MERGENOTPEN: r = d | ~p; break;
        case R2_COPYPEN: r = p; break;
        case R2_MERGEPENNOT: r = p | ~d; break;
        case R2_MERGEPEN: r = d | p; break;
        default: r = ~0u; break;
    }
    return r & m;
}

/* ---------------------------------------------------------------------------------------------------------- */

typedef struct { int x1, y1, x2, y2; } SEG;

enum { P_HLINE, P_VLINE, P_DIAG, P_DIAG2, P_POLY, P_RECT, P_COUNT };
static const char *g_primname[P_COUNT] = { "hline", "vline", "diag", "diag2", "polyline", "rectangle" };

static void DrawPrim(HDC dc, int prim)
{
    /* inside a bitmap of 45 x 30; a polyline without two segments in one place */
    static const POINT pt[4] = { { 3, 26 }, { 14, 4 }, { 28, 21 }, { 42, 3 } };

    switch (prim)
    {
        case P_HLINE: MoveToEx(dc, 2, 9, NULL); LineTo(dc, 42, 9); break;
        case P_VLINE: MoveToEx(dc, 21, 2, NULL); LineTo(dc, 21, 28); break;
        case P_DIAG: MoveToEx(dc, 3, 3, NULL); LineTo(dc, 41, 27); break;
        case P_DIAG2: MoveToEx(dc, 43, 4, NULL); LineTo(dc, 4, 28); break;
        case P_POLY: Polyline(dc, pt, 4); break;
        case P_RECT:
        {
            HGDIOBJ old = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Rectangle(dc, 6, 5, 38, 24);
            SelectObject(dc, old);
            break;
        }
    }
}

static void DrawSegs(HDC dc, const SEG *s, int n)
{
    int i;

    for (i = 0; i < n; i++)
    {
        MoveToEx(dc, s[i].x1, s[i].y1, NULL);
        LineTo(dc, s[i].x2, s[i].y2);
    }
}

typedef struct
{
    const char *name;
    int nseg;
    SEG seg[4];
    int clip;       /* 1: the region of several rectangles */
    int minh;       /* only for a bitmap that is at least this high; 0: any */
    int onlyh1;     /* only for the bitmap one pixel high */
} CASE;

#define BW 45
#define BH 30

static const CASE g_cases[] =
{
    { "starts outside, diagonal", 1, { { -30, -20, 60, 40 } }, 0, 2, 0 },
    { "ends outside, diagonal", 1, { { 5, 3, 90, 60 } }, 0, 2, 0 },
    { "both ends outside, shallow", 1, { { -20, 12, 70, 17 } }, 0, 2, 0 },
    { "both ends outside, steep", 1, { { 14, -25, 31, 60 } }, 0, 2, 0 },
    { "horizontal across", 1, { { -10, 7, 100, 7 } }, 0, 8, 0 },
    { "vertical across", 1, { { 12, -9, 12, 80 } }, 0, 2, 0 },
    { "first row", 1, { { -5, 0, 60, 0 } }, 0, 0, 0 },
    { "last row", 1, { { -5, BH - 1, 60, BH - 1 } }, 0, 2, 0 },
    { "first column", 1, { { 0, -5, 0, 50 } }, 0, 2, 0 },
    { "last column", 1, { { BW - 1, -5, BW - 1, 50 } }, 0, 2, 0 },
    { "last row and column, then the diagonal", 3, { { 0, BH - 1, BW - 1, BH - 1 }, { BW - 1, BH - 1, BW - 1, 0 }, { BW - 1, 0, 0, BH - 1 } }, 0, 2, 0 },
    { "all negative", 1, { { -40, -30, -5, -3 } }, 0, 0, 0 },
    { "below and right of the bitmap", 1, { { BW + 3, 0, BW + 40, 60 } }, 0, 0, 0 },
    { "negative start, inside end", 1, { { -17, -11, 20, 15 } }, 0, 2, 0 },
    { "clip region, diagonal", 1, { { -4, -3, 50, 34 } }, 1, 2, 0 },
    { "clip region, rows", 3, { { 0, 4, 44, 4 }, { 0, 10, 44, 10 }, { 0, 22, 44, 22 } }, 1, 2, 0 },
    { "clip region, columns", 3, { { 5, 0, 5, 29 }, { 22, 0, 22, 29 }, { 31, 0, 31, 29 } }, 1, 2, 0 },
    { "one pixel high, along", 1, { { -5, 0, 60, 0 } }, 0, 0, 1 },
    { "one pixel high, diagonal", 1, { { -5, -5, 60, 5 } }, 0, 0, 1 },
    { "one pixel high, steep through", 1, { { 10, -4, 12, 5 } }, 0, 0, 1 },
    { "one pixel high, one row below", 1, { { 0, 1, 40, 1 } }, 0, 0, 1 },
};

/* The three rectangles of the clip region of the cases */
static HRGN MakeClip(void)
{
    HRGN r = CreateRectRgn(3, 2, 15, 12);
    HRGN a = CreateRectRgn(20, 5, 31, 25);
    HRGN b = CreateRectRgn(10, 18, 40, 28);

    CombineRgn(r, r, a, RGN_OR);
    CombineRgn(r, r, b, RGN_OR);
    DeleteObject(a);
    DeleteObject(b);
    return r;
}

static void FillNoise(const ENV *e, DWORD *bg, DWORD seed)
{
    int i;

    for (i = 0; i < e->w * e->h; i++)
    {
        seed = seed * 1103515245u + 12345u;
        bg[i] = (seed >> 7) & e->mask;
    }
}

/* the pixels a copy line covers, and the value it stores */
static int CoverMask(ENV *e, void (*draw)(HDC, void *), void *arg, DWORD *bg, BYTE *cover, DWORD *pen, HRGN clip)
{
    static DWORD zero[BW * BH], one[BW * BH], a0[BW * BH], a1[BW * BH];
    int i, n = 0, have = 0, bad = 0;

    for (i = 0; i < e->w * e->h; i++)
    {
        zero[i] = 0;
        one[i] = e->mask;
    }
    SelectClipRgn(e->dc, clip);
    SetROP2(e->dc, R2_COPYPEN);
    EnvWrite(e, zero);
    draw(e->dc, arg);
    EnvRead(e, a0);
    EnvWrite(e, one);
    draw(e->dc, arg);
    EnvRead(e, a1);
    SelectClipRgn(e->dc, NULL);
    for (i = 0; i < e->w * e->h; i++)
    {
        cover[i] = (a0[i] != zero[i]) || (a1[i] != one[i]);
        if (cover[i])
        {
            n++;
            if (!have)
            {
                *pen = a0[i];
                have = 1;
            }
            else if (a0[i] != *pen || a1[i] != *pen)
            {
                bad++;
            }
        }
    }
    (void)bg;
    return bad ? -bad : n;
}

typedef struct { int prim; int style; } PRIMARG;
typedef struct { const SEG *seg; int n; } SEGARG;

static void DrawPrimCb(HDC dc, void *arg)
{
    DrawPrim(dc, ((PRIMARG *)arg)->prim);
}

static void DrawSegsCb(HDC dc, void *arg)
{
    DrawSegs(dc, ((SEGARG *)arg)->seg, ((SEGARG *)arg)->n);
}

/* What one rop does on one surface: the line, PatBlt of the covered pixels, the arithmetic, a second line */
static void CheckRop(ENV *e, void (*draw)(HDC, void *), void *arg, const char *what, const BYTE *cover, DWORD pen,
                     const DWORD *bg, HRGN clip, int rop, int *pBadPat, int *pBadArith, int *pBad2, int *pStray)
{
    static DWORD a1[BW * BH], a2[BW * BH], b[BW * BH];
    int i, x, y;
    HBRUSH hb = CreateSolidBrush(PEN), hold;

    *pBadPat = *pBadArith = *pBad2 = *pStray = 0;
    SelectClipRgn(e->dc, clip);
    SetROP2(e->dc, rop);
    EnvWrite(e, bg);
    draw(e->dc, arg);
    EnvRead(e, a1);
    draw(e->dc, arg);
    EnvRead(e, a2);

    /* the same pixels by PatBlt */
    EnvWrite(e, bg);
    hold = SelectObject(e->dc, hb);
    for (y = 0; y < e->h; y++)
        for (x = 0; x < e->w; x++)
            if (cover[y * e->w + x])
                PatBlt(e->dc, x, y, 1, 1, g_rop3[rop - 1]);
    SelectObject(e->dc, hold);
    SelectClipRgn(e->dc, NULL);
    EnvRead(e, b);

    for (i = 0; i < e->w * e->h; i++)
    {
        DWORD d = bg[i];

        if (cover[i])
        {
            DWORD want = Rop2(rop, pen, d, e->mask);

            if (a1[i] != b[i])
                (*pBadPat)++;
            if (a1[i] != want)
                (*pBadArith)++;
            if (a2[i] != Rop2(rop, pen, want, e->mask))
                (*pBad2)++;
        }
        else if (a1[i] != d || a2[i] != d)
        {
            (*pStray)++;
        }
    }
    DeleteObject(hb);
    (void)what;
}

static int g_cells, g_cellsBad;

static void RunTableFormat(const FMT *f)
{
    static DWORD bg[BW * BH];
    static BYTE cover[BW * BH];
    ENV e;
    int style, prim, rop;
    int sumPat[16] = { 0 }, sumArith[16] = { 0 };

    if (!EnvCreate(&e, f, BW, BH))
    {
        skip("%s: no surface\n", f->name);
        EnvDestroy(&e);
        return;
    }
    FillNoise(&e, bg, 12345);
    for (style = 0; style < 2; style++)
    {
        HPEN hp = CreatePen(style ? PS_DASH : PS_SOLID, 1, PEN), op = SelectObject(e.dc, hp);

        /* With the opaque background mode the gaps of a dashed pen are painted with the background colour; only
           the dashes are examined here */
        SetBkMode(e.dc, TRANSPARENT);
        for (prim = 0; prim < P_COUNT; prim++)
        {
            PRIMARG pa = { prim, style };
            DWORD pen = 0;
            int n = CoverMask(&e, DrawPrimCb, &pa, bg, cover, &pen, NULL);

            ok(n > 10, "%s %s %s: a copy line covers %d pixels (negative: pixels with another value)\n", f->name,
               g_primname[prim], style ? "dashed" : "solid", n);
            if (n <= 10)
                continue;
            for (rop = 1; rop <= 16; rop++)
            {
                int bp, ba, b2, st;

                CheckRop(&e, DrawPrimCb, &pa, g_primname[prim], cover, pen, bg, NULL, rop, &bp, &ba, &b2, &st);
                g_cells++;
                if (bp || ba || b2 || st)
                    g_cellsBad++;
                sumPat[rop - 1] += bp;
                sumArith[rop - 1] += ba;
                ok(bp == 0, "%s %s %s %s: %d of %d pixels differ from PatBlt of the pixel (pen value %lx)\n", f->name,
                   g_primname[prim], style ? "dashed" : "solid", g_ropname[rop - 1], bp, n, pen);
                ok(ba == 0, "%s %s %s %s: %d of %d pixels differ from the arithmetic of the operation (pen value %lx)\n", f->name,
                   g_primname[prim], style ? "dashed" : "solid", g_ropname[rop - 1], ba, n, pen);
                ok(b2 == 0, "%s %s %s %s: %d pixels wrong after a second line\n", f->name, g_primname[prim],
                   style ? "dashed" : "solid", g_ropname[rop - 1], b2);
                ok(st == 0, "%s %s %s %s: %d pixels changed outside the line\n", f->name, g_primname[prim],
                   style ? "dashed" : "solid", g_ropname[rop - 1], st);
            }
        }
        SetBkMode(e.dc, OPAQUE);
        SelectObject(e.dc, op);
        DeleteObject(hp);
    }
    ok(GuardBad(&e) == 0, "%s: %d bytes around or between the pixels of the surface changed\n", f->name, GuardBad(&e));
    EnvDestroy(&e);
}

static void RunBoundsFormat(const FMT *f, int h)
{
    static DWORD bg[BW * BH];
    static BYTE cover[BW * BH];
    ENV e;
    HRGN clip = NULL;
    UINT c;
    int rop;

    if (!EnvCreate(&e, f, BW, h))
    {
        skip("%s: no surface\n", f->name);
        EnvDestroy(&e);
        return;
    }
    FillNoise(&e, bg, 777 + h);
    clip = MakeClip();
    {
        HPEN hp = CreatePen(PS_SOLID, 1, PEN), op = SelectObject(e.dc, hp);

        for (c = 0; c < ARRAY_SIZE(g_cases); c++)
        {
            const CASE *cs = &g_cases[c];
            SEGARG sa;
            DWORD pen = 0;
            int n, i;

            if ((cs->onlyh1 && h != 1) || (!cs->onlyh1 && h < cs->minh) || (cs->clip && h == 1))
                continue;
            if (!cs->onlyh1 && h == 1 && cs->minh)
                continue;
            sa.seg = cs->seg;
            sa.n = cs->nseg;
            n = CoverMask(&e, DrawSegsCb, &sa, bg, cover, &pen, cs->clip ? clip : NULL);
            ok(n >= 0, "%s h=%d %s: the copy line stores different values (%d pixels)\n", f->name, h, cs->name, -n);
            if (n < 0)
                continue;
            /* every covered pixel is in the clip region (it is in the surface: the array is) */
            for (i = 0; i < BW * h; i++)
            {
                if (cover[i] && cs->clip && !PtInRegion(clip, i % BW, i / BW))
                {
                    ok(0, "%s h=%d %s: pixel %d,%d outside the clip region was written\n", f->name, h, cs->name,
                       i % BW, i / BW);
                    break;
                }
            }
            if (!strncmp(cs->name, "all negative", 12) || !strncmp(cs->name, "below and right", 15) ||
                !strncmp(cs->name, "one pixel high, one row below", 29))
                ok(n == 0, "%s h=%d %s: a line outside the bitmap covers %d pixels\n", f->name, h, cs->name, n);
            else
                ok(n > 0, "%s h=%d %s: a line that crosses the bitmap covers no pixel\n", f->name, h, cs->name);
            for (rop = 1; rop <= 16; rop++)
            {
                int bp, ba, b2, st;

                CheckRop(&e, DrawSegsCb, &sa, cs->name, cover, pen, bg, cs->clip ? clip : NULL, rop, &bp, &ba, &b2, &st);
                g_cells++;
                if (bp || ba || b2 || st)
                    g_cellsBad++;
                ok(bp == 0 && ba == 0 && b2 == 0 && st == 0,
                   "%s h=%d %s %s: %d differ from PatBlt, %d from the arithmetic, %d wrong after a second line, %d changed outside (of %d)\n",
                   f->name, h, cs->name, g_ropname[rop - 1], bp, ba, b2, st, n);
            }
        }
        SetBkMode(e.dc, OPAQUE);
        SelectObject(e.dc, op);
        DeleteObject(hp);
    }
    ok(GuardBad(&e) == 0, "%s h=%d: %d bytes around or between the pixels of the surface changed\n", f->name, h,
       GuardBad(&e));
    DeleteObject(clip);
    EnvDestroy(&e);
}

START_TEST(LineRop2Formats)
{
    UINT i;

    for (i = 0; i < ARRAY_SIZE(g_fmts); i++)
        RunTableFormat(&g_fmts[i]);
    for (i = 0; i < ARRAY_SIZE(g_fmts); i++)
    {
        RunBoundsFormat(&g_fmts[i], BH);
        RunBoundsFormat(&g_fmts[i], 1);
    }
    trace("LineRop2Formats: %d cells, %d with a difference\n", g_cells, g_cellsBad);
}
