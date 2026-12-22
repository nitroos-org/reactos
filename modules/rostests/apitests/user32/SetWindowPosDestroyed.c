/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A window that destroys itself, or its parent, inside a message that SetWindowPos sends
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The call returns, nothing more is done to the window that is gone, and the process goes on.
 */

#include "precomp.h"

static UINT g_Msg;
static BOOL g_bArmed;
static HWND g_hVictim;
static UINT g_Seen;
static HWND g_hNewParent;

static
LRESULT
CALLBACK
TestWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (g_bArmed && uMsg == g_Msg)
    {
        g_bArmed = FALSE;
        g_Seen++;
        if (g_hNewParent)
        {
            /* the window leaves its parent inside the message and goes on */
            LRESULT Res = DefWindowProcA(hWnd, uMsg, wParam, lParam);
            SetParent(hWnd, g_hNewParent);
            return Res;
        }
        DestroyWindow(g_hVictim);
        return 0;
    }
    return DefWindowProcA(hWnd, uMsg, wParam, lParam);
}

static const struct
{
    UINT Msg;
    const char *Name;
} g_Messages[] =
{
    { WM_WINDOWPOSCHANGING, "WM_WINDOWPOSCHANGING" },
    { WM_NCCALCSIZE, "WM_NCCALCSIZE" },
    { WM_WINDOWPOSCHANGED, "WM_WINDOWPOSCHANGED" },
    { WM_NCPAINT, "WM_NCPAINT" },
    { WM_ERASEBKGND, "WM_ERASEBKGND" },
};

static
void
RunCase(UINT Msg, const char *Name, BOOL bParent, BOOL bClipChildren)
{
    HWND hTop, hChild = NULL, hTarget;
    DWORD Style = WS_OVERLAPPEDWINDOW | (bClipChildren ? WS_CLIPCHILDREN : 0);
    BOOL Ret;

    hTop = CreateWindowExA(0, "SetWindowPosDestroyed", "top", Style, 40, 40, 300, 200, NULL, NULL,
                           GetModuleHandleA(NULL), NULL);
    ok(hTop != NULL, "no window\n");
    if (!hTop)
        return;
    if (bParent)
    {
        hChild = CreateWindowExA(0, "SetWindowPosDestroyed", "child", WS_CHILD | WS_VISIBLE | WS_BORDER,
                                 10, 10, 100, 80, hTop, NULL, GetModuleHandleA(NULL), NULL);
        ok(hChild != NULL, "no child\n");
        if (!hChild)
        {
            DestroyWindow(hTop);
            return;
        }
    }
    ShowWindow(hTop, SW_SHOWNOACTIVATE);
    UpdateWindow(hTop);
    hTarget = bParent ? hChild : hTop;

    g_Msg = Msg;
    g_Seen = 0;
    g_hVictim = hTop;
    g_bArmed = TRUE;
    /* The frame of a child that changes in place is painted through its parent: WM_NCPAINT goes there */
    if (bParent && Msg == WM_NCPAINT)
        Ret = SetWindowPos(hTarget, NULL, 0, 0, 0, 0,
                           SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    else
        Ret = SetWindowPos(hTarget, NULL, 20, 20, 180, 120,
                           SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_NOCOPYBITS);
    g_bArmed = FALSE;
    trace("%s, %s%s: message seen %u, SetWindowPos returned %d\n", Name, bParent ? "parent" : "self",
          bClipChildren ? ", clip children" : "", g_Seen, Ret);
    ok(g_Seen == 1, "%s, %s: the message was seen %u times\n", Name, bParent ? "parent" : "self", g_Seen);
    ok(!IsWindow(hTop), "%s, %s: the window is still there\n", Name, bParent ? "parent" : "self");
    if (hChild)
        ok(!IsWindow(hChild), "%s, parent: the child is still there\n", Name);
    if (IsWindow(hTop))
        DestroyWindow(hTop);
}

/* A child that moves to another parent inside WM_NCCALCSIZE stays a window, with the new parent, and the old one stays */
static
void
RunReparent(void)
{
    HWND hOld, hNew, hChild;

    hOld = CreateWindowExA(0, "SetWindowPosDestroyed", "old", WS_OVERLAPPEDWINDOW, 40, 40, 300, 200, NULL, NULL,
                           GetModuleHandleA(NULL), NULL);
    hNew = CreateWindowExA(0, "SetWindowPosDestroyed", "new", WS_OVERLAPPEDWINDOW, 400, 40, 300, 200, NULL, NULL,
                           GetModuleHandleA(NULL), NULL);
    ok(hOld && hNew, "no windows\n");
    if (!hOld || !hNew)
        return;
    hChild = CreateWindowExA(0, "SetWindowPosDestroyed", "child", WS_CHILD | WS_VISIBLE | WS_BORDER,
                             10, 10, 100, 80, hOld, NULL, GetModuleHandleA(NULL), NULL);
    ok(hChild != NULL, "no child\n");
    ShowWindow(hOld, SW_SHOWNOACTIVATE);
    ShowWindow(hNew, SW_SHOWNOACTIVATE);
    UpdateWindow(hOld);
    if (hChild)
    {
        g_Msg = WM_NCCALCSIZE;
        g_Seen = 0;
        g_hNewParent = hNew;
        g_bArmed = TRUE;
        SetWindowPos(hChild, NULL, 20, 20, 180, 120, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        g_bArmed = FALSE;
        g_hNewParent = NULL;
        ok(g_Seen == 1, "reparent: WM_NCCALCSIZE was seen %u times\n", g_Seen);
        ok(IsWindow(hChild), "reparent: the child is gone\n");
        ok(GetParent(hChild) == hNew, "reparent: the parent is %p, expected %p\n", GetParent(hChild), hNew);
    }
    ok(IsWindow(hOld), "reparent: the old parent is gone\n");
    DestroyWindow(hOld);
    DestroyWindow(hNew);
}

START_TEST(SetWindowPosDestroyed)
{
    WNDCLASSA Class = { 0 };
    UINT i;

    Class.lpfnWndProc = TestWndProc;
    Class.hInstance = GetModuleHandleA(NULL);
    Class.hbrBackground = GetStockObject(WHITE_BRUSH);
    Class.lpszClassName = "SetWindowPosDestroyed";
    if (!RegisterClassA(&Class))
    {
        skip("no class\n");
        return;
    }

    for (i = 0; i < ARRAYSIZE(g_Messages); i++)
    {
        RunCase(g_Messages[i].Msg, g_Messages[i].Name, FALSE, FALSE);
        /* WM_NCCALCSIZE: the window destroys itself only */
        if (g_Messages[i].Msg == WM_NCCALCSIZE)
            continue;
        RunCase(g_Messages[i].Msg, g_Messages[i].Name, TRUE, FALSE);
        RunCase(g_Messages[i].Msg, g_Messages[i].Name, TRUE, TRUE);
    }

    RunReparent();

    UnregisterClassA("SetWindowPosDestroyed", GetModuleHandleA(NULL));
}
