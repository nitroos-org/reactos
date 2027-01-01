/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window that gets the foreground when the active window is destroyed or hidden
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Main is the active window. Gone comes, takes the foreground and goes away: Main has the foreground again, whatever lies between.
 * Top is a topmost window that is next in the z-order; Other is a window that is not topmost, directly above Main.
 * Only when Main cannot take the foreground, the next window of the z-order gets it, and the taskbar is passed over.
 */

#include "precomp.h"

typedef enum { DESTROY, HIDE } HOW;

typedef enum { NO_TOP, PLAIN_TOP, TOOL_TOP } TOP;
typedef enum { NORMAL, DISABLED, HIDDEN, MINIMIZED } STATE;

typedef struct
{
    const char *Name;
    DWORD ExStyle;       /* of Gone */
    BOOL bMainThread;    /* Gone is a window of the thread of Main */
    HOW How;
    TOP Top;
    BOOL bOther;
    STATE State;         /* of Main, when Gone goes away */
    char Expected;       /* M, T, O: Main, Top, Other */
    DWORD MainExStyle;
} GONE_CASE;

static const GONE_CASE Cases[] =
{
#define TOPTOOL (WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_APPWINDOW)
    { "topmost, destroyed",                                  TOPTOOL,       FALSE, DESTROY, NO_TOP,    FALSE, NORMAL,    'M' },
    { "topmost, hidden",                                     TOPTOOL,       FALSE, HIDE,    NO_TOP,    FALSE, NORMAL,    'M' },
    { "only topmost, destroyed",                             WS_EX_TOPMOST, FALSE, DESTROY, NO_TOP,    FALSE, NORMAL,    'M' },
    { "topmost, the thread of Main, destroyed",              TOPTOOL,       TRUE,  DESTROY, NO_TOP,    FALSE, NORMAL,    'M' },
    { "topmost, the thread of Main, hidden",                 TOPTOOL,       TRUE,  HIDE,    NO_TOP,    FALSE, NORMAL,    'M' },
    { "not topmost, destroyed",                              0,             FALSE, DESTROY, NO_TOP,    FALSE, NORMAL,    'M' },
    { "not topmost, hidden",                                 0,             FALSE, HIDE,    NO_TOP,    FALSE, NORMAL,    'M' },
    { "topmost, destroyed, Other above Main",                TOPTOOL,       FALSE, DESTROY, NO_TOP,    TRUE,  NORMAL,    'M' },
    { "topmost, hidden, Other above Main",                   TOPTOOL,       FALSE, HIDE,    NO_TOP,    TRUE,  NORMAL,    'M' },
    { "topmost, the thread of Main, destroyed, Other above", TOPTOOL,       TRUE,  DESTROY, NO_TOP,    TRUE,  NORMAL,    'M' },
    { "not topmost, destroyed, Other above Main",            0,             FALSE, DESTROY, NO_TOP,    TRUE,  NORMAL,    'M' },
    { "not topmost, the thread of Main, destroyed, Other",   0,             TRUE,  DESTROY, NO_TOP,    TRUE,  NORMAL,    'M' },
    { "topmost, destroyed, Top",                             TOPTOOL,       FALSE, DESTROY, PLAIN_TOP, FALSE, NORMAL,    'M' },
    { "topmost, hidden, Top",                                TOPTOOL,       FALSE, HIDE,    PLAIN_TOP, FALSE, NORMAL,    'M' },
    { "topmost, destroyed, Top is a tool window",            TOPTOOL,       FALSE, DESTROY, TOOL_TOP,  FALSE, NORMAL,    'M' },
    { "topmost, the thread of Main, destroyed, Top",         TOPTOOL,       TRUE,  DESTROY, PLAIN_TOP, FALSE, NORMAL,    'M' },
    { "not topmost, destroyed, Top",                         0,             FALSE, DESTROY, PLAIN_TOP, FALSE, NORMAL,    'M' },
    { "topmost, destroyed, Top, Other above Main",           TOPTOOL,       FALSE, DESTROY, PLAIN_TOP, TRUE,  NORMAL,    'M' },
    { "topmost, destroyed, Main disabled",                   TOPTOOL,       FALSE, DESTROY, NO_TOP,    TRUE,  DISABLED,  'O' },
    { "topmost, destroyed, Main hidden",                     TOPTOOL,       FALSE, DESTROY, NO_TOP,    TRUE,  HIDDEN,    'O' },
    { "topmost, destroyed, Main minimized",                  TOPTOOL,       FALSE, DESTROY, NO_TOP,    TRUE,  MINIMIZED, 'O' },
    { "topmost, destroyed, Main hidden, Top",                TOPTOOL,       FALSE, DESTROY, PLAIN_TOP, TRUE,  HIDDEN,    'T' },
    { "topmost, destroyed, Main is topmost",                 TOPTOOL,       FALSE, DESTROY, NO_TOP,    FALSE, NORMAL,    'M', WS_EX_TOPMOST },
    { "topmost, destroyed, Main is a topmost tool window",   TOPTOOL,       FALSE, DESTROY, NO_TOP,    TRUE,  NORMAL,    'M', WS_EX_TOPMOST | WS_EX_TOOLWINDOW },
    { "topmost, hidden, Main is a topmost tool window",      TOPTOOL,       FALSE, HIDE,    NO_TOP,    TRUE,  NORMAL,    'M', WS_EX_TOPMOST | WS_EX_TOOLWINDOW },
#undef TOPTOOL
};

