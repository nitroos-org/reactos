/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DispatchMessage of WM_SYSTIMER messages whose system timer is not (or no longer) there
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Not measured on Windows: a robustness contract of win32k. The caret's system timer posts WM_SYSTIMER to this
 * thread; the test dispatches that message as it came, and copies of it whose timer does not exist (another id,
 * no window, after the caret is gone). The genuine one is handled, the others must do nothing, and the system
 * keeps running. WM_SYSTIMER is the private message 0x118.
 */

#include "precomp.h"

#ifndef WM_SYSTIMER
#define WM_SYSTIMER 0x0118
#endif

/* Wait up to Ms for a WM_SYSTIMER of Window and take it out of the queue without dispatching it */
static BOOL TakeSysTimer(HWND Window, MSG *Out, DWORD Ms)
{
    DWORD End = GetTickCount() + Ms;
    MSG Msg;

    while ((LONG)(End - GetTickCount()) > 0)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            if (Msg.message == WM_SYSTIMER && Msg.hwnd == Window)
            {
                *Out = Msg;
                return TRUE;
            }
            if (Msg.message != WM_SYSTIMER)
                DispatchMessageW(&Msg);
        }
        MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
    }
    return FALSE;
}

/* The caret's pixel colour at the first column of the caret (the caret inverts what is under it) */
static COLORREF CaretPixel(HWND Window)
{
    HDC Dc = GetDC(Window);
    COLORREF Pixel = GetPixel(Dc, 20, 25);

    ReleaseDC(Window, Dc);
    return Pixel;
}

START_TEST(SysTimerDispatch)
{
    COLORREF Before, After, Replayed;
    MSG Guess;
    int Step;

    HWND Window;
    MSG Genuine, Copy;
    LRESULT Ret;
    UINT Blink;

    Window = CreateWindowExW(0, L"STATIC", L"SysTimerDispatch", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                             10, 10, 200, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(Window != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!Window)
        return;
    SetForegroundWindow(Window);
    SetFocus(Window);

    Blink = GetCaretBlinkTime();
    ok(CreateCaret(Window, NULL, 2, 12), "CreateCaret failed: %lu\n", GetLastError());
    ok(SetCaretPos(20, 20), "SetCaretPos failed: %lu\n", GetLastError());
    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());

    if (!TakeSysTimer(Window, &Genuine, max(Blink, 100) * 4 + 1000))
    {
        skip("no WM_SYSTIMER of the caret arrived\n");
        DestroyCaret();
        DestroyWindow(Window);
        return;
    }
    ok(Genuine.lParam != 0, "WM_SYSTIMER without a routine\n");
    {
        /* what the message carries names the timer: it is not the address of the system's routine */
        SYSTEM_INFO Info;

        GetSystemInfo(&Info);
        ok((ULONG_PTR)Genuine.lParam <= (ULONG_PTR)Info.lpMaximumApplicationAddress,
           "WM_SYSTIMER carries the address %p, outside of the program's address space\n", (PVOID)Genuine.lParam);
    }

    /* The message as it came: its timer exists and the routine runs (the caret toggles) */
    Before = CaretPixel(Window);
    Ret = DispatchMessageW(&Genuine);
    ok(Ret == 0, "DispatchMessage returned %Id\n", Ret);
    After = CaretPixel(Window);

    /* The message is taken once. A copy of it, and a message that names the timer by guessing the token (the
       tokens count up), are not a message of the system: the routine does not run (the caret does not toggle). */
    for (Step = -3; Step <= 3; Step++)
    {
        Guess = Genuine;
        Guess.lParam = Genuine.lParam + Step;
        DispatchMessageW(&Guess);
    }
    Replayed = CaretPixel(Window);
    if (Before == After)
        skip("the caret does not show in this session\n");
    else
        ok(Replayed == After, "a message nobody posted ran the caret's routine (pixel %08lx -> %08lx)\n",
           After, Replayed);

    /* Copies that no timer of this thread posted */
    Copy = Genuine;
    Copy.wParam = Genuine.wParam ^ 0x5A5A;
    Ret = DispatchMessageW(&Copy);
    ok(Ret == 0, "another id: DispatchMessage returned %Id\n", Ret);

    Copy = Genuine;
    Copy.hwnd = NULL;
    Ret = DispatchMessageW(&Copy);
    ok(Ret == 0, "no window: DispatchMessage returned %Id\n", Ret);

    /* The caret and its timer are gone */
    ok(DestroyCaret(), "DestroyCaret failed: %lu\n", GetLastError());
    Ret = DispatchMessageW(&Genuine);
    ok(Ret == 0, "after DestroyCaret: DispatchMessage returned %Id\n", Ret);

    /* Timers of this thread still work */
    ok(SetTimer(Window, 3, 20, NULL) == 3, "SetTimer failed: %lu\n", GetLastError());
    ok(KillTimer(Window, 3), "KillTimer failed: %lu\n", GetLastError());

    DestroyWindow(Window);
}
