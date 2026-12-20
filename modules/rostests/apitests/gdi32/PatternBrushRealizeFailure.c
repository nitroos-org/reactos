/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test PatBlt with a hatch brush whose pattern cannot be realized
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A hatch or pattern brush is realized for the format of the target the first time it draws; the Debug-only escape
 * 0x7FFE4252 of win32k makes the next realization of the calling thread fail, as when its bitmap cannot be allocated.
 * A PatBlt with such a brush must fail and leave the bits as they were, in every DIB format; the next PatBlt draws the
 * hatch. Before the fix the blit went on without a pattern and took the brush's "colour" 0xFFFFFFFF: in 4 and 1 bits
 * per pixel an index into a table of 16 colours (garbage on i386, a kernel stop on amd64), in the other formats a
 * fill with that value. Skips without the escape (Release builds).
 */

#include "precomp.h"
#include <dbgescape.h>

/* Debug builds of win32k only, see GDI_DBG_ESCAPE_FAIL_BRUSH_REALIZE in win32ss/gdi/eng/engobjects.h */
#define ESCAPE_FAIL_BRUSH_REALIZE 0x7FFE4252
#define SIZE 32

static INT
ArmFailure(LONG lArm)
{
    return ExtEscape(NULL, ESCAPE_FAIL_BRUSH_REALIZE, sizeof(lArm), (LPCSTR)&lArm, 0, NULL);
}

static VOID
TestFormat(WORD Bpp)
{
    struct
    {
        BITMAPINFOHEADER bmiHeader;
        RGBQUAD bmiColors[256];
    } bmi;
    HDC hdc;
    HBITMAP hbm, hbmOld;
    HBRUSH hbr, hbrOld;
    PUCHAR pvBits;
    PUCHAR Saved;
    ULONG cbBits, i;
    BOOL Ret;
    INT iRet;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = SIZE;
    bmi.bmiHeader.biHeight = SIZE;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = Bpp;
    bmi.bmiHeader.biCompression = BI_RGB;
    for (i = 0; i < 256; i++)
    {
        bmi.bmiColors[i].rgbRed = (BYTE)(i * 37);
        bmi.bmiColors[i].rgbGreen = (BYTE)(i * 91);
        bmi.bmiColors[i].rgbBlue = (BYTE)(i * 13);
    }
    hdc = CreateCompatibleDC(NULL);
    hbm = CreateDIBSection(hdc, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, (PVOID *)&pvBits, NULL, 0);
    ok(hbm != NULL, "%u bpp: CreateDIBSection failed\n", Bpp);
    if (!hbm)
    {
        DeleteDC(hdc);
        return;
    }
    cbBits = ((SIZE * Bpp + 31) / 32) * 4 * SIZE;
    for (i = 0; i < cbBits; i++)
        pvBits[i] = (UCHAR)(0x5A ^ i);
    Saved = HeapAlloc(GetProcessHeap(), 0, cbBits);
    memcpy(Saved, pvBits, cbBits);
    hbmOld = SelectObject(hdc, hbm);

    /* A new brush is realized at its first draw */
    hbr = CreateHatchBrush(HS_DIAGCROSS, RGB(0x12, 0x34, 0x56));
    hbrOld = SelectObject(hdc, hbr);
    ok(ArmFailure(0) == 1, "%u bpp: arming failed\n", Bpp);
    Ret = PatBlt(hdc, 0, 0, SIZE, SIZE, PATCOPY);
    iRet = ArmFailure(-1);
    GdiFlush();
    ok(iRet == 2, "%u bpp: no failure was injected\n", Bpp);
    ok(!Ret, "%u bpp: PatBlt succeeded without its pattern\n", Bpp);
    ok(!memcmp(pvBits, Saved, cbBits), "%u bpp: the bits were written\n", Bpp);

    /* Without a failure the hatch is drawn */
    Ret = PatBlt(hdc, 0, 0, SIZE, SIZE, PATCOPY);
    GdiFlush();
    ok(Ret, "%u bpp: PatBlt failed\n", Bpp);
    ok(memcmp(pvBits, Saved, cbBits) != 0, "%u bpp: nothing was drawn\n", Bpp);

    SelectObject(hdc, hbrOld);
    DeleteObject(hbr);
    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
    HeapFree(GetProcessHeap(), 0, Saved);
}

START_TEST(PatternBrushRealizeFailure)
{
    static const WORD Formats[] = { 1, 4, 8, 16, 24, 32 };
    ULONG i;
    INT iRet;

    if (!EnableDebugEscapePrivilege())
    {
        skip("SeDebugPrivilege is not held\n");
        return;
    }

    iRet = ArmFailure(-1);
    if (iRet != 1 && iRet != 2)
    {
        skip("No brush realization failure injection (not a Debug build of win32k): %d\n", iRet);
        return;
    }

    for (i = 0; i < _countof(Formats); i++)
        TestFormat(Formats[i]);
}
