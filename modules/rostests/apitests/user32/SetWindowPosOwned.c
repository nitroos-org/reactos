/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Tests SetWindowPos on a window that owns popups
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define FLAGS (SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER)

static BOOL IsTopmost(HWND hwnd)
{
    return (GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

/* The position among the top-level windows, counted from the top */
static INT ZPos(HWND hwnd)
{
    HWND hwndNext;
    INT i = 0;

    for (hwndNext = GetTopWindow(NULL); hwndNext; hwndNext = GetWindow(hwndNext, GW_HWNDNEXT), i++)
    {
        if (hwndNext == hwnd)
            return i;
    }
    return -1;
}

static BOOL CreateOwnerAndPopups(BOOL bTopmost, HWND *phwndOwner, HWND *phwndPopup1, HWND *phwndPopup2)
{
    HINSTANCE hInst = GetModuleHandleW(NULL);

    *phwndOwner = CreateWindowExW(WS_EX_TOOLWINDOW | (bTopmost ? WS_EX_TOPMOST : 0), L"SetWindowPosOwnedTest",
                                  L"owner", WS_POPUP | WS_VISIBLE, 10, 10, 200, 60, NULL, NULL, hInst, NULL);
    *phwndPopup1 = CreateWindowExW(WS_EX_TOOLWINDOW, L"SetWindowPosOwnedTest", L"popup 1", WS_POPUP | WS_VISIBLE,
                                   20, 20, 100, 40, *phwndOwner, NULL, hInst, NULL);
    *phwndPopup2 = CreateWindowExW(WS_EX_TOOLWINDOW, L"SetWindowPosOwnedTest", L"popup 2", WS_POPUP | WS_VISIBLE,
                                   30, 30, 100, 40, *phwndOwner, NULL, hInst, NULL);
    return *phwndOwner && *phwndPopup1 && *phwndPopup2;
}

static void DestroyOwnerAndPopups(HWND hwndOwner, HWND hwndPopup1, HWND hwndPopup2)
{
    if (hwndPopup2)
        DestroyWindow(hwndPopup2);
    if (hwndPopup1)
        DestroyWindow(hwndPopup1);
    if (hwndOwner)
        DestroyWindow(hwndOwner);
}

/* Without SWP_NOOWNERZORDER the popups go along: the owner is topmost, and a window that is not topmost stays below it */
static void TestTopmostWithPopups(void)
{
    HWND hwndOwner, hwndPopup1, hwndPopup2, hwndPlain, hwndTopmost;
    HINSTANCE hInst = GetModuleHandleW(NULL);

    hwndTopmost = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"SetWindowPosOwnedTest", L"topmost", WS_POPUP | WS_VISIBLE,
                                  300, 10, 50, 50, NULL, NULL, hInst, NULL);
    hwndPlain = CreateWindowExW(WS_EX_TOOLWINDOW, L"SetWindowPosOwnedTest", L"plain", WS_POPUP | WS_VISIBLE,
                                300, 70, 50, 50, NULL, NULL, hInst, NULL);
    if (CreateOwnerAndPopups(FALSE, &hwndOwner, &hwndPopup1, &hwndPopup2) && hwndTopmost && hwndPlain)
    {
        ok(SetWindowPos(hwndOwner, HWND_TOPMOST, 0, 0, 0, 0, FLAGS & ~SWP_NOOWNERZORDER), "SetWindowPos failed\n");
        ok(IsTopmost(hwndOwner), "owner with popups is not topmost after HWND_TOPMOST\n");
        ok(ZPos(hwndOwner) < ZPos(hwndTopmost), "owner is not above the other topmost window\n");

        ok(SetWindowPos(hwndPlain, HWND_TOP, 0, 0, 0, 0, FLAGS), "SetWindowPos failed\n");
        ok(!IsTopmost(hwndPlain), "HWND_TOP made the window topmost\n");
        ok(ZPos(hwndPlain) > ZPos(hwndTopmost), "HWND_TOP put the window above a topmost one\n");
        ok(ZPos(hwndPlain) > ZPos(hwndOwner), "HWND_TOP put the window above the owner\n");

        ok(SetWindowPos(hwndOwner, HWND_NOTOPMOST, 0, 0, 0, 0, FLAGS & ~SWP_NOOWNERZORDER), "SetWindowPos failed\n");
        ok(!IsTopmost(hwndOwner), "owner is still topmost after HWND_NOTOPMOST\n");
        ok(ZPos(hwndOwner) > ZPos(hwndTopmost), "owner is still above the topmost window\n");
    }
    else
    {
        skip("CreateWindowExW failed\n");
    }
    DestroyOwnerAndPopups(hwndOwner, hwndPopup1, hwndPopup2);
    if (hwndPlain)
        DestroyWindow(hwndPlain);
    if (hwndTopmost)
        DestroyWindow(hwndTopmost);
}

/* HWND_TOPMOST and HWND_NOTOPMOST for a window with one, two and three popups, and with a popup of a popup: all of them get and lose the state */
static void TestTopmostOnOff(BOOL bOtherTopmost, UINT cPopups, BOOL bNested)
{
    HWND hwnd[4] = { NULL }, hwndTopmost = NULL;
    HINSTANCE hInst = GetModuleHandleW(NULL);
    UINT i, Round;

    if (bOtherTopmost)
        hwndTopmost = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"SetWindowPosOwnedTest", L"topmost", WS_POPUP | WS_VISIBLE,
                                      300, 10, 50, 50, NULL, NULL, hInst, NULL);
    /* hwnd[0] owns the others, or each one the next */
    for (i = 0; i <= cPopups; i++)
    {
        hwnd[i] = CreateWindowExW(WS_EX_TOOLWINDOW, L"SetWindowPosOwnedTest", L"group", WS_POPUP | WS_VISIBLE, 10 + 10 * i, 10 + 10 * i, 100, 40,
                                  i == 0 ? NULL : bNested ? hwnd[i - 1] : hwnd[0], NULL, hInst, NULL);
    }

    for (Round = 0; Round < 2; Round++)
    {
        ok(SetWindowPos(hwnd[0], HWND_TOPMOST, 0, 0, 0, 0, FLAGS & ~SWP_NOOWNERZORDER), "SetWindowPos failed\n");
        for (i = 0; i <= cPopups; i++)
        {
            ok(IsTopmost(hwnd[i]), "%u popups, nested %d: window %u is not topmost after HWND_TOPMOST\n", cPopups, bNested, i);
            if (i > 0)
                ok(ZPos(hwnd[i]) < ZPos(hwnd[i - 1]), "%u popups, nested %d: window %u is not above window %u\n", cPopups, bNested, i, i - 1);
        }

        ok(SetWindowPos(hwnd[0], HWND_NOTOPMOST, 0, 0, 0, 0, FLAGS & ~SWP_NOOWNERZORDER), "SetWindowPos failed\n");
        for (i = 0; i <= cPopups; i++)
        {
            ok(!IsTopmost(hwnd[i]), "%u popups, nested %d: window %u is topmost after HWND_NOTOPMOST\n", cPopups, bNested, i);
            if (i > 0)
                ok(ZPos(hwnd[i]) < ZPos(hwnd[i - 1]), "%u popups, nested %d: window %u is below window %u\n", cPopups, bNested, i, i - 1);
            if (hwndTopmost)
                ok(ZPos(hwnd[i]) > ZPos(hwndTopmost), "%u popups, nested %d: window %u is above the topmost window\n", cPopups, bNested, i);
        }
    }

    for (i = cPopups + 1; i-- > 0;)
        DestroyWindow(hwnd[i]);
    if (hwndTopmost)
        DestroyWindow(hwndTopmost);
}

