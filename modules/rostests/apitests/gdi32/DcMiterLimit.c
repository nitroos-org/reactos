/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The miter limit of a DC: 10.0 in a new one, read back as it was set, saved and restored with the DC,
 *              and what a wide pen with miter joins draws with it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define DIM 128

static DWORD *g_bits;
static DWORD g_first[DIM * DIM];

static HDC CreatePictureDC(HBITMAP *phbmp, HGDIOBJ *phbmpOld)
{
    BITMAPINFO bmi;
    HDC hdc = CreateCompatibleDC(NULL);

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = DIM;
    bmi.bmiHeader.biHeight = -DIM;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    *phbmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&g_bits, NULL, 0);
    *phbmpOld = SelectObject(hdc, *phbmp);
    return hdc;
}

/* Draws the corner in a new DC; a limit of 0 leaves the one the DC came with */
static BOOL DrawCorner(const POINT *ppt, DWORD join, FLOAT limit, DWORD *pdwBits)
{
    LOGBRUSH lb = { BS_SOLID, RGB(255, 255, 255), 0 };
    HGDIOBJ hbmpOld, hpenOld;
    HBITMAP hbmp;
    HPEN hpen;
    HDC hdc;
    BOOL ret;

    hdc = CreatePictureDC(&hbmp, &hbmpOld);
    if (!hdc || !hbmp)
    {
        if (hdc) DeleteDC(hdc);
        return FALSE;
    }
    if (limit != 0.0f)
        SetMiterLimit(hdc, limit, NULL);
    hpen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_FLAT | join, 12, &lb, 0, NULL);
    hpenOld = SelectObject(hdc, hpen);
    ret = Polyline(hdc, ppt, 3);
    GdiFlush();
    CopyMemory(pdwBits, g_bits, DIM * DIM * sizeof(DWORD));
    SelectObject(hdc, hpenOld);
    DeleteObject(hpen);
    SelectObject(hdc, hbmpOld);
    DeleteObject(hbmp);
    DeleteDC(hdc);
    return ret;
}

static BOOL SamePicture(const POINT *ppt, DWORD join1, FLOAT limit1, DWORD join2, FLOAT limit2)
{
    static DWORD second[DIM * DIM];

    ok(DrawCorner(ppt, join1, limit1, g_first), "the first corner was not drawn\n");
    ok(DrawCorner(ppt, join2, limit2, second), "the second corner was not drawn\n");
    return memcmp(g_first, second, sizeof(second)) == 0;
}

static void Test_Value(HDC hdc, const char *name)
{
    FLOAT limit = 123.0f;
    int level;

    ok(GetMiterLimit(hdc, &limit), "%s: GetMiterLimit failed\n", name);
    ok(limit == 10.0f, "%s: the new DC has %f\n", name, limit);

    limit = 123.0f;
    ok(SetMiterLimit(hdc, 2.5f, &limit), "%s: SetMiterLimit failed\n", name);
    ok(limit == 10.0f, "%s: the old limit is %f\n", name, limit);
    limit = 123.0f;
    ok(GetMiterLimit(hdc, &limit), "%s: GetMiterLimit failed\n", name);
    ok(limit == 2.5f, "%s: the limit is %f after 2.5 was set\n", name, limit);

    level = SaveDC(hdc);
    ok(level != 0, "%s: SaveDC failed\n", name);
    limit = 123.0f;
    ok(SetMiterLimit(hdc, 7.25f, &limit), "%s: SetMiterLimit failed\n", name);
    ok(limit == 2.5f, "%s: the old limit is %f in the saved DC\n", name, limit);
    ok(RestoreDC(hdc, level), "%s: RestoreDC failed\n", name);
    limit = 123.0f;
    ok(GetMiterLimit(hdc, &limit), "%s: GetMiterLimit failed\n", name);
    ok(limit == 2.5f, "%s: the limit is %f after RestoreDC\n", name, limit);
}

