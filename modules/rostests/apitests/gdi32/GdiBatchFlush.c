/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Batched calls are done by GdiFlush, before a function that returns no BOOL and when the batch is full
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define SIZE 16

static
DWORD
WINAPI
BatchThread(LPVOID Context)
{
    BITMAPINFO Info;
    HBITMAP Bitmap, OldBitmap;
    volatile ULONG *Bits;
    PVOID Memory = NULL;
    HDC Dc;
    ULONG i;

    ZeroMemory(&Info, sizeof(Info));
    Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
    Info.bmiHeader.biWidth = SIZE;
    Info.bmiHeader.biHeight = -SIZE;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;

    Dc = CreateCompatibleDC(NULL);
    Bitmap = CreateDIBSection(Dc, &Info, DIB_RGB_COLORS, &Memory, NULL, 0);
    ok(Dc != NULL && Bitmap != NULL, "No bitmap\n");
    if (!Dc || !Bitmap)
        return 1;
    Bits = Memory;
    OldBitmap = SelectObject(Dc, Bitmap);
    GdiSetBatchLimit(20);

    for (i = 0; i < 100; i++)
    {
        /* GdiFlush */
        ok(PatBlt(Dc, 0, 0, SIZE, SIZE, WHITENESS), "PatBlt failed\n");
        ok(GdiFlush(), "GdiFlush failed\n");
        ok((Bits[0] & 0xFFFFFF) == 0xFFFFFF, "Pass %lu: 0x%lx after GdiFlush\n", i, Bits[0]);

        /* A function that does not return a BOOL */
        ok(PatBlt(Dc, 0, 0, SIZE, SIZE, BLACKNESS), "PatBlt failed\n");
        ok(GetPixel(Dc, 1, 1) == RGB(0, 0, 0), "Pass %lu: GetPixel found the old color\n", i);
        ok((Bits[SIZE + 1] & 0xFFFFFF) == 0, "Pass %lu: 0x%lx after GetPixel\n", i, Bits[SIZE + 1]);

        /* More than the limit */
        PatBlt(Dc, 0, 0, SIZE, SIZE, WHITENESS);
        PatBlt(Dc, 0, 0, 1, 1, BLACKNESS);
        GdiFlush();
        ok((Bits[0] & 0xFFFFFF) == 0 && (Bits[1] & 0xFFFFFF) == 0xFFFFFF,
           "Pass %lu: 0x%lx 0x%lx, the order is lost\n", i, Bits[0], Bits[1]);
    }

    SelectObject(Dc, OldBitmap);
    DeleteObject(Bitmap);
    DeleteDC(Dc);
    return 0;
}

/* A selected font is the current one at once and for every later call, also when the batch is full */
static
VOID
Test_SelectFont(DWORD Limit, BOOL TextBetween)
{
    HFONT Font[2], OldFont, Previous, Result;
    INT Width[2], Got, i, k, BadResult = 0, BadCurrent = 0, BadWidth = 0;
    DWORD OldLimit;
    HDC Dc;

    /* A DC without a DIB section: the selection of a font is batched */
    Dc = CreateCompatibleDC(NULL);
    ok(Dc != NULL, "No DC\n");
    if (!Dc)
        return;

    for (k = 0; k < 2; k++)
    {
        Font[k] = CreateFontW(k ? -100 : -10, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Tahoma");
        ok(Font[k] != NULL, "No font %d\n", k);
        OldFont = SelectObject(Dc, Font[k]);
        GdiFlush();
        Width[k] = 0;
        ok(GetCharWidth32W(Dc, L'm', L'm', &Width[k]), "GetCharWidth32W failed\n");
        SelectObject(Dc, OldFont);
        GdiFlush();
    }
    ok(Width[1] > Width[0] * 4, "The widths are %d and %d\n", Width[0], Width[1]);

    OldLimit = GdiSetBatchLimit(Limit);
    OldFont = SelectObject(Dc, Font[0]);
    Previous = Font[0];
    for (i = 1; i <= 200; i++)
    {
        k = i & 1;
        Result = SelectObject(Dc, Font[k]);
        if (Result != Previous)
            BadResult++;
        Previous = Font[k];

        /* Records of another size: the buffer is full before the limit is reached */
        if (TextBetween)
            TextOutW(Dc, 0, 0, L"mmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmm", 60);

        /* From time to time calls that need the font. They flush the batch, so they are not made each time */
        if (i % 45 == 0)
        {
            Got = 0;
            if (!GetCharWidth32W(Dc, L'm', L'm', &Got) || Got != Width[k])
                BadWidth++;
            if (GetCurrentObject(Dc, OBJ_FONT) != Font[k])
                BadCurrent++;
        }
    }
    GdiSetBatchLimit(OldLimit);

    ok(BadResult == 0, "Limit %lu, text %d: SelectObject returned a wrong font %d times\n", Limit, TextBetween, BadResult);
    ok(BadCurrent == 0, "Limit %lu, text %d: another font was current %d times\n", Limit, TextBetween, BadCurrent);
    ok(BadWidth == 0, "Limit %lu, text %d: the width of another font %d times\n", Limit, TextBetween, BadWidth);

    SelectObject(Dc, OldFont);
    DeleteObject(Font[0]);
    DeleteObject(Font[1]);
    DeleteDC(Dc);
}

START_TEST(GdiBatchFlush)
{
    HANDLE Thread;

    Test_SelectFont(20, FALSE);
    Test_SelectFont(20, TRUE);
    Test_SelectFont(3, FALSE);
    Test_SelectFont(1, FALSE);

    BatchThread(NULL);

    /* And in a thread whose first GUI calls these are */
    Thread = CreateThread(NULL, 0, BatchThread, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed\n");
    if (Thread)
    {
        ok(WaitForSingleObject(Thread, 30000) == WAIT_OBJECT_0, "The thread does not end\n");
        CloseHandle(Thread);
    }
}