typedef struct
{
    const char *Name;
    UINT iWindow;     /* Owner, Popup, Second, Nested */
    UINT iAfter;      /* 0: HWND_NOTOPMOST, 1: HWND_BOTTOM, 2: behind a window that is not topmost */
    BOOL bPopupOnly;  /* Popup was made topmost and not Owner */
} OFF_CASE;

/* Owner owns Popup and Second, Popup owns Nested */
static void TestGroupLosesTopmost(void)
{
    static const OFF_CASE Cases[] =
    {
        { "Owner, HWND_NOTOPMOST",                   0, 0, FALSE },
        { "Popup, HWND_NOTOPMOST",                   1, 0, FALSE },
        { "Nested, HWND_NOTOPMOST",                  3, 0, FALSE },
        { "Owner is not topmost, HWND_NOTOPMOST",    0, 0, TRUE },
        { "Popup only, HWND_NOTOPMOST",              1, 0, TRUE },
        { "Nested, Popup only, HWND_NOTOPMOST",      3, 0, TRUE },
        { "Popup only, HWND_BOTTOM",                 1, 1, TRUE },
        { "Popup only, behind Second",               1, 2, TRUE },
    };
    HINSTANCE hInst = GetModuleHandleW(NULL);
    HWND hwnd[4], hwndAfter;
    UINT i, k;
    CHAR sz[5] = "";

    for (k = 0; k < _countof(Cases); k++)
    {
        for (i = 0; i < 4; i++)
        {
            hwnd[i] = CreateWindowExW(WS_EX_TOOLWINDOW, L"SetWindowPosOwnedTest", L"group", WS_POPUP | WS_VISIBLE, 10 + 10 * i, 10 + 10 * i, 100, 40,
                                      i == 0 ? NULL : i == 3 ? hwnd[1] : hwnd[0], NULL, hInst, NULL);
        }
        SetWindowPos(hwnd[Cases[k].bPopupOnly ? 1 : 0], HWND_TOPMOST, 0, 0, 0, 0, FLAGS & ~SWP_NOOWNERZORDER);
        for (i = 0; i < 4; i++)
            sz[i] = IsTopmost(hwnd[i]) ? '1' : '0';
        ok(!strcmp(sz, Cases[k].bPopupOnly ? "0101" : "1111"), "%s: topmost before: %s\n", Cases[k].Name, sz);

        hwndAfter = Cases[k].iAfter == 0 ? HWND_NOTOPMOST : Cases[k].iAfter == 1 ? HWND_BOTTOM : hwnd[2];
        SetWindowPos(hwnd[Cases[k].iWindow], hwndAfter, 0, 0, 0, 0, FLAGS & ~SWP_NOOWNERZORDER);
        for (i = 0; i < 4; i++)
            sz[i] = IsTopmost(hwnd[i]) ? '1' : '0';
        ok(!strcmp(sz, "0000"), "%s: topmost after: %s\n", Cases[k].Name, sz);

        for (i = 4; i-- > 0;)
            DestroyWindow(hwnd[i]);
    }
}

