/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Showing a minimized window: its placement, WM_QUERYOPEN and the commands given from inside
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static BOOL s_bAsk;
static BOOL s_bWasIconic;   /* the window was minimized when the step began */
static UINT s_cMinMax;
static BOOL s_bMinMaxIconic;
static BOOL s_bQueryOpenBeforeMinMax;
static WINDOWPLACEMENT s_Asked;
static BOOL s_bRefuse;      /* answer WM_QUERYOPEN with FALSE */
static UINT s_cQueryOpen;
static UINT s_uActMsg;      /* the message inside which s_nActCmd is given */
static int s_nActCmd;
static UINT s_uDestroyMsg;  /* the message inside which the window is destroyed */
static MINMAXINFO *s_pDefaults;
static HWND s_hWndWatched;  /* whose EVENT_SYSTEM_MINIMIZEEND are counted */
static UINT s_cMinimizeEnd;

static void CALLBACK
MinimizeEndProc(HWINEVENTHOOK hHook, DWORD Event, HWND hWnd, LONG idObject, LONG idChild, DWORD idThread, DWORD Time)
{
    if (hWnd == s_hWndWatched)
        s_cMinimizeEnd++;
}

static HWINEVENTHOOK
WatchMinimizeEnd(HWND hWnd)
{
    s_hWndWatched = hWnd;
    s_cMinimizeEnd = 0;
    return SetWinEventHook(EVENT_SYSTEM_MINIMIZEEND, EVENT_SYSTEM_MINIMIZEEND, NULL, MinimizeEndProc,
                           GetCurrentProcessId(), GetCurrentThreadId(), WINEVENT_OUTOFCONTEXT);
}

/* SetWindowPlacement of the window as it is, with another show command and other flags */
static void
PlaceWindow(HWND hWnd, UINT showCmd, UINT flags)
{
    WINDOWPLACEMENT wp = { sizeof(wp) };

    ok(GetWindowPlacement(hWnd, &wp), "GetWindowPlacement failed, error %lu\n", GetLastError());
    wp.showCmd = showCmd;
    wp.flags = flags;
    ok(SetWindowPlacement(hWnd, &wp), "SetWindowPlacement failed, error %lu\n", GetLastError());
}

#define ACT_PLACEMENT (-1) /* SetWindowPlacement(SW_SHOWNORMAL) instead of a ShowWindow command */

static LRESULT CALLBACK
PlacementWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    WINDOWPLACEMENT wp = { sizeof(wp) };

    if (uMsg == WM_QUERYOPEN)
    {
        s_cQueryOpen++;
        if (s_bRefuse)
            return FALSE;
    }
    if (uMsg == s_uDestroyMsg)
    {
        s_uDestroyMsg = 0;
        DestroyWindow(hWnd);
        return uMsg == WM_QUERYOPEN;
    }
    if (uMsg == s_uActMsg)
    {
        /* Once, and for the window's own command from inside the message */
        s_uActMsg = 0;
        if (s_nActCmd == ACT_PLACEMENT)
            PlaceWindow(hWnd, SW_SHOWNORMAL, 0);
        else
            ShowWindow(hWnd, s_nActCmd);
    }
    if (uMsg == WM_GETMINMAXINFO && s_pDefaults)
        *s_pDefaults = *(MINMAXINFO *)lParam;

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

/* Whether hWnd stands above hWndOther among the windows of the desktop */
static BOOL
IsAbove(HWND hWnd, HWND hWndOther)
{
    HWND hWndNext;

    if (!hWndOther)
        return FALSE;
    for (hWndNext = GetWindow(hWnd, GW_HWNDNEXT); hWndNext; hWndNext = GetWindow(hWndNext, GW_HWNDNEXT))
    {
        if (hWndNext == hWndOther)
            return TRUE;
    }
    return FALSE;
}

typedef struct
{
    const char *Name;
    BOOL bWasMaximized;     /* before it was minimized */
    int Cmd;                /* given to the minimized window */
    UINT ActMsg;
    int ActCmd;             /* given from inside that message */
    BOOL bRefuse;
    BOOL bMaximized;        /* the state afterwards */
    BOOL bMinimized;
} COMMAND_CASE;

