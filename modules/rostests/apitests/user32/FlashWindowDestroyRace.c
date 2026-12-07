/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     FlashWindowEx from one thread on windows that another thread destroys meanwhile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Not measured on Windows: a robustness contract of win32k. FlashWindowEx with FLASHW_CAPTION sends
 * WM_NCACTIVATE to the window's thread and waits; that thread destroys its window in the meantime. The system must
 * keep running, and FlashWindowEx on a window that is gone must fail cleanly.
 */

#include "precomp.h"

#define RUN_MS 10000

static volatile HWND g_Window;
static volatile LONG g_Stop;

static DWORD WINAPI Owner(PVOID Param)
{
    LONG Count = 0;
    MSG Msg;

    while (!g_Stop)
    {
        HWND Window = CreateWindowExW(0, L"STATIC", L"FlashWindowDestroyRace", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                      20, 20, 160, 80, NULL, NULL, NULL, NULL);
        if (!Window)
            break;
        g_Window = Window;
        /* answer the flashes for a short while, then destroy the window while flashes keep coming */
        DWORD End = GetTickCount() + (Count % 7) * 3;
        do
        {
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&Msg);
        } while ((LONG)(End - GetTickCount()) > 0);
        DestroyWindow(Window);
        Count++;
    }
    return (DWORD)Count;
}

START_TEST(FlashWindowDestroyRace)
{
    HANDLE Thread;
    DWORD Start, Flashes = 0, Windows = 0;
    FLASHWINFO Info = { sizeof(Info) };
    HWND Window;
    MSG Msg;
    BOOL Ret;

    Thread = CreateThread(NULL, 0, Owner, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        return;

    Start = GetTickCount();
    while (GetTickCount() - Start < RUN_MS)
    {
        Window = g_Window;
        if (!Window)
        {
            Sleep(1);
            continue;
        }
        Info.hwnd = Window;
        Info.dwFlags = FLASHW_ALL | FLASHW_TIMER;
        Info.uCount = 0;
        Info.dwTimeout = 10;
        FlashWindowEx(&Info);
        Flashes++;
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
    }
    g_Stop = 1;
    ok(WaitForSingleObject(Thread, 30000) == WAIT_OBJECT_0, "the window thread did not end\n");
    GetExitCodeThread(Thread, &Windows);
    CloseHandle(Thread);
    trace("%lu flashes, %lu windows\n", Flashes, Windows);
    ok(Flashes > 1000, "only %lu flashes\n", Flashes);
    ok(Windows > 10, "only %lu windows\n", Windows);

    /* A window that is gone */
    Window = CreateWindowExW(0, L"STATIC", L"gone", WS_OVERLAPPEDWINDOW, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(Window != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    DestroyWindow(Window);
    Info.hwnd = Window;
    Info.dwFlags = FLASHW_ALL;
    SetLastError(0xdeadbeef);
    Ret = FlashWindowEx(&Info);
    ok(Ret == FALSE, "FlashWindowEx on a destroyed window returned %d\n", Ret);
}