static HWND s_hwndLeaves;

/* One popup goes to the bottom as soon as it is moved */
static LRESULT CALLBACK LeavesProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_WINDOWPOSCHANGED && hwnd == s_hwndLeaves)
    {
        s_hwndLeaves = NULL;
        SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, FLAGS);
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* The owner is topmost, whatever a popup does in between */
static void TestPopupLeaves(void)
{
    HWND hwndOwner, hwndPopup[2], hwndPlain, hwndTopmost;
    HINSTANCE hInst = GetModuleHandleW(NULL);
    UINT i, k;

    /* Popup 0 is only moved when a topmost window is above it, and there is no taskbar without the shell */
    hwndTopmost = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"SetWindowPosOwnedTest", L"topmost", WS_POPUP | WS_VISIBLE,
                                  400, 70, 50, 50, NULL, NULL, hInst, NULL);
    ok(hwndTopmost != NULL && IsTopmost(hwndTopmost), "there is no topmost window\n");

    for (k = 0; k < 2; k++)
    {
        hwndPlain = CreateWindowExW(WS_EX_TOOLWINDOW, L"SetWindowPosOwnedTest", L"plain", WS_POPUP | WS_VISIBLE, 300, 70, 50, 50, NULL, NULL, hInst, NULL);
        hwndOwner = CreateWindowExW(WS_EX_TOOLWINDOW, L"SetWindowPosOwnedTest", L"owner", WS_POPUP | WS_VISIBLE, 10, 10, 200, 60, NULL, NULL, hInst, NULL);
        for (i = 0; i < 2; i++)
        {
            hwndPopup[i] = CreateWindowExW(WS_EX_TOOLWINDOW, L"SetWindowPosOwnedTest", L"popup", WS_POPUP | WS_VISIBLE, 20 + 10 * i, 20 + 10 * i, 100, 40,
                                           hwndOwner, NULL, hInst, NULL);
            SetWindowLongPtrW(hwndPopup[i], GWLP_WNDPROC, (LONG_PTR)LeavesProc);
        }
        s_hwndLeaves = hwndPopup[k];
        ok(SetWindowPos(hwndOwner, HWND_TOPMOST, 0, 0, 0, 0, FLAGS & ~SWP_NOOWNERZORDER), "SetWindowPos failed\n");
        ok(s_hwndLeaves == NULL, "popup %u was not moved\n", k);
        ok(IsTopmost(hwndOwner), "popup %u leaves: the owner is not topmost\n", k);
        ok(ZPos(hwndOwner) < ZPos(hwndPlain), "popup %u leaves: the owner is below a window that is not topmost\n", k);
        s_hwndLeaves = NULL;
        DestroyOwnerAndPopups(hwndOwner, hwndPopup[0], hwndPopup[1]);
        DestroyWindow(hwndPlain);
    }
    DestroyWindow(hwndTopmost);
}

