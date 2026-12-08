/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test TrackPopupMenu in a second thread while a menu is tracked in the first
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The menu tracking state belongs to the thread. Thread A (the one with the foreground window) tracks a popup menu that
 * a timer of its own ends after LONG_MS with EndMenu. Thread B, started while that menu is open, calls TrackPopupMenu
 * as well (it is not the foreground thread: the call returns at once, or ends at the timer of B if it does not). The
 * menu of A must still be there after that, and EndMenu of A must end it: before, the tracking of B cleared the top
 * popup that A shared with it, and EndMenu of A found no menu to end. Windows: verify on the reference (the ticket asks
 * for two processes; two threads of one process share the behaviour that is tested here, a state per thread).
 */

#include "precomp.h"

#define LONG_MS     1500
#define SHORT_MS    400
#define B_DELAY_MS  250
#define FAILSAFE_MS (LONG_MS + 2500)

static DWORD g_dwStart;
static DWORD g_dwEnd[2];
static HANDLE g_hReady[2];
static HANDLE g_hGo[2];

static VOID CALLBACK
EndMenuTimer(HWND hwnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    KillTimer(hwnd, Id);
    EndMenu();
}

/* Leaves a menu that EndMenu did not end, so that a failure does not hang the test */
static VOID CALLBACK
FailsafeTimer(HWND hwnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    KillTimer(hwnd, Id);
    PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
}

static LRESULT CALLBACK
OwnerProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static DWORD WINAPI
TrackThread(PVOID Param)
{
    ULONG_PTR i = (ULONG_PTR)Param;
    HWND hwnd;
    HMENU hMenu;
    MSG msg;

    hwnd = CreateWindowExW(0, L"MenuTwoThreads", L"owner", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 20 + (int)i * 40, 20, 300, 300,
                           NULL, NULL, GetModuleHandleW(NULL), NULL);
    hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING, 1, L"One");
    AppendMenuW(hMenu, MF_STRING, 2, L"Two");
    /* the thread has a queue now */
    PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
    SetEvent(g_hReady[i]);
    WaitForSingleObject(g_hGo[i], 10000);
    if (hwnd && hMenu)
    {
        SetTimer(hwnd, 1, i == 0 ? LONG_MS : SHORT_MS, EndMenuTimer);
        if (i == 0)
            SetTimer(hwnd, 2, FAILSAFE_MS, FailsafeTimer);
        TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, 60 + (int)i * 40, 60, 0, hwnd, NULL);
        KillTimer(hwnd, 1);
        KillTimer(hwnd, 2);
    }
    g_dwEnd[i] = GetTickCount() - g_dwStart;
    if (hMenu)
        DestroyMenu(hMenu);
    if (hwnd)
        DestroyWindow(hwnd);
    return 0;
}

START_TEST(MenuTwoThreads)
{
    WNDCLASSW wc = { 0 };
    HANDLE hThread[2];
    DWORD Id;

    wc.lpfnWndProc = OwnerProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MenuTwoThreads";
    RegisterClassW(&wc);

    g_hReady[0] = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_hReady[1] = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_hGo[0] = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_hGo[1] = CreateEventW(NULL, FALSE, FALSE, NULL);

    /* B first, A second: the window created last is the foreground window, and only that thread tracks a menu */
    hThread[1] = CreateThread(NULL, 0, TrackThread, (PVOID)1, 0, &Id);
    ok(hThread[1] != NULL, "CreateThread failed: %lu\n", GetLastError());
    WaitForSingleObject(g_hReady[1], 10000);
    hThread[0] = CreateThread(NULL, 0, TrackThread, (PVOID)0, 0, &Id);
    ok(hThread[0] != NULL, "CreateThread failed: %lu\n", GetLastError());
    WaitForSingleObject(g_hReady[0], 10000);
    Sleep(200);

    g_dwStart = GetTickCount();
    SetEvent(g_hGo[0]);
    Sleep(B_DELAY_MS);
    SetEvent(g_hGo[1]);

    ok(WaitForSingleObject(hThread[1], 20000) == WAIT_OBJECT_0, "thread B did not end\n");
    ok(WaitForSingleObject(hThread[0], 20000) == WAIT_OBJECT_0, "thread A did not end\n");

    trace("menu of A ended at %lu ms, call of B at %lu ms\n", g_dwEnd[0], g_dwEnd[1]);
    ok(g_dwEnd[0] >= LONG_MS - 200, "the menu of A ended at %lu ms, before its own timer (%d ms)\n", g_dwEnd[0], LONG_MS);
    ok(g_dwEnd[0] < LONG_MS + 1000, "EndMenu of A did not end its menu: it ended at %lu ms (timer at %d ms)\n", g_dwEnd[0], LONG_MS);

    CloseHandle(hThread[0]);
    CloseHandle(hThread[1]);
    CloseHandle(g_hReady[0]);
    CloseHandle(g_hReady[1]);
    CloseHandle(g_hGo[0]);
    CloseHandle(g_hGo[1]);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
