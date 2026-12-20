/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     SaveDC and RestoreDC on a memory DC with a DIB section selected
 *
 * The saved state works as before, and it is not a public DC: no other process can lock a saved state that holds
 * the bits of a DIB section.
 */

#include "precomp.h"
#include <ndk/ntndk.h>

static ULONG CountPublicDcs(void)
{
    PGDI_SHARED_HANDLE_TABLE Table = NtCurrentTeb()->ProcessEnvironmentBlock->GdiSharedHandleTable;
    ULONG i, Count = 0;

    if (!Table)
        return 0;
    for (i = 0; i < GDI_HANDLE_COUNT; i++)
    {
        if (Table->Entries[i].KernelData != NULL &&
            Table->Entries[i].ProcessId == 0 &&
            Table->Entries[i].ObjectType == (GDI_OBJECT_TYPE_DC >> 16))
            Count++;
    }
    return Count;
}

START_TEST(SaveDcDibSection)
{
    BITMAPINFO bmi;
    PULONG pBits = NULL;
    HDC hdcScr, hdcMem;
    HBITMAP hDib, hOther, hOld;
    ULONG Before, After;
    INT Level1, Level2, i;
    BOOL Wow64 = FALSE;
    BOOL (WINAPI *pIsWow64Process)(HANDLE, PBOOL) =
        (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process");

    hdcScr = GetDC(NULL);
    hdcMem = CreateCompatibleDC(hdcScr);
    ok(hdcMem != NULL, "CreateCompatibleDC failed\n");
    if (!hdcMem)
        return;

    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = 16;
    bmi.bmiHeader.biHeight = 16;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    hDib = CreateDIBSection(hdcScr, &bmi, DIB_RGB_COLORS, (PVOID *)&pBits, NULL, 0);
    ok(hDib != NULL && pBits != NULL, "CreateDIBSection failed\n");
    hOther = CreateCompatibleBitmap(hdcScr, 16, 16);
    ok(hOther != NULL, "CreateCompatibleBitmap failed\n");
    if (!hDib || !hOther)
        return;
    pBits[3 * 16 + 3] = 0x00102030;

    hOld = SelectObject(hdcMem, hDib);
    ok(hOld != NULL, "SelectObject failed\n");
    ok(GetPixel(hdcMem, 3, 12) == RGB(0x10, 0x20, 0x30), "pixel is 0x%lx\n", GetPixel(hdcMem, 3, 12));

    /* Many saved states at once: other programs make and delete a few public DCs too, so the count must not
       rise by anything near the number of states */
    Before = CountPublicDcs();
    for (i = 0; i < 40; i++)
        ok(SaveDC(hdcMem) == i + 1, "SaveDC %d returned another level\n", i);
    After = CountPublicDcs();
    if (pIsWow64Process)
        pIsWow64Process(GetCurrentProcess(), &Wow64);
    if (Wow64)
        skip("The shared handle table is not in this layout\n");
    else
        ok(After < Before + 20, "40 SaveDC with a DIB section selected made %ld public DCs\n", (LONG)(After - Before));
    ok(RestoreDC(hdcMem, 1), "RestoreDC(1) failed\n");
    ok(GetCurrentObject(hdcMem, OBJ_BITMAP) == hDib, "the DIB section was not restored\n");

    Level1 = SaveDC(hdcMem);
    ok(Level1 == 1, "SaveDC returned %d\n", Level1);
    ok(SelectObject(hdcMem, hOther) == hDib, "SelectObject of the second bitmap\n");
    Level2 = SaveDC(hdcMem);
    ok(Level2 == Level1 + 1, "second SaveDC returned %d after %d\n", Level2, Level1);
    ok(SelectObject(hdcMem, hDib) == hOther, "SelectObject back\n");

    ok(RestoreDC(hdcMem, -1), "RestoreDC(-1) failed\n");
    ok(GetCurrentObject(hdcMem, OBJ_BITMAP) == hOther, "the second state was not restored\n");
    ok(RestoreDC(hdcMem, Level1), "RestoreDC(%d) failed\n", Level1);
    ok(GetCurrentObject(hdcMem, OBJ_BITMAP) == hDib, "the DIB section was not restored\n");
    ok(GetPixel(hdcMem, 3, 12) == RGB(0x10, 0x20, 0x30), "pixel after the restore is 0x%lx\n", GetPixel(hdcMem, 3, 12));
    ok(!RestoreDC(hdcMem, 99), "RestoreDC(99) succeeded\n");

    SelectObject(hdcMem, hOld);
    DeleteDC(hdcMem);
    ok(DeleteObject(hDib), "DeleteObject(DIB section) failed\n");
    DeleteObject(hOther);
    ReleaseDC(NULL, hdcScr);
}
