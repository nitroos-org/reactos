/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Drawing that is batched is done by GdiFlush and before a function that returns no BOOL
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

START_TEST(GdiBatchFlush)
{
    HANDLE Thread;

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