START_TEST(SetWindowPosOwned)
{
    WNDCLASSW wc;
    HWND hwndOwner, hwndPopup1, hwndPopup2;
    HINSTANCE hInst = GetModuleHandleW(NULL);

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = hInst;
    wc.lpszClassName = L"SetWindowPosOwnedTest";
    if (!RegisterClassW(&wc))
    {
        skip("RegisterClassW failed\n");
        return;
    }

    /* SWP_NOOWNERZORDER: only the owner changes, the popups keep their state */
    if (CreateOwnerAndPopups(FALSE, &hwndOwner, &hwndPopup1, &hwndPopup2))
    {
        ok(!IsTopmost(hwndOwner) && !IsTopmost(hwndPopup1) && !IsTopmost(hwndPopup2), "windows are topmost at the start\n");

        ok(SetWindowPos(hwndOwner, HWND_TOPMOST, 0, 0, 0, 0, FLAGS), "SetWindowPos failed\n");
        ok(IsTopmost(hwndOwner), "owner is not topmost after HWND_TOPMOST\n");
        ok(!IsTopmost(hwndPopup1) && !IsTopmost(hwndPopup2), "popups became topmost\n");

        ok(SetWindowPos(hwndOwner, HWND_NOTOPMOST, 0, 0, 0, 0, FLAGS), "SetWindowPos failed\n");
        ok(!IsTopmost(hwndOwner), "owner is still topmost after HWND_NOTOPMOST\n");
        ok(!IsTopmost(hwndPopup1) && !IsTopmost(hwndPopup2), "popups changed their state\n");
    }
    else
    {
        skip("CreateWindowExW failed\n");
    }
    DestroyOwnerAndPopups(hwndOwner, hwndPopup1, hwndPopup2);

    /* A topmost owner that goes to the bottom and comes back, as the taskbar does for a full-screen window */
    if (CreateOwnerAndPopups(TRUE, &hwndOwner, &hwndPopup1, &hwndPopup2))
    {
        ok(IsTopmost(hwndOwner) && IsTopmost(hwndPopup1) && IsTopmost(hwndPopup2), "windows are not topmost at the start\n");

        ok(SetWindowPos(hwndOwner, HWND_BOTTOM, 0, 0, 0, 0, FLAGS), "SetWindowPos failed\n");
        ok(!IsTopmost(hwndOwner), "owner is still topmost after HWND_BOTTOM\n");
        ok(IsTopmost(hwndPopup1) && IsTopmost(hwndPopup2), "popups lost their topmost state\n");
        ok(ZPos(hwndOwner) > ZPos(hwndPopup1) && ZPos(hwndOwner) > ZPos(hwndPopup2), "owner is not below the popups\n");

        ok(SetWindowPos(hwndOwner, HWND_TOPMOST, 0, 0, 0, 0, FLAGS), "SetWindowPos failed\n");
        ok(IsTopmost(hwndOwner), "owner did not get topmost back\n");
        ok(IsTopmost(hwndPopup1) && IsTopmost(hwndPopup2), "popups lost their topmost state\n");
        ok(ZPos(hwndOwner) < ZPos(hwndPopup1) && ZPos(hwndOwner) < ZPos(hwndPopup2), "owner is not above the popups\n");

        /* The owner can leave the topmost group while its popups stay in it */
        ok(SetWindowPos(hwndOwner, HWND_NOTOPMOST, 0, 0, 0, 0, FLAGS), "SetWindowPos failed\n");
        ok(!IsTopmost(hwndOwner), "owner is still topmost after HWND_NOTOPMOST\n");
        ok(IsTopmost(hwndPopup1) && IsTopmost(hwndPopup2), "popups lost their topmost state\n");
    }
    else
    {
        skip("CreateWindowExW failed\n");
    }
    DestroyOwnerAndPopups(hwndOwner, hwndPopup1, hwndPopup2);

    TestTopmostWithPopups();
    TestTopmostOnOff(TRUE, 1, FALSE);
    TestTopmostOnOff(TRUE, 2, FALSE);
    TestTopmostOnOff(TRUE, 3, FALSE);
    TestTopmostOnOff(TRUE, 2, TRUE);
    TestTopmostOnOff(FALSE, 3, FALSE);
    TestGroupLosesTopmost();
    TestPopupLeaves();

    UnregisterClassW(wc.lpszClassName, hInst);
}
