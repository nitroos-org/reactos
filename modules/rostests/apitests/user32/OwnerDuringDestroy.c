/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The owner of an owned window while the owner is destroyed
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * DestroyWindow on an owner destroys the windows it owns first. An owned window still has its owner in its own
 * WM_DESTROY and WM_NCDESTROY (GW_OWNER, GWLP_HWNDPARENT and GetParent), and it is gone when the owner's
 * WM_DESTROY arrives.
 */

#include "precomp.h"

static HWND hwndOwner, hwndOwned, hwndOwnedOwned;
static int g_Round;

static void
CheckOwned(const char *What, HWND hwnd)
{
    ok(GetWindow(hwnd, GW_OWNER) == hwndOwner, "round %d, %s: GW_OWNER is %p, expected %p\n", g_Round, What, GetWindow(hwnd, GW_OWNER), hwndOwner);
    ok((HWND)GetWindowLongPtrW(hwnd, GWLP_HWNDPARENT) == hwndOwner, "round %d, %s: GWLP_HWNDPARENT is %p, expected %p\n", g_Round, What, (PVOID)GetWindowLongPtrW(hwnd, GWLP_HWNDPARENT), hwndOwner);
    ok(GetParent(hwnd) == hwndOwner, "round %d, %s: GetParent is %p, expected %p\n", g_Round, What, GetParent(hwnd), hwndOwner);
}

static LRESULT CALLBACK
WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_DESTROY || uMsg == WM_NCDESTROY)
    {
        if (hwnd == hwndOwned)
        {
            CheckOwned(uMsg == WM_DESTROY ? "owned WM_DESTROY" : "owned WM_NCDESTROY", hwnd);
            if (hwndOwnedOwned)
                ok(!IsWindow(hwndOwnedOwned), "round %d: the window owned by the owned window is still there\n", g_Round);
        }
        else if (hwnd == hwndOwner)
        {
            ok(!IsWindow(hwndOwned), "round %d: the owned window is still there in the owner's %s\n", g_Round,
               uMsg == WM_DESTROY ? "WM_DESTROY" : "WM_NCDESTROY");
        }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

START_TEST(OwnerDuringDestroy)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"OwnerDuringDestroyClass";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    for (g_Round = 1; g_Round <= 2; g_Round++)
    {
        hwndOwner = CreateWindowW(wc.lpszClassName, L"owner", WS_OVERLAPPEDWINDOW, 0, 0, 200, 100, NULL, NULL, wc.hInstance, NULL);
        hwndOwned = CreateWindowW(wc.lpszClassName, L"owned", WS_POPUP, 0, 0, 100, 50, hwndOwner, NULL, wc.hInstance, NULL);
        hwndOwnedOwned = (g_Round == 2) ?
            CreateWindowW(wc.lpszClassName, L"owned owned", WS_POPUP, 0, 0, 50, 50, hwndOwned, NULL, wc.hInstance, NULL) : NULL;
        ok(hwndOwner && hwndOwned, "round %d: windows not created: %lu\n", g_Round, GetLastError());
        if (!hwndOwner || !hwndOwned)
            continue;

        CheckOwned("before", hwndOwned);
        DestroyWindow(hwndOwner);
        ok(!IsWindow(hwndOwner), "round %d: the owner is still there\n", g_Round);
        ok(!IsWindow(hwndOwned), "round %d: the owned window is still there\n", g_Round);
        ok(hwndOwnedOwned == NULL || !IsWindow(hwndOwnedOwned), "round %d: the window owned by the owned window is still there\n", g_Round);
    }

    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
