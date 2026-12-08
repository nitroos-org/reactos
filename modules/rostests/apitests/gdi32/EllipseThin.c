/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The outline of Ellipse(0, 0, w, h) with a one pixel pen and a hollow brush: the pixels of circles
 *              of 8 to 256 pixels and of some wider and flatter boxes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@e2b.dev>
 *
 * The expected rows are measured values: white pen, NULL_BRUSH, black 32 bpp DIB of exactly the size of the box.
 * A row is the list of the runs "first-end" of the pixels that are set (end excluded). The larger shapes are
 * checked by the number of the pixels and a hash of them (FNV-1a over (y << 16) | x of the set pixels in raster order).
 */

#include "precomp.h"

static const char *const g_e100o[] =
{
    "44-56",
    "37-44 56-63",
    "33-37 63-67",
    "30-33 67-70",
    "28-30 70-72",
    "25-28 72-75",
    "23-25 75-77",
    "21-23 77-79",
    "20-21 79-80",
    "18-20 80-82",
    "17-18 82-83",
    "15-17 83-85",
    "14-15 85-86",
    "13-14 86-87",
    "12-13 87-88",
    "11-12 88-89",
    "10-11 89-90",
    "9-10 90-91",
    "8-9 91-92",
    "7-8 92-93",
    "7-8 92-93",
    "6-7 93-94",
    "5-6 94-95",
    "5-6 94-95",
    "4-5 95-96",
    "4-5 95-96",
    "3-4 96-97",
    "3-4 96-97",
    "2-3 97-98",
    "2-3 97-98",
    "2-3 97-98",
    "1-2 98-99",
    "1-2 98-99",
    "1-2 98-99",
    "1-2 98-99",
    "1-2 98-99",
    "0-1 99-100",
    "0-1 99-100",
    "0-1 99-100",
    "0-1 99-100",
    "0-1 99-100",
    "0-1 99-100",
    "0-1 99-100",
    "0-1 99-100",
    "1-2 98-99",
    "1-2 98-99",
    "1-2 98-99",
    "1-2 98-99",
    "1-2 98-99",
    "2-3 97-98",
    "2-3 97-98",
    "2-3 97-98",
    "3-4 96-97",
    "3-4 96-97",
    "4-5 95-96",
    "4-5 95-96",
    "5-6 94-95",
    "5-6 94-95",
    "6-7 93-94",
    "7-8 92-93",
    "7-8 92-93",
    "8-9 91-92",
    "9-10 90-91",
    "10-11 89-90",
    "11-12 88-89",
    "12-13 87-88",
    "13-14 86-87",
    "14-15 85-86",
    "15-17 83-85",
    "17-18 82-83",
    "18-20 80-82",
    "20-21 79-80",
    "21-23 77-79",
    "23-25 75-77",
    "25-28 72-75",
    "28-30 70-72",
    "30-33 67-70",
    "33-37 63-67",
    "37-44 56-63",
    "44-56",
};
static const char *const g_c8[] =
{
    "3-5",
    "1-3 5-7",
    "1-2 6-7",
    "0-1 7-8",
    "0-1 7-8",
    "1-2 6-7",
    "1-3 5-7",
    "3-5",
};
static const char *const g_c12[] =
{
    "5-7",
    "2-5 7-10",
    "1-2 10-11",
    "1-2 10-11",
    "1-2 10-11",
    "0-1 11-12",
    "0-1 11-12",
    "1-2 10-11",
    "1-2 10-11",
    "1-2 10-11",
    "2-5 7-10",
    "5-7",
};
static const char *const g_c16[] =
{
    "5-11",
    "4-5 11-12",
    "2-4 12-14",
    "2-3 13-14",
    "1-2 14-15",
    "0-1 15-16",
    "0-1 15-16",
    "0-1 15-16",
    "0-1 15-16",
    "0-1 15-16",
    "0-1 15-16",
    "1-2 14-15",
    "2-3 13-14",
    "2-4 12-14",
    "4-5 11-12",
    "5-11",
};
static const char *const g_c24[] =
{
    "10-14",
    "7-10 14-17",
    "5-7 17-19",
    "4-5 19-20",
    "3-4 20-21",
    "2-3 21-22",
    "2-3 21-22",
    "1-2 22-23",
    "1-2 22-23",
    "0-1 23-24",
    "0-1 23-24",
    "0-1 23-24",
    "0-1 23-24",
    "0-1 23-24",
    "0-1 23-24",
    "1-2 22-23",
    "1-2 22-23",
    "2-3 21-22",
    "2-3 21-22",
    "3-4 20-21",
    "4-5 19-20",
    "5-7 17-19",
    "7-10 14-17",
    "10-14",
};
static const char *const g_c32[] =
{
    "14-18",
    "10-14 18-22",
    "8-10 22-24",
    "7-8 24-25",
    "5-7 25-27",
    "4-5 27-28",
    "4-5 27-28",
    "3-4 28-29",
    "2-3 29-30",
    "2-3 29-30",
    "1-2 30-31",
    "1-2 30-31",
    "1-2 30-31",
    "0-1 31-32",
    "0-1 31-32",
    "0-1 31-32",
    "0-1 31-32",
    "0-1 31-32",
    "0-1 31-32",
    "1-2 30-31",
    "1-2 30-31",
    "1-2 30-31",
    "2-3 29-30",
    "2-3 29-30",
    "3-4 28-29",
    "4-5 27-28",
    "4-5 27-28",
    "5-7 25-27",
    "7-8 24-25",
    "8-10 22-24",
    "10-14 18-22",
    "14-18",
};
static const char *const g_c48[] =
{
    "22-26",
    "17-22 26-31",
    "14-17 31-34",
    "12-14 34-36",
    "11-12 36-37",
    "9-11 37-39",
    "8-9 39-40",
    "7-8 40-41",
    "6-7 41-42",
    "5-6 42-43",
    "5-6 42-43",
    "4-5 43-44",
    "3-4 44-45",
    "3-4 44-45",
    "2-3 45-46",
    "2-3 45-46",
    "2-3 46-47",
    "1-2 46-47",
    "1-2 46-47",
    "1-2 46-47",
    "1-2 46-47",
    "1-2 47-48",
    "0-1 47-48",
    "0-1 47-48",
    "0-1 47-48",
    "0-1 47-48",
    "1-2 47-48",
    "1-2 46-47",
    "1-2 46-47",
    "1-2 46-47",
    "1-2 46-47",
    "2-3 46-47",
    "2-3 45-46",
    "2-3 45-46",
    "3-4 44-45",
    "3-4 44-45",
    "4-5 43-44",
    "5-6 42-43",
    "5-6 42-43",
    "6-7 41-42",
    "7-8 40-41",
    "8-9 39-40",
    "9-11 37-39",
    "11-12 36-37",
    "12-14 34-36",
    "14-17 31-34",
    "17-22 26-31",
    "22-26",
};
static const char *const g_c64[] =
{
    "27-37",
    "23-27 37-41",
    "20-23 41-44",
    "18-20 44-46",
    "16-18 46-48",
    "14-16 48-50",
    "13-14 50-51",
    "12-13 51-52",
    "11-12 52-53",
    "9-11 53-55",
    "9-10 54-55",
    "8-9 55-56",
    "7-8 56-57",
    "6-7 57-58",
    "5-6 58-59",
    "5-6 58-59",
    "4-5 59-60",
    "4-5 59-60",
    "3-4 60-61",
    "3-4 60-61",
    "2-3 61-62",
    "2-3 61-62",
    "2-3 61-62",
    "1-2 62-63",
    "1-2 62-63",
    "1-2 62-63",
    "1-2 62-63",
    "0-1 63-64",
    "0-1 63-64",
    "0-1 63-64",
    "0-1 63-64",
    "0-1 63-64",
    "0-1 63-64",
    "0-1 63-64",
    "0-1 63-64",
    "0-1 63-64",
    "0-1 63-64",
    "1-2 62-63",
    "1-2 62-63",
    "1-2 62-63",
    "1-2 62-63",
    "2-3 61-62",
    "2-3 61-62",
    "2-3 61-62",
    "3-4 60-61",
    "3-4 60-61",
    "4-5 59-60",
    "4-5 59-60",
    "5-6 58-59",
    "5-6 58-59",
    "6-7 57-58",
    "7-8 56-57",
    "8-9 55-56",
    "9-10 54-55",
    "9-11 53-55",
    "11-12 52-53",
    "12-13 51-52",
    "13-14 50-51",
    "14-16 48-50",
    "16-18 46-48",
    "18-20 44-46",
    "20-23 41-44",
    "23-27 37-41",
    "27-37",
};
static const char *const g_b64x16[] =
{
    "21-43",
    "14-21 43-50",
    "9-14 50-55",
    "5-9 55-59",
    "3-5 59-61",
    "2-3 61-62",
    "1-2 62-63",
    "0-1 63-64",
    "0-1 63-64",
    "1-2 62-63",
    "2-3 61-62",
    "3-5 59-61",
    "5-9 55-59",
    "9-14 50-55",
    "14-21 43-50",
    "21-43",
};
static const char *const g_b256x32[] =
{
    "98-158",
    "75-98 158-181",
    "60-75 181-196",
    "49-60 196-207",
    "38-49 207-218",
    "32-38 218-224",
    "25-32 224-231",
    "19-25 231-237",
    "14-19 237-242",
    "10-14 242-246",
    "8-10 246-248",
    "5-8 248-251",
    "3-5 251-253",
    "2-3 253-254",
    "1-2 254-255",
    "0-1 255-256",
    "0-1 255-256",
    "1-2 254-255",
    "2-3 253-254",
    "3-5 251-253",
    "5-8 248-251",
    "8-11 245-248",
    "11-14 242-245",
    "14-19 237-242",
    "19-25 231-237",
    "25-32 224-231",
    "32-38 218-224",
    "38-49 207-218",
    "49-60 196-207",
    "60-75 181-196",
    "75-98 158-181",
    "98-158",
};

