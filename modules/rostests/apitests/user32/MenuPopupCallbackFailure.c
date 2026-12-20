/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test TrackPopupMenu when a window procedure callback of the popup's creation cannot be made
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The popup window of a menu gets its menu state in its WM_NCCREATE, through the user-mode window procedure of the
 * menu class. Row n makes the n+1-th window procedure callback buffer of the thread fail (the Debug-only escape
 * 0x7FFE4342 of win32k) during TrackPopupMenu: the menu may not open, but nothing may stop, and the next
 * TrackPopupMenu opens the menu. Before the fix a popup window created without its WM_NCCREATE was used as a menu
 * window (a kernel stop). A timer ends each menu. Skips without the escape.
 */

#include "precomp.h"
#include <dbgescape.h>

/* Debug builds of win32k only, see USER_DBG_ESCAPE_FAIL_WNDPROC_CALLBACK in win32ss/user/ntuser/callback.h */
#define ESCAPE_FAIL_WNDPROC_CALLBACK 0x7FFE4342
#define MAX_ROWS 12

static LONG PopupsShown;

static INT
ArmCallbackFailure(LONG lAllowed)
{
    return ExtEscape(NULL, ESCAPE_FAIL_WNDPROC_CALLBACK, sizeof(lAllowed), (LPCSTR)&lAllowed, 0, NULL);
}

static VOID CALLBACK
EndMenuTimer(HWND hwnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    KillTimer(hwnd, Id);
    EndMenu();
}

static LRESULT CALLBACK
OwnerProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_INITMENUPOPUP)
        InterlockedIncrement(&PopupsShown);
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static BOOL
Track(HWND hwnd, HMENU hMenu)
{
    BOOL ret;

    SetTimer(hwnd, 1, 300, EndMenuTimer);
    ret = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, 50, 50, 0, hwnd, NULL);
    KillTimer(hwnd, 1);
    return ret;
}

START_TEST(MenuPopupCallbackFailure)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    HMENU hMenu;
    LONG n, Fired = 0, NotFired = 0, Shown;
    INT iRet;
    MSG msg;

    if (!EnableDebugEscapePrivilege())
    {
        skip("SeDebugPrivilege is not held\n");
        return;
    }

    wc.lpfnWndProc = OwnerProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MenuPopupCallbackFailure";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"owner", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 300,
                           NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd)
        return;
    SetForegroundWindow(hwnd);

    hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING, 1, L"One");
    AppendMenuW(hMenu, MF_STRING, 2, L"Two");

    iRet = ArmCallbackFailure(-1);
    if (iRet != 1 && iRet != 2)
    {
        skip("No window procedure callback failure injection (not a Debug build of win32k): %d\n", iRet);
        DestroyMenu(hMenu);
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return;
    }

    for (n = 0; n < MAX_ROWS && NotFired < 3; n++)
    {
        ok(ArmCallbackFailure(n) == 1, "row %ld: arming failed\n", n);
        Track(hwnd, hMenu);
        iRet = ArmCallbackFailure(-1);
        if (iRet == 2)
        {
            Fired++;
            NotFired = 0;
        }
        else
        {
            NotFired++;
        }

        /* The menu opens again */
        Shown = PopupsShown;
        Track(hwnd, hMenu);
        ok(PopupsShown == Shown + 1, "row %ld: the menu did not open again (%ld)\n", n, PopupsShown - Shown);
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    }
    ok(Fired > 0, "no callback failure was injected\n");
    trace("%ld rows, %ld with an injected failure\n", n, Fired);

    DestroyMenu(hMenu);
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
