/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A window that asks for its placement in WM_GETMINMAXINFO keeps its normal position
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static BOOL s_bAsk;
static BOOL s_bWasIconic;   /* the window was minimized when the step began */
static UINT s_cMinMax;
static BOOL s_bMinMaxIconic;
static BOOL s_bQueryOpenBeforeMinMax;
static WINDOWPLACEMENT s_Asked;

static LRESULT CALLBACK
PlacementWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    WINDOWPLACEMENT wp = { sizeof(wp) };

    if (uMsg == WM_GETMINMAXINFO && s_bAsk)
    {
        BOOL bRet = GetWindowPlacement(hWnd, &wp);

        if (s_cMinMax++ == 0)
        {
            s_bMinMaxIconic = IsIconic(hWnd);
            if (bRet)
                s_Asked = wp;
        }
    }
    else if (uMsg == WM_QUERYOPEN && s_cMinMax == 0)
    {
        s_bQueryOpenBeforeMinMax = TRUE;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static void
PumpMessages(void)
{
    MSG msg;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
}

typedef struct
{
    UINT Msg;       /* 0 for ShowWindow, or WM_SYSCOMMAND */
    UINT Cmd;
    BOOL bMaximized; /* the state the window has afterwards */
    BOOL bMinimized;
} STEP;

typedef struct
{
    const char *Name;
    STEP Steps[4];
} PATH_CASE;

#define SHOW(cmd, max, min) { 0, cmd, max, min }
#define SYS(cmd, max, min) { WM_SYSCOMMAND, cmd, max, min }

static const PATH_CASE s_Paths[] =
{
    { "max, min, restore, restore",
      { SHOW(SW_MAXIMIZE, TRUE, FALSE), SHOW(SW_MINIMIZE, FALSE, TRUE),
        SHOW(SW_RESTORE, TRUE, FALSE), SHOW(SW_RESTORE, FALSE, FALSE) } },
    { "min, restore",
      { SHOW(SW_MINIMIZE, FALSE, TRUE), SHOW(SW_RESTORE, FALSE, FALSE) } },
    { "max, min, shownormal",
      { SHOW(SW_MAXIMIZE, TRUE, FALSE), SHOW(SW_MINIMIZE, FALSE, TRUE), SHOW(SW_SHOWNORMAL, FALSE, FALSE) } },
    { "by WM_SYSCOMMAND",
      { SYS(SC_MAXIMIZE, TRUE, FALSE), SYS(SC_MINIMIZE, FALSE, TRUE),
        SYS(SC_RESTORE, TRUE, FALSE), SYS(SC_RESTORE, FALSE, FALSE) } },
    { "min, maximize, restore",
      { SHOW(SW_MINIMIZE, FALSE, TRUE), SHOW(SW_MAXIMIZE, TRUE, FALSE), SHOW(SW_RESTORE, FALSE, FALSE) } },
};

static void
TestPath(HWND hWndParent, const PATH_CASE *Path, BOOL bAsk)
{
    const char *Kind = hWndParent ? "child" : "top-level";
    DWORD Style = WS_OVERLAPPEDWINDOW | WS_VISIBLE | (hWndParent ? WS_CHILD : 0);
    WINDOWPLACEMENT Created = { sizeof(Created) }, wp = { sizeof(wp) };
    RECT rcCreated, rcMaximized = { 0 }, rc;
    HWND hWnd;
    UINT i;

    s_bAsk = FALSE;
    hWnd = CreateWindowW(L"MinimizedRestorePlacement", L"placement", Style, hWndParent ? 20 : 120,
                         hWndParent ? 20 : 100, 300, 200, hWndParent, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
    if (!hWnd)
        return;
    PumpMessages();
    GetWindowRect(hWnd, &rcCreated);
    ok(GetWindowPlacement(hWnd, &Created), "GetWindowPlacement failed, error %lu\n", GetLastError());

    for (i = 0; i < _countof(Path->Steps) && Path->Steps[i].Cmd; i++)
    {
        const STEP *Step = &Path->Steps[i];

        s_bWasIconic = IsIconic(hWnd);
        s_cMinMax = 0;
        s_bMinMaxIconic = FALSE;
        s_bQueryOpenBeforeMinMax = FALSE;
        ZeroMemory(&s_Asked, sizeof(s_Asked));
        s_bAsk = bAsk;
        if (Step->Msg)
            SendMessageW(hWnd, Step->Msg, Step->Cmd, 0);
        else
            ShowWindow(hWnd, Step->Cmd);
        PumpMessages();
        s_bAsk = FALSE;

        /* From minimized to maximized: the question comes while the window is still minimized */
        if (bAsk && s_bWasIconic && Step->bMaximized)
        {
            ok(!s_bQueryOpenBeforeMinMax && s_bMinMaxIconic,
               "%s, %s, step %u: WM_GETMINMAXINFO came to a window that was no longer minimized\n",
               Kind, Path->Name, i);
            ok(EqualRect(&s_Asked.rcNormalPosition, &Created.rcNormalPosition),
               "%s, %s, step %u: normal position inside was %s\n",
               Kind, Path->Name, i, wine_dbgstr_rect(&s_Asked.rcNormalPosition));
        }

        ok(!!IsIconic(hWnd) == Step->bMinimized && (Step->bMinimized || !!IsZoomed(hWnd) == Step->bMaximized),
           "%s, %s, ask %d, step %u: iconic %d, zoomed %d\n",
           Kind, Path->Name, bAsk, i, IsIconic(hWnd), IsZoomed(hWnd));
        ok(GetWindowPlacement(hWnd, &wp), "GetWindowPlacement failed, error %lu\n", GetLastError());
        ok(EqualRect(&wp.rcNormalPosition, &Created.rcNormalPosition),
           "%s, %s, ask %d, step %u: normal position %s\n",
           Kind, Path->Name, bAsk, i, wine_dbgstr_rect(&wp.rcNormalPosition));

        GetWindowRect(hWnd, &rc);
        if (Step->bMaximized)
        {
            if (IsRectEmpty(&rcMaximized))
                rcMaximized = rc;
            ok(EqualRect(&rc, &rcMaximized), "%s, %s, ask %d, step %u: maximized rectangle %s\n",
               Kind, Path->Name, bAsk, i, wine_dbgstr_rect(&rc));
        }
        else if (!Step->bMinimized)
        {
            ok(EqualRect(&rc, &rcCreated), "%s, %s, ask %d, step %u: window rectangle %s\n",
               Kind, Path->Name, bAsk, i, wine_dbgstr_rect(&rc));
        }
    }

    DestroyWindow(hWnd);
}

START_TEST(MinimizedRestorePlacement)
{
    WNDCLASSW wc = { 0 };
    HWND hWndParent;
    UINT i, bAsk;

    wc.lpfnWndProc = PlacementWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"MinimizedRestorePlacement";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed, error %lu\n", GetLastError());

    hWndParent = CreateWindowW(L"MinimizedRestorePlacement", L"parent", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                               60, 60, 600, 450, NULL, NULL, wc.hInstance, NULL);
    ok(hWndParent != NULL, "CreateWindowW failed, error %lu\n", GetLastError());

    for (bAsk = 0; bAsk < 2; bAsk++)
    {
        for (i = 0; i < _countof(s_Paths); i++)
        {
            TestPath(NULL, &s_Paths[i], bAsk);
            if (hWndParent)
                TestPath(hWndParent, &s_Paths[i], bAsk);
        }
    }

    if (hWndParent)
        DestroyWindow(hWndParent);
    UnregisterClassW(L"MinimizedRestorePlacement", wc.hInstance);
}