typedef struct
{
    const char *name;
    int w, h;
    const char *const *rows;   /* NULL: count and hash only */
    int ink;
    DWORD hash;
} SHAPE;

#define FULL(n, w, h, ink, hash) { #n, w, h, g_##n, ink, hash }
#define HASH(n, w, h, ink, hash) { #n, w, h, NULL, ink, hash }

static const SHAPE g_shapes[] =
{
    FULL(e100o, 100, 80, 252, 0x8c3589b9),
    HASH(e641o, 641, 479, 1596, 0xce598045),
    FULL(c8, 8, 8, 20, 0x25013de1),
    FULL(c12, 12, 12, 32, 0xda9a4cd9),
    FULL(c16, 16, 16, 44, 0x9942051d),
    FULL(c24, 24, 24, 64, 0xb1cc7ba9),
    FULL(c32, 32, 32, 88, 0x68c43fc1),
    FULL(c48, 48, 48, 132, 0x656822c9),
    FULL(c64, 64, 64, 180, 0xe749f56d),
    HASH(c96, 96, 96, 268, 0x9cc1cc69),
    HASH(c128, 128, 128, 360, 0x971ad0b5),
    HASH(c200, 200, 200, 564, 0x96a305cd),
    HASH(c256, 256, 256, 720, 0x5308e9d5),
    FULL(b64x16, 64, 16, 128, 0x342e08d5),
    FULL(b256x32, 256, 32, 512, 0x25ab3177),
    HASH(b512x64, 512, 64, 1028, 0xe37e66a1),
};

