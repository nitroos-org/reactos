/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     FillRgn with a brush that is given must not keep the palettes of its surface alive
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* The palettes of 32 bit DIB sections are kernel objects of their own (lookaside pool tag "Gla8"). Their
   number of live blocks is read from the pool tag table; on a system without that tag the test is skipped. */
typedef struct
{
    UCHAR Tag[4];
    ULONG PagedAllocs;
    ULONG PagedFrees;
    ULONG_PTR PagedUsed;
    ULONG NonPagedAllocs;
    ULONG NonPagedFrees;
    ULONG_PTR NonPagedUsed;
} POOLTAGENTRY;

typedef LONG (NTAPI *PFN_QSI)(ULONG, PVOID, ULONG, PULONG);

static
BOOL
GetLiveBlocks(const char *Tag, LONG *pLive)
{
    PFN_QSI pfnQuery = (PFN_QSI)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySystemInformation");
    ULONG cb = 1 << 20, cbRet = 0, i;
    PBYTE pb;
    LONG status;
    BOOL ret = FALSE;

    if (!pfnQuery)
        return FALSE;
    pb = malloc(cb);
    while (pb && (status = pfnQuery(22 /* SystemPoolTagInformation */, pb, cb, &cbRet)) == (LONG)0xC0000004)
    {
        cb *= 2;
        pb = realloc(pb, cb);
    }
    if (pb && status >= 0)
    {
        ULONG count = *(PULONG)pb;
        POOLTAGENTRY *pEntries = (POOLTAGENTRY *)(pb + sizeof(ULONG_PTR));

        for (i = 0; i < count; i++)
        {
            if (memcmp(pEntries[i].Tag, Tag, 4) == 0)
            {
                *pLive = (LONG)(pEntries[i].PagedAllocs - pEntries[i].PagedFrees);
                ret = TRUE;
                break;
            }
        }
    }
    free(pb);
    return ret;
}

static
HBITMAP
CreateDib32(HDC hdc, INT cx, INT cy)
{
    BITMAPINFO bmi;
    PVOID pvBits;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = cx;
    bmi.bmiHeader.biHeight = -cy;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    return CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
}

START_TEST(FillRgnPaletteRefs)
{
    enum { ITERATIONS = 200 };
    HDC hdcScreen, hdcMem;
    HBRUSH hbr;
    HRGN hrgn;
    LONG before, after;
    INT i;

    if (!GetLiveBlocks("Gla8", &before))
    {
        skip("The pool tag table has no Gla8 entry\n");
        return;
    }

    hdcScreen = GetDC(NULL);
    hdcMem = CreateCompatibleDC(hdcScreen);
    hbr = CreateSolidBrush(RGB(10, 20, 30));
    hrgn = CreateRectRgn(0, 0, 8, 8);
    ok(hdcMem && hbr && hrgn, "setup failed\n");

    /* a first round, so that lookaside lists and caches are filled */
    for (i = 0; i < 20; i++)
    {
        HBITMAP hbm = CreateDib32(hdcScreen, 16, 16);
        HGDIOBJ hOld = SelectObject(hdcMem, hbm);
        ok(FillRgn(hdcMem, hrgn, hbr), "FillRgn failed\n");
        SelectObject(hdcMem, hOld);
        DeleteObject(hbm);
    }
    GetLiveBlocks("Gla8", &before);

    for (i = 0; i < ITERATIONS; i++)
    {
        HBITMAP hbm = CreateDib32(hdcScreen, 16, 16);
        HGDIOBJ hOld = SelectObject(hdcMem, hbm);

        FillRgn(hdcMem, hrgn, hbr);
        SelectObject(hdcMem, hOld);
        DeleteObject(hbm);
    }

    ok(GetLiveBlocks("Gla8", &after), "no Gla8 entry\n");
    ok(after - before < ITERATIONS / 4, "Gla8 live blocks grew from %ld to %ld in %d rounds of FillRgn on a DIB section\n",
       before, after, ITERATIONS);

    DeleteObject(hrgn);
    DeleteObject(hbr);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
}