static const COMMAND_CASE s_Commands[] =
{
    { "restore refused", FALSE, SW_RESTORE, 0, 0, TRUE, FALSE, TRUE },
    { "restore of a maximized window refused", TRUE, SW_RESTORE, 0, 0, TRUE, FALSE, TRUE },
    { "show default", TRUE, SW_SHOWDEFAULT, 0, 0, FALSE, FALSE, FALSE },
    { "show without activation", TRUE, SW_SHOWNOACTIVATE, 0, 0, FALSE, TRUE, FALSE },
    { "restore, restored inside WM_QUERYOPEN", FALSE, SW_RESTORE, WM_QUERYOPEN, SW_RESTORE, FALSE, FALSE, FALSE },
    { "restore, maximized inside WM_QUERYOPEN", FALSE, SW_RESTORE, WM_QUERYOPEN, SW_MAXIMIZE, FALSE, FALSE, FALSE },
    { "restore to maximized, shown normal inside WM_QUERYOPEN",
      TRUE, SW_RESTORE, WM_QUERYOPEN, SW_SHOWNORMAL, FALSE, TRUE, FALSE },
    { "maximize, shown normal inside WM_GETMINMAXINFO",
      FALSE, SW_MAXIMIZE, WM_GETMINMAXINFO, SW_SHOWNORMAL, FALSE, TRUE, FALSE },
    { "maximize refused", FALSE, SW_MAXIMIZE, 0, 0, TRUE, FALSE, TRUE },
    { "show normal refused", FALSE, SW_SHOWNORMAL, 0, 0, TRUE, FALSE, TRUE },
    { "show without activation refused", TRUE, SW_SHOWNOACTIVATE, 0, 0, TRUE, FALSE, TRUE },
    { "show default refused", TRUE, SW_SHOWDEFAULT, 0, 0, TRUE, FALSE, TRUE },
    { "show normal, restored inside WM_QUERYOPEN",
      FALSE, SW_SHOWNORMAL, WM_QUERYOPEN, SW_RESTORE, FALSE, FALSE, FALSE },
    { "show without activation, shown normal inside WM_GETMINMAXINFO",
      TRUE, SW_SHOWNOACTIVATE, WM_GETMINMAXINFO, SW_SHOWNORMAL, FALSE, TRUE, FALSE },
};