/* The limits a DC takes, as the bits of the FLOAT: 1.0 and more, infinity and not-a-number */
static void Test_Limits(HDC hdc, const char *name)
{
    static const struct { DWORD Bits; BOOL Taken; } Limits[] =
    {
        { 0x3F800000, TRUE },  /* 1.0 */
        { 0x3F7FF972, FALSE }, /* 0.9999 */
        { 0x3F666666, FALSE }, /* 0.9 */
        { 0x3F000000, FALSE }, /* 0.5 */
        { 0x00000000, FALSE }, /* 0.0 */
        { 0x80000000, FALSE }, /* -0.0 */
        { 0x00000001, FALSE }, /* the smallest number above 0 */
        { 0xBF800000, FALSE }, /* -1.0 */
        { 0xC1200000, FALSE }, /* -10.0 */
        { 0xFF800000, FALSE }, /* -infinity */
        { 0x3FC00000, TRUE },  /* 1.5 */
        { 0x42C80000, TRUE },  /* 100.0 */
        { 0x7F61B1E6, TRUE },  /* 3e38 */
        { 0x7F800000, TRUE },  /* infinity */
        { 0x7FC00000, TRUE },  /* not a number */
    };
    static const DWORD Mark = 0x42F60000, Start = 0x40500000; /* 123.0 and 3.25 */
    FLOAT limit, old;
    DWORD bits, error;
    ULONG i;
    BOOL ret;

    for (i = 0; i < _countof(Limits); i++)
    {
        ok(SetMiterLimit(hdc, 3.25f, NULL), "%s: SetMiterLimit failed\n", name);
        CopyMemory(&limit, &Limits[i].Bits, sizeof(limit));
        CopyMemory(&old, &Mark, sizeof(old));
        SetLastError(0xdeadbeef);
        ret = SetMiterLimit(hdc, limit, &old);
        error = GetLastError();
        ok(ret == Limits[i].Taken, "%s, %08lx: SetMiterLimit returned %d\n", name, Limits[i].Bits, ret);
        CopyMemory(&bits, &old, sizeof(bits));
        ok(bits == (Limits[i].Taken ? Start : Mark), "%s, %08lx: the old limit is %08lx\n", name, Limits[i].Bits, bits);
#ifdef _WIN64
        ok(error == (Limits[i].Taken ? 0xdeadbeef : ERROR_INVALID_PARAMETER), "%s, %08lx: error %lu\n", name, Limits[i].Bits, error);
#else
        /* A 32-bit program does not get the error on 64-bit Windows */
        if (Limits[i].Taken)
            ok(error == 0xdeadbeef, "%s, %08lx: error %lu\n", name, Limits[i].Bits, error);
#endif
        ok(GetMiterLimit(hdc, &limit), "%s: GetMiterLimit failed\n", name);
        CopyMemory(&bits, &limit, sizeof(bits));
        ok(bits == (Limits[i].Taken ? Limits[i].Bits : Start), "%s, %08lx: the limit is %08lx after it\n", name, Limits[i].Bits, bits);
    }
}

static void Test_Picture(void)
{
    /* A right angle (its miter is 1.4 pen widths long) and one of about 7 degrees (16 pen widths) */
    static const POINT Right[3] = { { 20, 100 }, { 100, 100 }, { 100, 20 } };
    static const POINT Sharp[3] = { { 10, 60 }, { 90, 65 }, { 10, 70 } };

    ok(SamePicture(Right, PS_JOIN_MITER, 0.0f, PS_JOIN_MITER, 10.0f), "right angle: a new DC does not draw with 10.0\n");
    ok(!SamePicture(Right, PS_JOIN_MITER, 0.0f, PS_JOIN_BEVEL, 0.0f), "right angle: the miter join is a bevel\n");
    /* g_first is the picture of the new DC: the tip of the corner, 4 pixels out on both sides */
    ok((g_first[104 * DIM + 104] & 0xFFFFFF) == 0xFFFFFF, "right angle: the tip of the corner is not drawn\n");
    ok(SamePicture(Right, PS_JOIN_MITER, 1.25f, PS_JOIN_BEVEL, 0.0f), "right angle: not a bevel with the limit 1.25\n");
    ok(!SamePicture(Right, PS_JOIN_MITER, 1.75f, PS_JOIN_BEVEL, 0.0f), "right angle: a bevel with the limit 1.75\n");
    ok(SamePicture(Sharp, PS_JOIN_MITER, 0.0f, PS_JOIN_BEVEL, 0.0f), "sharp angle: not a bevel in a new DC\n");
}

START_TEST(DcMiterLimit)
{
    HDC hdc;

    hdc = CreateCompatibleDC(NULL);
    ok(hdc != NULL, "CreateCompatibleDC failed\n");
    Test_Value(hdc, "memory DC");
    DeleteDC(hdc);

    /* The limit of one DC is not the one of the next */
    hdc = CreateCompatibleDC(NULL);
    ok(hdc != NULL, "CreateCompatibleDC failed\n");
    Test_Value(hdc, "second memory DC");
    Test_Limits(hdc, "memory DC");
    DeleteDC(hdc);

    hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    ok(hdc != NULL, "CreateEnhMetaFileW failed\n");
    Test_Value(hdc, "metafile DC");
    Test_Limits(hdc, "metafile DC");
    DeleteEnhMetaFile(CloseEnhMetaFile(hdc));

    hdc = CreateDCW(L"DISPLAY", NULL, NULL, NULL);
    ok(hdc != NULL, "CreateDCW failed\n");
    Test_Value(hdc, "display DC");
    DeleteDC(hdc);

    Test_Picture();
}