/* Does the row y of the bitmap (bits, w pixels wide) hold exactly the runs of the text? */
static BOOL RowMatches(const DWORD *row, int w, const char *text)
{
    int x = 0, first, end, n;

    while (*text)
    {
        if (sscanf(text, "%d-%d%n", &first, &end, &n) != 2)
            return FALSE;
        for (; x < first; x++)
            if (row[x]) return FALSE;
        for (; x < end; x++)
            if (!row[x]) return FALSE;
        text += n;
        while (*text == ' ') text++;
    }
    for (; x < w; x++)
        if (row[x]) return FALSE;
    return TRUE;
}

static void TestShape(const SHAPE *s)
{
    BITMAPINFO bmi;
    DWORD *bits = NULL;
    HDC hdc;
    HBITMAP hbmp, hbmpOld;
    HPEN hpen, hpenOld;
    HGDIOBJ hbrOld;
    int x, y, ink = 0, badRows = 0, firstBad = -1;
    DWORD hash = 2166136261u;
    BOOL ret;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = s->w;
    bmi.bmiHeader.biHeight = -s->h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    hdc = CreateCompatibleDC(NULL);
    hbmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (!hdc || !hbmp || !bits)
    {
        skip("%s: no bitmap\n", s->name);
        if (hbmp) DeleteObject(hbmp);
        if (hdc) DeleteDC(hdc);
        return;
    }
    hbmpOld = SelectObject(hdc, hbmp);
    ZeroMemory(bits, (SIZE_T)s->w * s->h * sizeof(DWORD));

    hpen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    hpenOld = SelectObject(hdc, hpen);
    hbrOld = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    ret = Ellipse(hdc, 0, 0, s->w, s->h);
    GdiFlush();
    ok(ret, "%s: Ellipse failed\n", s->name);

    for (y = 0; y < s->h; y++)
    {
        for (x = 0; x < s->w; x++)
        {
            if (bits[y * s->w + x] & 0xFFFFFF)
            {
                ink++;
                hash = (hash ^ (((DWORD)y << 16) | (DWORD)x)) * 16777619u;
            }
        }
        if (s->rows && !RowMatches(bits + y * s->w, s->w, s->rows[y]))
        {
            if (!badRows) firstBad = y;
            badRows++;
        }
    }
    if (s->rows)
        ok(badRows == 0, "%s: %d rows differ, the first is row %d\n", s->name, badRows, firstBad);
    ok(ink == s->ink, "%s: %d pixels, expected %d\n", s->name, ink, s->ink);
    ok(hash == s->hash, "%s: hash %08lx, expected %08lx\n", s->name, hash, s->hash);

    SelectObject(hdc, hbrOld);
    SelectObject(hdc, hpenOld);
    DeleteObject(hpen);
    SelectObject(hdc, hbmpOld);
    DeleteObject(hbmp);
    DeleteDC(hdc);
}

START_TEST(EllipseThin)
{
    int i;

    for (i = 0; i < (int)ARRAYSIZE(g_shapes); i++)
        TestShape(&g_shapes[i]);
}