static void
TestCommand(HWND hWndParent, const COMMAND_CASE *Case)
{
    const char *Kind = hWndParent ? "child" : "top-level";
    DWORD Style = WS_OVERLAPPEDWINDOW | WS_VISIBLE | (hWndParent ? WS_CHILD : 0);
    RECT rcCreated, rcMaximized, rc;
    UINT cQueryOpen;
    HWINEVENTHOOK hHook;
    HWND hWnd, hWndPopup = NULL, hWndOther = NULL;
    /* a refused top-level window keeps its place below another window, and its owned popup stays hidden */
    BOOL bStays = !hWndParent && !Case->ActMsg && Case->bRefuse;

    hWnd = CreateWindowW(L"MinimizedRestorePlacement", L"command", Style, hWndParent ? 20 : 120,
                         hWndParent ? 20 : 100, 300, 200, hWndParent, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
    if (!hWnd)
        return;
    PumpMessages();
    GetWindowRect(hWnd, &rcCreated);
    if (bStays)
    {
        hWndPopup = CreateWindowW(L"static", L"owned popup", WS_POPUP | WS_CAPTION | WS_VISIBLE, 140, 140,
                                  200, 100, hWnd, NULL, GetModuleHandleW(NULL), NULL);
        ok(hWndPopup != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
    }
    ShowWindow(hWnd, SW_MAXIMIZE);
    GetWindowRect(hWnd, &rcMaximized);
    if (!Case->bWasMaximized)
        ShowWindow(hWnd, SW_RESTORE);
    ShowWindow(hWnd, SW_MINIMIZE);
    PumpMessages();
    if (bStays)
    {
        hWndOther = CreateWindowW(L"static", L"other", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 340, 120,
                                  300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
        ok(hWndOther != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
        PumpMessages();
        ok(IsAbove(hWndOther, hWnd) && !IsWindowVisible(hWndPopup), "%s, %s: not set up\n", Kind, Case->Name);
    }

    s_bRefuse = Case->bRefuse;
    s_uActMsg = Case->ActMsg;
    s_nActCmd = Case->ActCmd;
    s_cQueryOpen = 0;
    hHook = WatchMinimizeEnd(hWnd);
    ShowWindow(hWnd, Case->Cmd);
    PumpMessages();
    UnhookWinEvent(hHook);
    cQueryOpen = s_cQueryOpen;
    s_bRefuse = FALSE;
    s_uActMsg = 0;

    ok(!!IsIconic(hWnd) == Case->bMinimized && (Case->bMinimized || !!IsZoomed(hWnd) == Case->bMaximized),
       "%s, %s: iconic %d, zoomed %d\n", Kind, Case->Name, IsIconic(hWnd), IsZoomed(hWnd));
    /* A command from inside WM_QUERYOPEN asks for itself. One from inside WM_GETMINMAXINFO opens the window
       before the outer one has asked: that one does not ask any more */
    ok(cQueryOpen == (Case->ActMsg == WM_QUERYOPEN ? 2u : 1u), "%s, %s: %u WM_QUERYOPEN\n",
       Kind, Case->Name, cQueryOpen);
    /* A refused window stays as it is: it is not activated, and nothing says that it was restored. What the
       commands given from inside announce is not looked at here */
    if (!Case->ActMsg)
    {
        ok(s_cMinimizeEnd == (Case->bRefuse ? 0u : 1u), "%s, %s: %u EVENT_SYSTEM_MINIMIZEEND\n",
           Kind, Case->Name, s_cMinimizeEnd);
        if (!hWndParent && (Case->bRefuse || Case->Cmd == SW_SHOWNOACTIVATE))
        {
            ok(GetActiveWindow() != hWnd && GetFocus() != hWnd, "%s, %s: the window was activated\n",
               Kind, Case->Name);
        }
    }
    if (bStays)
    {
        ok(IsAbove(hWndOther, hWnd), "%s, %s: the refused window was raised\n", Kind, Case->Name);
        ok(!IsWindowVisible(hWndPopup), "%s, %s: the owned popup was shown\n", Kind, Case->Name);
        DestroyWindow(hWndOther);
    }
    /* SW_SHOWNOACTIVATE raises the window it opens all the same */
    if (!hWndParent && !Case->ActMsg && !Case->bRefuse && Case->Cmd == SW_SHOWNOACTIVATE)
        ok(IsAbove(hWnd, GetActiveWindow()), "%s, %s: not raised\n", Kind, Case->Name);
    if (!Case->bMinimized)
    {
        GetWindowRect(hWnd, &rc);
        ok(EqualRect(&rc, Case->bMaximized ? &rcMaximized : &rcCreated), "%s, %s: window rectangle %s\n",
           Kind, Case->Name, wine_dbgstr_rect(&rc));
    }

    DestroyWindow(hWnd);
}

/* A hidden minimized window that refuses to open is not shown; one that accepts is (the control) */
static void
TestHidden(BOOL bCreatedMinimized, BOOL bWasMaximized, int Cmd, BOOL bRefuse)
{
    HWND hWnd, hWndOther;
    BOOL bReturned;

    hWnd = CreateWindowW(L"MinimizedRestorePlacement", L"hidden",
                         bCreatedMinimized ? WS_OVERLAPPEDWINDOW | WS_MINIMIZE : WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                         120, 100, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
    if (!hWnd)
        return;
    if (!bCreatedMinimized)
    {
        if (bWasMaximized)
            ShowWindow(hWnd, SW_MAXIMIZE);
        ShowWindow(hWnd, SW_MINIMIZE);
        ShowWindow(hWnd, SW_HIDE);
    }
    hWndOther = CreateWindowW(L"static", L"other", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 340, 120,
                              300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWndOther != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
    PumpMessages();

    s_bRefuse = bRefuse;
    bReturned = ShowWindow(hWnd, Cmd);
    PumpMessages();
    s_bRefuse = FALSE;

    ok(!bReturned, "created %d, max %d, command %d, refuse %d: was visible\n",
       bCreatedMinimized, bWasMaximized, Cmd, bRefuse);
    ok(!!IsWindowVisible(hWnd) == !bRefuse && !!IsIconic(hWnd) == bRefuse,
       "created %d, max %d, command %d, refuse %d: visible %d, iconic %d\n",
       bCreatedMinimized, bWasMaximized, Cmd, bRefuse, IsWindowVisible(hWnd), IsIconic(hWnd));
    if (bRefuse)
    {
        ok(GetActiveWindow() != hWnd && IsAbove(hWndOther, hWnd),
           "created %d, max %d, command %d: activated or raised\n", bCreatedMinimized, bWasMaximized, Cmd);
    }

    DestroyWindow(hWndOther);
    DestroyWindow(hWnd);
}

/* SetWindowPlacement on a minimized window: it replaces whether the window is to come back maximized */
static void
TestPlacement(BOOL bWasMaximized, UINT showCmd, UINT flags, BOOL bRefuse)
{
    WINDOWPLACEMENT wp = { sizeof(wp) };
    BOOL bMaximized = (showCmd == SW_SHOWMAXIMIZED);
    UINT Expected = bRefuse ? flags : bMaximized ? WPF_RESTORETOMAXIMIZED : 0;
    HWND hWnd;

    hWnd = CreateWindowW(L"MinimizedRestorePlacement", L"placed", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                         120, 100, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
    if (!hWnd)
        return;
    if (bWasMaximized)
        ShowWindow(hWnd, SW_MAXIMIZE);
    ShowWindow(hWnd, SW_MINIMIZE);
    PumpMessages();

    s_bRefuse = bRefuse;
    PlaceWindow(hWnd, showCmd, flags);
    PumpMessages();
    s_bRefuse = FALSE;

    ok(!!IsIconic(hWnd) == bRefuse && (bRefuse || !!IsZoomed(hWnd) == bMaximized),
       "max %d, show %u, flags %u, refuse %d: iconic %d, zoomed %d\n",
       bWasMaximized, showCmd, flags, bRefuse, IsIconic(hWnd), IsZoomed(hWnd));
    ok(GetWindowPlacement(hWnd, &wp), "GetWindowPlacement failed, error %lu\n", GetLastError());
    ok((wp.flags & WPF_RESTORETOMAXIMIZED) == Expected, "max %d, show %u, flags %u, refuse %d: flags %x\n",
       bWasMaximized, showCmd, flags, bRefuse, wp.flags);
    DestroyWindow(hWnd);
}

/* A window opened by SetWindowPlacement from inside WM_QUERYOPEN announces the end of the minimized state once */
static void
TestOpenedInside(void)
{
    HWINEVENTHOOK hHook;
    HWND hWnd;

    hWnd = CreateWindowW(L"MinimizedRestorePlacement", L"inside", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                         120, 100, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
    if (!hWnd)
        return;
    ShowWindow(hWnd, SW_MINIMIZE);
    PumpMessages();

    s_uActMsg = WM_QUERYOPEN;
    s_nActCmd = ACT_PLACEMENT;
    hHook = WatchMinimizeEnd(hWnd);
    ShowWindow(hWnd, SW_RESTORE);
    PumpMessages();
    UnhookWinEvent(hHook);
    s_uActMsg = 0;
    ok(!IsIconic(hWnd), "The window is minimized\n");
    ok(s_cMinimizeEnd == 1, "%u EVENT_SYSTEM_MINIMIZEEND\n", s_cMinimizeEnd);
    DestroyWindow(hWnd);
}

/* A window destroyed inside one of the two messages stays destroyed, and the thread goes on */
static void
TestDestroyInside(UINT Msg, int Cmd)
{
    HWND hWnd;

    hWnd = CreateWindowW(L"MinimizedRestorePlacement", L"destroyed", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                         120, 100, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
    if (!hWnd)
        return;
    if (Cmd == SW_RESTORE)
        ShowWindow(hWnd, SW_MAXIMIZE);
    ShowWindow(hWnd, SW_MINIMIZE);
    PumpMessages();

    s_uDestroyMsg = Msg;
    ShowWindow(hWnd, Cmd);
    PumpMessages();
    ok(s_uDestroyMsg == 0, "Message %u did not come, command %d\n", Msg, Cmd);
    s_uDestroyMsg = 0;
    ok(!IsWindow(hWnd), "The window destroyed in message %u is there, command %d\n", Msg, Cmd);
}

/* A maximized MDI child comes back from minimized to the same rectangle */
static void
TestMdiChild(void)
{
    CLIENTCREATESTRUCT ccs = { NULL, 1000 };
    static const int Commands[] = { SW_RESTORE, SW_MAXIMIZE };
    HWND hWndFrame, hWndClient, hWnd;
    RECT rcMaximized, rc;
    UINT i;

    hWndFrame = CreateWindowW(L"MinimizedRestorePlacement", L"frame", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                              60, 60, 600, 450, NULL, NULL, GetModuleHandleW(NULL), NULL);
    hWndClient = CreateWindowW(L"MDICLIENT", NULL, WS_CHILD | WS_VISIBLE, 0, 0, 580, 400,
                               hWndFrame, (HMENU)1, GetModuleHandleW(NULL), &ccs);
    ok(hWndClient != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
    hWnd = CreateMDIWindowW(L"MinimizedRestorePlacementMdi", L"child", WS_VISIBLE | WS_OVERLAPPEDWINDOW,
                            20, 20, 300, 200, hWndClient, GetModuleHandleW(NULL), 0);
    ok(hWnd != NULL, "CreateMDIWindowW failed, error %lu\n", GetLastError());
    if (hWnd)
    {
        ShowWindow(hWnd, SW_MAXIMIZE);
        GetWindowRect(hWnd, &rcMaximized);
        for (i = 0; i < _countof(Commands); i++)
        {
            ShowWindow(hWnd, SW_MINIMIZE);
            ShowWindow(hWnd, Commands[i]);
            PumpMessages();
            GetWindowRect(hWnd, &rc);
            ok(IsZoomed(hWnd) && EqualRect(&rc, &rcMaximized), "MDI child, command %d: zoomed %d, %s\n",
               Commands[i], IsZoomed(hWnd), wine_dbgstr_rect(&rc));
        }
    }
    DestroyWindow(hWndFrame);
}

/* AdjustWindowRectEx gives a minimized window the frame it has otherwise */
static void
TestAdjustMinimized(DWORD Style)
{
    RECT rc = { 0, 0, 100, 100 }, rcMinimized = { 0, 0, 100, 100 };

    AdjustWindowRectEx(&rc, Style, FALSE, 0);
    AdjustWindowRectEx(&rcMinimized, Style | WS_MINIMIZE, FALSE, 0);
    ok(EqualRect(&rc, &rcMinimized), "style %08lx: %s while minimized\n", Style,
       wine_dbgstr_rect(&rcMinimized));
}

/* The default maximized size and position of a child window do not change while it is minimized */
static void
TestChildDefaults(HWND hWndParent, DWORD FrameStyle)
{
    MINMAXINFO Normal = { { 0 } }, Minimized = { { 0 } };
    HWND hWnd;

    hWnd = CreateWindowW(L"MinimizedRestorePlacement", L"defaults", WS_CHILD | WS_VISIBLE | FrameStyle,
                         20, 20, 300, 200, hWndParent, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "CreateWindowW failed, error %lu\n", GetLastError());
    if (!hWnd)
        return;

    s_pDefaults = &Normal;
    SetWindowPos(hWnd, NULL, 0, 0, 1, 1, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    s_pDefaults = NULL;
    ShowWindow(hWnd, SW_MINIMIZE);
    s_pDefaults = &Minimized;
    SetWindowPos(hWnd, NULL, 0, 0, 1, 1, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    s_pDefaults = NULL;

    ok(Normal.ptMaxSize.x != 0 && Minimized.ptMaxSize.x == Normal.ptMaxSize.x &&
       Minimized.ptMaxSize.y == Normal.ptMaxSize.y,
       "style %08lx: maximized size %ld,%ld and %ld,%ld while minimized\n", FrameStyle,
       Normal.ptMaxSize.x, Normal.ptMaxSize.y, Minimized.ptMaxSize.x, Minimized.ptMaxSize.y);
    ok(Minimized.ptMaxPosition.x == Normal.ptMaxPosition.x && Minimized.ptMaxPosition.y == Normal.ptMaxPosition.y,
       "style %08lx: maximized position %ld,%ld and %ld,%ld while minimized\n", FrameStyle,
       Normal.ptMaxPosition.x, Normal.ptMaxPosition.y, Minimized.ptMaxPosition.x, Minimized.ptMaxPosition.y);

    DestroyWindow(hWnd);
}

START_TEST(MinimizedRestorePlacement)
{
    WNDCLASSW wc = { 0 };
    STARTUPINFOW si = { sizeof(si) };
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

    GetStartupInfoW(&si);
    for (i = 0; i < _countof(s_Commands); i++)
    {
        /* SW_SHOWDEFAULT and SW_SHOWNORMAL stand for the command in the startup information, where there is one */
        if ((s_Commands[i].Cmd == SW_SHOWDEFAULT || s_Commands[i].Cmd == SW_SHOWNORMAL) &&
            (si.dwFlags & STARTF_USESHOWWINDOW))
        {
            skip("The command of the startup information is taken instead\n");
            continue;
        }
        TestCommand(NULL, &s_Commands[i]);
        if (hWndParent)
            TestCommand(hWndParent, &s_Commands[i]);
    }

    if (hWndParent)
    {
        TestChildDefaults(hWndParent, WS_OVERLAPPEDWINDOW);
        TestChildDefaults(hWndParent, WS_THICKFRAME);
        DestroyWindow(hWndParent);
    }

    for (i = 0; i < 16; i++)
    {
        static const UINT Commands[] = { SW_SHOWNORMAL, SW_RESTORE, SW_SHOWMAXIMIZED, SW_RESTORE };

        /* The fourth: SW_RESTORE gives the normal position also with WPF_RESTORETOMAXIMIZED in the placement */
        TestPlacement((i & 4) != 0, Commands[i & 3], (i & 3) == 3 ? WPF_RESTORETOMAXIMIZED : 0, (i & 8) != 0);
    }
    TestOpenedInside();

    for (i = 0; i < 24; i++)
    {
        static const int Commands[] = { SW_RESTORE, SW_SHOWNORMAL, SW_SHOWDEFAULT, SW_MAXIMIZE };
        int Cmd = Commands[i & 3];

        if ((Cmd == SW_SHOWDEFAULT || Cmd == SW_SHOWNORMAL) && (si.dwFlags & STARTF_USESHOWWINDOW))
            continue;
        /* minimized and hidden, the same from maximized, and created minimized without WS_VISIBLE */
        TestHidden(i / 8 == 2, i / 8 == 1, Cmd, !(i & 4));
    }

    TestDestroyInside(WM_GETMINMAXINFO, SW_RESTORE);
    TestDestroyInside(WM_GETMINMAXINFO, SW_MAXIMIZE);
    TestDestroyInside(WM_QUERYOPEN, SW_RESTORE);
    TestDestroyInside(WM_QUERYOPEN, SW_MAXIMIZE);

    wc.lpfnWndProc = DefMDIChildProcW;
    wc.lpszClassName = L"MinimizedRestorePlacementMdi";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed, error %lu\n", GetLastError());
    TestMdiChild();
    UnregisterClassW(L"MinimizedRestorePlacementMdi", wc.hInstance);

    TestAdjustMinimized(WS_OVERLAPPEDWINDOW);
    TestAdjustMinimized(WS_CHILD | WS_THICKFRAME);
    UnregisterClassW(L"MinimizedRestorePlacement", wc.hInstance);
}
