/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for DrawCaption and DrawCaptionTempW without a window
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* Undocumented: draw the caption, or the whole frame, of the window (with an empty rectangle) */
#define DC_DRAWCAPTIONMD    0x10000000
#define DC_DRAWFRAMEMD      0x80000000
#define DC_NOVISIBLE        0x0800

START_TEST(DrawCaptionNoWindow)
{
    static const UINT Modes[] = { DC_DRAWCAPTIONMD, DC_DRAWFRAMEMD, DC_DRAWCAPTIONMD | DC_DRAWFRAMEMD };
    static const UINT Flags[] = { 0, DC_ACTIVE, DC_TEXT, DC_ICON, DC_GRADIENT, DC_SMALLCAP, DC_INBUTTON, DC_BUTTONS,
                                  DC_NOVISIBLE, DC_ACTIVE | DC_TEXT | DC_ICON | DC_GRADIENT };
    BOOL (WINAPI *pDrawCaptionTempW)(HWND, HDC, const RECT *, HFONT, HICON, PCWSTR, UINT);
    HDC hDC = CreateCompatibleDC(NULL);
    HBITMAP hBitmap = CreateBitmap(100, 20, 1, 32, NULL);
    HGDIOBJ hOld;
    RECT rc, rcEmpty;
    SIZE_T i, j;
    BOOL Ret;

    ok(hDC && hBitmap, "No DC or bitmap\n");
    hOld = SelectObject(hDC, hBitmap);
    pDrawCaptionTempW = (PVOID)GetProcAddress(GetModuleHandleW(L"user32.dll"), "DrawCaptionTempW");

    for (i = 0; i < ARRAYSIZE(Flags); i++)
    {
        /* What is drawn in the rectangle of the caller needs no window */
        SetRect(&rc, 0, 0, 100, 20);
        Ret = DrawCaption(NULL, hDC, &rc, Flags[i]);
        ok(Ret == TRUE, "Flags 0x%x: returned %d\n", Flags[i], Ret);
        if (pDrawCaptionTempW)
        {
            SetRect(&rc, 0, 0, 100, 20);
            Ret = pDrawCaptionTempW(NULL, hDC, &rc, NULL, NULL, L"Caption", Flags[i]);
            ok(Ret == TRUE, "Flags 0x%x: DrawCaptionTempW returned %d\n", Flags[i], Ret);
        }

        for (j = 0; j < ARRAYSIZE(Modes); j++)
        {
            SetRect(&rc, 0, 0, 100, 20);
            Ret = DrawCaption(NULL, hDC, &rc, Modes[j] | Flags[i]);
            ok(Ret == TRUE, "Flags 0x%x with a rectangle: returned %d\n", Modes[j] | Flags[i], Ret);

            /* The caption or the frame of a window, and there is none */
            SetRectEmpty(&rcEmpty);
            SetLastError(0xdeadbeef);
            Ret = DrawCaption(NULL, hDC, &rcEmpty, Modes[j] | Flags[i]);
            ok(Ret == FALSE, "Flags 0x%x: returned %d\n", Modes[j] | Flags[i], Ret);
            ok(GetLastError() == ERROR_INVALID_WINDOW_HANDLE, "Flags 0x%x: error %lu\n", Modes[j] | Flags[i],
               GetLastError());
        }
    }

    SelectObject(hDC, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hDC);
}
