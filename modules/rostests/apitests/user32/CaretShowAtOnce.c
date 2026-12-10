/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ShowCaret puts the caret on the screen at once, also after HideCaret (BeginPaint/EndPaint)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Not measured on Windows: what this asserts is the contract of win32k's ShowCaret (the caret is drawn when it
 * becomes visible and blinks from there). Before, the caret came back only with the next blink timer tick, one
 * blink period after ShowCaret, so it stayed away for half a second after every paint of its window.
 */

#include "precomp.h"

#ifndef WM_SYSTIMER
#define WM_SYSTIMER 0x0118
#endif

/* The caret inverts what is under it: the pixel at the caret's first column */
static COLORREF CaretPixel(HWND Window)
{
    HDC Dc = GetDC(Window);
    COLORREF Pixel = GetPixel(Dc, 20, 25);

    ReleaseDC(Window, Dc);
    return Pixel;
}

static void Pump(DWORD Ms)
{
    DWORD End = GetTickCount() + Ms;
    MSG Msg;

    while ((LONG)(End - GetTickCount()) > 0)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
    }
}

START_TEST(CaretShowAtOnce)
{
    HWND Window;
    COLORREF Base, Pixel;
    UINT Blink;
    MSG Msg;
    DWORD End;
    BOOL Posted = FALSE, Shown = FALSE;

    Window = CreateWindowExW(WS_EX_TOPMOST, L"STATIC", L"CaretShowAtOnce", WS_POPUP | WS_VISIBLE,
                             10, 10, 200, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(Window != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!Window)
        return;
    SetForegroundWindow(Window);
    SetFocus(Window);
    Pump(200);
    Base = CaretPixel(Window);
    Blink = GetCaretBlinkTime();

    ok(CreateCaret(Window, NULL, 2, 12), "CreateCaret failed: %lu\n", GetLastError());
    ok(SetCaretPos(20, 20), "SetCaretPos failed: %lu\n", GetLastError());

    /* Does the caret show at all in this session? Let it blink for a while. */
    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());
    End = GetTickCount() + max(Blink, 100) * 3;
    while (!Shown && (LONG)(End - GetTickCount()) > 0)
    {
        Pump(10);
        Shown = (CaretPixel(Window) != Base);
    }
    if (!Shown)
    {
        skip("the caret does not show in this session\n");
        DestroyCaret();
        DestroyWindow(Window);
        return;
    }

    /* Hidden, then shown again, as around a paint: on the screen at once, without waiting for a timer */
    ok(HideCaret(Window), "HideCaret failed: %lu\n", GetLastError());
    Pixel = CaretPixel(Window);
    ok(Pixel == Base, "the caret is still on the screen after HideCaret (pixel %08lx, base %08lx)\n", Pixel, Base);
    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());
    Pixel = CaretPixel(Window);
    ok(Pixel != Base, "the caret is not on the screen right after ShowCaret (pixel %08lx)\n", Pixel);

    /* The same with a timer message of the caret already in the queue (the thread was busy painting when the
       timer expired): that message belongs to the timer HideCaret removed; the caret is back regardless */
    End = GetTickCount() + max(Blink, 100) * 4;
    while (!Posted && (LONG)(End - GetTickCount()) > 0)
    {
        Posted = PeekMessageW(&Msg, Window, WM_SYSTIMER, WM_SYSTIMER, PM_NOREMOVE);
        if (!Posted)
            Sleep(5);
    }
    if (!Posted)
    {
        skip("no WM_SYSTIMER of the caret arrived\n");
    }
    else
    {
        ok(HideCaret(Window), "HideCaret failed: %lu\n", GetLastError());
        ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());
        Pixel = CaretPixel(Window);
        ok(Pixel != Base, "with a timer message queued: the caret is not on the screen right after ShowCaret (pixel %08lx)\n", Pixel);
        /* the old timer's message changes nothing */
        if (PeekMessageW(&Msg, Window, WM_SYSTIMER, WM_SYSTIMER, PM_REMOVE))
            DispatchMessageW(&Msg);
        Pixel = CaretPixel(Window);
        ok(Pixel != Base, "the message of the removed timer hid the caret (pixel %08lx)\n", Pixel);
    }

    ok(DestroyCaret(), "DestroyCaret failed: %lu\n", GetLastError());
    DestroyWindow(Window);
}