typedef struct
{
    HANDLE hThread, hWork, hDone;
    const GONE_CASE *Case; /* the window to make; NULL: take it away */
    BOOL bTop, bEnd;
    HOW How;
    HWND hwnd;
} WORKER;

static void Pump(DWORD ms)
{
    DWORD start = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(5);
    } while (GetTickCount() - start < ms);
}

static HWND Create(DWORD ExStyle, int x, int y, BOOL bActivate)
{
    HWND hwnd = CreateWindowExW(ExStyle, L"NextForeground", L"NextForeground", WS_POPUP | WS_CAPTION, x, y, 200, 80, NULL, NULL, GetModuleHandleW(NULL), NULL);

    if (bActivate)
    {
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
    }
    else
    {
        SetWindowPos(hwnd, (ExStyle & WS_EX_TOPMOST) ? HWND_TOPMOST : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    return hwnd;
}

static void Remove(HWND hwnd, HOW How)
{
    if (How == DESTROY)
        DestroyWindow(hwnd);
    else
        ShowWindow(hwnd, SW_HIDE);
}

static DWORD WINAPI WorkerThread(PVOID p)
{
    WORKER *w = p;
    MSG msg;

    while (!w->bEnd)
    {
        if (MsgWaitForMultipleObjects(1, &w->hWork, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0)
        {
            if (w->Case)
            {
                if (w->bTop)
                    w->hwnd = Create(WS_EX_TOPMOST | (w->Case->Top == TOOL_TOP ? WS_EX_TOOLWINDOW : 0), 260, 40, FALSE);
                else
                    w->hwnd = Create(w->Case->ExStyle, 60, 60, TRUE);
            }
            else if (w->hwnd)
                Remove(w->hwnd, w->How);
            SetEvent(w->hDone);
        }
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    }
    if (w->hwnd && IsWindow(w->hwnd))
        DestroyWindow(w->hwnd);
    return 0;
}

/* The thread of Main goes on with its messages while another thread works */
static void Run(WORKER *w, const GONE_CASE *Case)
{
    DWORD start = GetTickCount();

    w->Case = Case;
    SetEvent(w->hWork);
    while (WaitForSingleObject(w->hDone, 0) != WAIT_OBJECT_0 && GetTickCount() - start < 5000)
        Pump(5);
}

static void Start(WORKER *w)
{
    ZeroMemory(w, sizeof(*w));
    w->hWork = CreateEventW(NULL, FALSE, FALSE, NULL);
    w->hDone = CreateEventW(NULL, FALSE, FALSE, NULL);
    w->hThread = CreateThread(NULL, 0, WorkerThread, w, 0, NULL);
}

static void Stop(WORKER *w)
{
    w->bEnd = TRUE;
    w->How = DESTROY;
    Run(w, NULL);
    WaitForSingleObject(w->hThread, 5000);
    CloseHandle(w->hThread);
    CloseHandle(w->hWork);
    CloseHandle(w->hDone);
}

static HWND WaitForeground(HWND hwnd, DWORD ms)
{
    DWORD start = GetTickCount();

    while (GetForegroundWindow() != hwnd && GetTickCount() - start < ms)
        Pump(10);
    return GetForegroundWindow();
}

static void TestCase(const GONE_CASE *c)
{
    WORKER Gone, Top;
    HWND hwndMain, hwndOther = NULL, hwndGone, hwndExpected, hwndNow;
    CHAR szClass[64] = "";

    Start(&Gone);
    Start(&Top);
    hwndMain = Create(c->MainExStyle, 40, 40, TRUE);
    if (c->bOther)
        hwndOther = Create(0, 40, 160, FALSE);
    if (c->bOther && !c->MainExStyle)
    {
        SetWindowPos(hwndMain, hwndOther, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    Top.bTop = TRUE;
    if (c->Top != NO_TOP)
        Run(&Top, c);
    if (WaitForeground(hwndMain, 1000) != hwndMain)
    {
        skip("%s: Main is not in the foreground\n", c->Name);
        goto Done;
    }

    if (c->bMainThread)
        hwndGone = Create(c->ExStyle, 60, 60, TRUE);
    else
    {
        Run(&Gone, c);
        hwndGone = Gone.hwnd;
    }
    if (WaitForeground(hwndGone, 1000) != hwndGone)
        skip("%s: Gone is not in the foreground\n", c->Name);
    else
    {
        hwndExpected = c->Expected == 'M' ? hwndMain : c->Expected == 'T' ? Top.hwnd : hwndOther;
        if (c->State == DISABLED)
            EnableWindow(hwndMain, FALSE);
        else if (c->State == HIDDEN)
            ShowWindow(hwndMain, SW_HIDE);
        else if (c->State == MINIMIZED)
            ShowWindow(hwndMain, SW_SHOWMINNOACTIVE);
        Pump(50);
        Gone.How = c->How;
        if (c->bMainThread)
            Remove(hwndGone, c->How);
        else
            Run(&Gone, NULL);
        WaitForeground(hwndExpected, 1000);
        Pump(100);
        hwndNow = GetForegroundWindow();
        if (hwndNow)
            GetClassNameA(hwndNow, szClass, sizeof(szClass));
        if (hwndNow && hwndNow != hwndMain && hwndNow != hwndOther && hwndNow != Top.hwnd && hwndNow != hwndGone && strcmp(szClass, "Shell_TrayWnd"))
        {
            skip("%s: a window of another program (class %s) is in the foreground\n", c->Name, szClass);
        }
        else
        {
            ok(hwndNow == hwndExpected, "%s: the foreground is %s, expected %c\n", c->Name,
               !hwndNow ? "none" : hwndNow == hwndMain ? "Main" : hwndNow == Top.hwnd ? "Top" : hwndNow == hwndOther ? "Other" :
               hwndNow == hwndGone ? "Gone" : "the taskbar", c->Expected);
            if (c->Expected == 'M')
                ok(GetActiveWindow() == hwndMain, "%s: the active window is %p, expected %p\n", c->Name, GetActiveWindow(), hwndMain);
        }
    }
    if (c->bMainThread && IsWindow(hwndGone))
        DestroyWindow(hwndGone);
Done:
    Stop(&Gone);
    Stop(&Top);
    if (hwndOther)
        DestroyWindow(hwndOther);
    DestroyWindow(hwndMain);
    Pump(20);
}

static HWND s_hwndCloses;
static WPARAM s_wCloses;

/* A window that closes itself when it is activated, or when it is no longer active */
static LRESULT CALLBACK ClosesProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_ACTIVATE && hwnd == s_hwndCloses && !LOWORD(wParam) == !s_wCloses)
    {
        s_hwndCloses = NULL;
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

#define CHILD_FOREGROUND (WM_APP + 1) /* wParam: the window that gets the foreground */
#define CHILD_REMOVE     (WM_APP + 2) /* wParam: HOW */
#define CHILD_END        (WM_APP + 3)

static LRESULT CALLBACK ChildProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case CHILD_FOREGROUND:
            return SetForegroundWindow((HWND)wParam);
        case CHILD_REMOVE:
            Remove(hwnd, (HOW)wParam);
            return 1;
        case CHILD_END:
            PostQuitMessage(0);
            return 1;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* The other process: one window, for 30 seconds at the most */
static void Child(const char *Name)
{
    HWND hwnd = Create(0, !strcmp(Name, "Next") ? 40 : 260, 160, FALSE);
    UINT_PTR Timer = SetTimer(NULL, 0, 30000, NULL);
    MSG msg;

    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)ChildProc);
    SetWindowTextA(hwnd, Name); /* the other side waits for it */
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        if (!msg.hwnd && msg.message == WM_TIMER && msg.wParam == Timer)
            break;
        DispatchMessageW(&msg);
    }
}

static HWND StartChild(const char *Name, PROCESS_INFORMATION *pi)
{
    STARTUPINFOA si = { sizeof(si) };
    char szCommand[MAX_PATH + 40];
    char **argv;
    HWND hwnd;
    DWORD pid;
    UINT i;

    winetest_get_mainargs(&argv);
    sprintf(szCommand, "\"%s\" NextForeground child %s", argv[0], Name);
    if (!CreateProcessA(NULL, szCommand, NULL, NULL, FALSE, 0, NULL, NULL, &si, pi))
    {
        pi->hProcess = NULL;
        return NULL;
    }
    CloseHandle(pi->hThread);
    for (i = 0; i < 200; i++)
    {
        hwnd = FindWindowA("NextForeground", Name);
        if (hwnd && GetWindowThreadProcessId(hwnd, &pid) && pid == pi->dwProcessId)
            return hwnd;
        Pump(20);
    }
    return NULL;
}

static void EndChild(HWND hwnd, PROCESS_INFORMATION *pi)
{
    DWORD_PTR Result;

    if (!pi->hProcess)
        return;
    if (!hwnd || !IsWindow(hwnd) || !SendMessageTimeoutW(hwnd, CHILD_END, 0, 0, SMTO_NORMAL, 2000, &Result) ||
        WaitForSingleObject(pi->hProcess, 5000) != WAIT_OBJECT_0)
    {
        TerminateProcess(pi->hProcess, 0);
        WaitForSingleObject(pi->hProcess, 5000);
    }
    CloseHandle(pi->hProcess);
}

static void Order(HWND hwnd, HWND hwndAfter)
{
    SetWindowPos(hwnd, hwndAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

/*
 * The window before and the one that goes away belong to different processes, and the window before is at the bottom.
 * bBeforeOther: before is the window of the other process, Gone and Main, the next one, are ours.
 * Otherwise before is Main, Gone is the window of the other process, and the next one is the window of a third process.
 */
static void TestOtherProcess(BOOL bBeforeOther, DWORD ExStyle, HOW How)
{
    PROCESS_INFORMATION piOther = { 0 }, piNext = { 0 };
    HWND hwndMain, hwndOther, hwndNext = NULL, hwndGone = NULL, hwndExpected, hwndNow;
    DWORD_PTR Result;
    const char *Name = bBeforeOther ? (ExStyle ? "back to another process, topmost" : "back to another process") :
                                      (How == HIDE ? "back from another process, hidden" : "back from another process, destroyed");

    hwndMain = Create(0, 40, 40, TRUE);
    hwndOther = StartChild("Other", &piOther);
    if (!bBeforeOther)
        hwndNext = StartChild("Next", &piNext);
    if (!hwndOther || (!bBeforeOther && !hwndNext))
    {
        skip("%s: no window of the other process\n", Name);
        goto Done;
    }
    SetForegroundWindow(hwndMain);
    if (WaitForeground(hwndMain, 1000) != hwndMain || !SetForegroundWindow(hwndOther) || WaitForeground(hwndOther, 1000) != hwndOther)
    {
        skip("%s: the other process does not get the foreground\n", Name);
        goto Done;
    }
    if (bBeforeOther)
    {
        Order(hwndOther, HWND_BOTTOM);
        Order(hwndMain, HWND_TOP);
        hwndGone = Create(ExStyle, 60, 60, FALSE);
        /* The process that has the foreground gives it */
        SendMessageTimeoutW(hwndOther, CHILD_FOREGROUND, (WPARAM)hwndGone, 0, SMTO_NORMAL, 2000, &Result);
        hwndExpected = hwndOther;
    }
    else
    {
        Order(hwndNext, HWND_TOP);
        Order(hwndOther, HWND_TOP);
        Order(hwndMain, HWND_BOTTOM);
        hwndGone = hwndOther;
        hwndExpected = hwndMain;
    }
    if (WaitForeground(hwndGone, 1000) != hwndGone)
    {
        skip("%s: Gone is not in the foreground\n", Name);
        goto Done;
    }
    Pump(50);
    if (bBeforeOther)
        Remove(hwndGone, How);
    else
        SendMessageTimeoutW(hwndOther, CHILD_REMOVE, How, 0, SMTO_NORMAL, 2000, &Result);
    WaitForeground(hwndExpected, 1000);
    Pump(100);
    hwndNow = GetForegroundWindow();
    ok(hwndNow == hwndExpected, "%s: the foreground is %s, expected %s\n", Name,
       !hwndNow ? "none" : hwndNow == hwndMain ? "Main" : hwndNow == hwndOther ? "Other" : hwndNow == hwndNext ? "Next" : "another window",
       bBeforeOther ? "Other" : "Main");
Done:
    if (bBeforeOther && hwndGone)
        DestroyWindow(hwndGone);
    EndChild(hwndOther, &piOther);
    EndChild(hwndNext, &piNext);
    DestroyWindow(hwndMain);
    Pump(20);
}

/*
 * Gone is hidden and closes itself when it is no longer active. In the thread of Main, the next window of the z-order comes: Other, or Top
 * when Gone is topmost. In another thread Main comes.
 */
static void TestClosingInMessage(void)
{
    WORKER Gone;
    HWND hwndTop, hwndMain, hwndOther, hwndGone, hwndExpected, hwndNow;
    UINT i;

    for (i = 0; i < 3; i++)
    {
        GONE_CASE Case = { "closing itself", i == 1 ? WS_EX_TOPMOST | WS_EX_TOOLWINDOW : 0 };

        Start(&Gone);
        hwndTop = Create(WS_EX_TOPMOST, 260, 40, FALSE);
        hwndMain = Create(0, 40, 40, TRUE);
        hwndOther = Create(0, 40, 160, FALSE);
        SetWindowPos(hwndMain, hwndOther, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        WaitForeground(hwndMain, 1000);
        if (i == 2)
        {
            Run(&Gone, &Case);
            hwndGone = Gone.hwnd;
        }
        else
            hwndGone = Create(Case.ExStyle, 60, 60, TRUE);
        if (WaitForeground(hwndGone, 1000) != hwndGone)
        {
            skip("closing itself %u: Gone is not in the foreground\n", i);
        }
        else
        {
            SetWindowLongPtrW(hwndGone, GWLP_WNDPROC, (LONG_PTR)ClosesProc);
            s_wCloses = WA_INACTIVE;
            s_hwndCloses = hwndGone;
            hwndExpected = i == 0 ? hwndOther : i == 1 ? hwndTop : hwndMain;
            if (i == 2)
            {
                Gone.How = HIDE;
                Run(&Gone, NULL);
            }
            else
                Remove(hwndGone, HIDE);
            WaitForeground(hwndExpected, 1000);
            Pump(100);
            ok(!IsWindow(hwndGone), "closing itself %u: the window did not close\n", i);
            hwndNow = GetForegroundWindow();
            ok(hwndNow == hwndExpected, "closing itself %u: the foreground is %s\n", i,
               hwndNow == hwndOther ? "Other" : hwndNow == hwndMain ? "Main" : hwndNow == hwndTop ? "Top" : hwndNow ? "another window" : "none");
        }
        s_hwndCloses = NULL;
        Stop(&Gone);
        if (IsWindow(hwndGone))
            DestroyWindow(hwndGone);
        DestroyWindow(hwndOther);
        DestroyWindow(hwndMain);
        DestroyWindow(hwndTop);
        Pump(20);
    }
}

/* Windows that are destroyed in the messages of the change. What counts is that it goes well */
static void TestClosing(void)
{
    HWND hwndOther, hwndMain, hwndGone, hwndCloses, hwndExpected, hwndNow;
    UINT i;

    if (!IsWindowVisible(FindWindowW(L"Shell_TrayWnd", NULL)))
    {
        skip("no taskbar\n");
        return;
    }
    /* 0: Gone closes itself when it is hidden; 1, 2: Main closes itself when Gone is hidden, destroyed */
    for (i = 0; i < 3; i++)
    {
        hwndOther = Create(0, 40, 160, TRUE);
        hwndMain = Create(0, 40, 40, TRUE);
        hwndGone = Create(0, 60, 60, TRUE);
        hwndCloses = i == 0 ? hwndGone : hwndMain;
        hwndExpected = i == 0 ? hwndMain : hwndOther;
        if (WaitForeground(hwndGone, 1000) != hwndGone)
        {
            skip("closing %u: Gone is not in the foreground\n", i);
        }
        else
        {
            SetWindowLongPtrW(hwndCloses, GWLP_WNDPROC, (LONG_PTR)ClosesProc);
            s_wCloses = i == 0 ? WA_INACTIVE : WA_ACTIVE;
            s_hwndCloses = hwndCloses;
            Remove(hwndGone, i == 2 ? DESTROY : HIDE);
            Pump(100);
            ok(!IsWindow(hwndCloses), "closing %u: the window did not close\n", i);
            hwndNow = WaitForeground(hwndExpected, 1000);
            /* Which window comes next is not known for others */
            if (is_reactos())
                ok(hwndNow == hwndExpected, "closing %u: the foreground is %s\n", i,
                   hwndNow == hwndOther ? "Other" : hwndNow == hwndMain ? "Main" : hwndNow ? "another window" : "none");
        }
        s_hwndCloses = NULL;
        if (IsWindow(hwndGone))
            DestroyWindow(hwndGone);
        if (IsWindow(hwndMain))
            DestroyWindow(hwndMain);
        DestroyWindow(hwndOther);
        Pump(20);
    }
}

START_TEST(NextForeground)
{
    WNDCLASSW wc;
    unsigned i;
    char **argv;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"NextForeground";
    RegisterClassW(&wc);

    if (winetest_get_mainargs(&argv) >= 4 && !strcmp(argv[2], "child"))
    {
        Child(argv[3]);
        return;
    }

    for (i = 0; i < _countof(Cases); i++)
        TestCase(&Cases[i]);
    TestOtherProcess(TRUE, 0, DESTROY);
    TestOtherProcess(TRUE, WS_EX_TOPMOST | WS_EX_TOOLWINDOW, DESTROY);
    TestOtherProcess(FALSE, 0, DESTROY);
    TestOtherProcess(FALSE, 0, HIDE);
    TestClosingInMessage();
    TestClosing();

    UnregisterClassW(L"NextForeground", GetModuleHandleW(NULL));
}
