/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shell hook window notifications for windows that go away with their process, document windows
 *              that are closed, and windows that are shown late: a window the shell was told about is not left
 *              behind when it is gone
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <strsafe.h>

#ifndef HSHELL_WINDOWCREATED
#define HSHELL_WINDOWCREATED   1
#define HSHELL_WINDOWDESTROYED 2
#endif

#define MAX_EVENTS  512
#define MAX_WINDOWS 8
#define SHM_NAME    L"TaskButtonNotifyShm"
#define READY_NAME  L"TaskButtonNotifyReady"
#define GO_NAME     L"TaskButtonNotifyGo"

typedef struct _SHARED
{
    LONG Count;
    ULONG Windows[MAX_WINDOWS]; /* 32-bit window handle values (the same in both bitnesses) */
} SHARED, *PSHARED;

static UINT g_uShellMsg;
static HWND g_hwndHook;
static struct { DWORD Tick; WPARAM Kind; HWND hWnd; } g_Events[MAX_EVENTS];
static LONG g_nEvents;

static
LRESULT
CALLBACK
HookProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == g_uShellMsg && g_uShellMsg != 0)
    {
        if ((wParam == HSHELL_WINDOWCREATED || wParam == HSHELL_WINDOWDESTROYED || wParam == HSHELL_REDRAW) &&
            g_nEvents < MAX_EVENTS)
        {
            g_Events[g_nEvents].Tick = GetTickCount();
            g_Events[g_nEvents].Kind = wParam;
            g_Events[g_nEvents].hWnd = (HWND)lParam;
            g_nEvents++;
        }
        return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static
LRESULT
CALLBACK
PlainProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static
void
RegisterClasses(void)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = HookProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"TaskButtonNotifyHook";
    RegisterClassW(&wc);
    wc.lpfnWndProc = PlainProc;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"TaskButtonNotifyWindow";
    RegisterClassW(&wc);
}

/* Reads the queue for Ms milliseconds, or until Handle (if any) is signalled; returns TRUE if it was */
static
BOOL
Pump(DWORD Ms, HANDLE Handle)
{
    DWORD Start = GetTickCount(), Now, Result;
    MSG Msg;

    for (;;)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        Now = GetTickCount();
        if (Now - Start >= Ms)
            return FALSE;
        Result = MsgWaitForMultipleObjects(Handle ? 1 : 0, &Handle, FALSE, Ms - (Now - Start), QS_ALLINPUT);
        if (Handle && Result == WAIT_OBJECT_0)
        {
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&Msg);
                DispatchMessageW(&Msg);
            }
            return TRUE;
        }
        if (Result == WAIT_TIMEOUT)
            return FALSE;
    }
}

static
HWND
MakeWindow(DWORD ExStyle, DWORD Style, HWND hOwner, int i)
{
    return CreateWindowExW(ExStyle, L"TaskButtonNotifyWindow", L"TaskButtonNotify", Style,
                           40 + 30 * i, 40 + 30 * i, 240, 160, hOwner, NULL, GetModuleHandleW(NULL), NULL);
}

/* Buttons of the shell's task bar (trace only: the row does not depend on a shell); -1 without one */
static
LONG
TaskbarButtons(void)
{
    HWND hTray, hBar;

    hTray = FindWindowW(L"Shell_TrayWnd", NULL);
    hBar = hTray ? FindWindowExW(hTray, NULL, L"ReBarWindow32", NULL) : NULL;
    hBar = hBar ? FindWindowExW(hBar, NULL, L"MSTaskSwWClass", NULL) : NULL;
    hBar = hBar ? FindWindowExW(hBar, NULL, L"ToolbarWindow32", NULL) : NULL;
    if (!hBar)
        return -1;
    return (LONG)SendMessageW(hBar, WM_USER + 24 /* TB_BUTTONCOUNT */, 0, 0);
}

static
void
TraceEvents(const char *Case, LONG First, DWORD Base)
{
    LONG i;

    for (i = First; i < g_nEvents; i++)
    {
        trace("%s: +%lu ms %s %p\n", Case, g_Events[i].Tick - Base,
              g_Events[i].Kind == HSHELL_WINDOWCREATED ? "created" :
              g_Events[i].Kind == HSHELL_WINDOWDESTROYED ? "destroyed" : "redraw", g_Events[i].hWnd);
    }
    trace("%s: task bar buttons now %ld\n", Case, TaskbarButtons());
}

/* The invariant that does not depend on what Windows sends in each case: a window the shell was told was created
   and that is gone now was followed by a destroyed notification. Returns the delay of the last one (ms after Base). */
static
void
CheckGone(const char *Case, const char *What, HWND hWnd, LONG First, DWORD Base)
{
    LONG i, LastCreated = -1, LastDestroyed = -1;

    for (i = First; i < g_nEvents; i++)
    {
        if (g_Events[i].hWnd != hWnd)
            continue;
        if (g_Events[i].Kind == HSHELL_WINDOWCREATED)
            LastCreated = i;
        else if (g_Events[i].Kind == HSHELL_WINDOWDESTROYED)
            LastDestroyed = i;
    }
    ok(!IsWindow(hWnd), "%s: %s %p still exists\n", Case, What, hWnd);
    if (LastCreated >= 0)
    {
        ok(LastDestroyed > LastCreated, "%s: %s %p is gone, the shell was told it was created and not that it was destroyed\n",
           Case, What, hWnd);
        if (LastDestroyed > LastCreated)
            trace("%s: %s %p destroyed notification at +%lu ms\n", Case, What, hWnd, g_Events[LastDestroyed].Tick - Base);
    }
    else
    {
        trace("%s: %s %p: no created notification\n", Case, What, hWnd);
    }
}

/* ---------------- the child process ---------------- */

static
void
Child(const char *Case)
{
    HANDLE hShm, hReady, hGo;
    PSHARED Shared;
    HWND hMain, hWnd[MAX_WINDOWS];
    LONG n = 0, i;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    RegisterClasses();
    hShm = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, SHM_NAME);
    hReady = OpenEventW(EVENT_MODIFY_STATE, FALSE, READY_NAME);
    hGo = OpenEventW(SYNCHRONIZE, FALSE, GO_NAME);
    if (!hShm || !hReady || !hGo)
        ExitProcess(3);
    Shared = MapViewOfFile(hShm, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SHARED));
    if (!Shared)
        ExitProcess(4);

    if (!strcmp(Case, "late"))
    {
        /* created hidden, shown only when told to (by ShowWindowAsync from the test, while this thread is busy) */
        hWnd[n++] = MakeWindow(0, WS_OVERLAPPEDWINDOW, NULL, 0);
    }
    else
    {
        /* a main window, a second unowned one, and an owned document window with its own button */
        hMain = hWnd[n++] = MakeWindow(0, WS_OVERLAPPEDWINDOW | WS_VISIBLE, NULL, 0);
        hWnd[n++] = MakeWindow(0, WS_OVERLAPPEDWINDOW | WS_VISIBLE, NULL, 1);
        hWnd[n++] = MakeWindow(WS_EX_APPWINDOW, WS_OVERLAPPEDWINDOW | WS_VISIBLE, hMain, 2);
    }
    for (i = 0; i < n; i++)
        Shared->Windows[i] = (ULONG)(ULONG_PTR)hWnd[i];
    Shared->Count = n;
    Pump(200, NULL);
    SetEvent(hReady);

    if (!strcmp(Case, "late"))
    {
        /* busy, without reading messages, for 1.5 s; then reads its queue until it is told to end */
        Sleep(1500);
        while (!Pump(100, hGo))
            ;
        ExitProcess(0);
    }

    /* the test lets the notifications of the creation arrive first */
    while (!Pump(100, hGo))
        ;

    if (!strcmp(Case, "crash"))
    {
        volatile int * volatile p = NULL;
        *p = 1;
    }
    else if (!strcmp(Case, "exit"))
    {
        ExitProcess(0);
    }
    else if (!strcmp(Case, "hang"))
    {
        /* stops reading messages: it is terminated from outside */
        Sleep(INFINITE);
    }
    ExitProcess(5);
}

/* ---------------- the test ---------------- */

static
void
ChildCase(const char *Case, BOOL Terminate)
{
    WCHAR Self[MAX_PATH], Cmd[MAX_PATH + 64];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE hShm, hReady, hGo;
    PSHARED Shared;
    HWND hWnd[MAX_WINDOWS];
    LONG n, i, First = g_nEvents;
    DWORD Base, Ended;

    hShm = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(SHARED), SHM_NAME);
    hReady = CreateEventW(NULL, TRUE, FALSE, READY_NAME);
    hGo = CreateEventW(NULL, TRUE, FALSE, GO_NAME);
    Shared = hShm ? MapViewOfFile(hShm, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SHARED)) : NULL;
    if (!Shared || !hReady || !hGo)
    {
        skip("%s: no shared memory or events\n", Case);
        goto done;
    }
    ZeroMemory(Shared, sizeof(*Shared));

    GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    StringCchPrintfW(Cmd, ARRAYSIZE(Cmd), L"\"%ls\" TaskButtonNotify tbchild %hs", Self, Case);
    if (!CreateProcessW(Self, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("%s: CreateProcess failed: %lu\n", Case, GetLastError());
        goto done;
    }

    Base = GetTickCount();
    if (!Pump(15000, hReady))
    {
        ok(0, "%s: the child did not create its windows\n", Case);
        TerminateProcess(pi.hProcess, 1);
        goto close;
    }
    n = min(Shared->Count, MAX_WINDOWS);
    for (i = 0; i < n; i++)
        hWnd[i] = (HWND)(ULONG_PTR)Shared->Windows[i];

    if (!strcmp(Case, "late"))
    {
        /* shown from here while its thread does not read messages */
        ShowWindowAsync(hWnd[0], SW_SHOWNORMAL);
        Pump(3000, NULL);
        TraceEvents(Case, First, Base);
        for (i = First; i < g_nEvents; i++)
        {
            if (g_Events[i].hWnd == hWnd[0] && g_Events[i].Kind == HSHELL_WINDOWCREATED)
                break;
        }
        trace("%s: window %p visible %d, created notification %s\n", Case, hWnd[0], IsWindowVisible(hWnd[0]),
              i < g_nEvents ? "seen" : "NOT seen");
        SetEvent(hGo);
        Pump(5000, pi.hProcess);
        Pump(500, NULL);
        CheckGone(Case, "window", hWnd[0], First, Base);
        goto close;
    }

    Pump(500, NULL);
    if (Terminate)
    {
        SetEvent(hGo);
        Pump(200, NULL);
        ok(TerminateProcess(pi.hProcess, 7), "%s: TerminateProcess failed: %lu\n", Case, GetLastError());
    }
    else
    {
        SetEvent(hGo);
    }
    if (!Pump(10000, pi.hProcess))
    {
        ok(0, "%s: the child did not end\n", Case);
        TerminateProcess(pi.hProcess, 1);
        Pump(5000, pi.hProcess);
    }
    Ended = GetTickCount();
    Pump(1000, NULL);
    trace("%s: child ended at +%lu ms\n", Case, Ended - Base);
    TraceEvents(Case, First, Base);
    for (i = 0; i < n; i++)
        CheckGone(Case, i == 0 ? "main window" : i == 1 ? "second window" : "owned document window", hWnd[i], First, Base);

close:
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
done:
    if (Shared)
        UnmapViewOfFile(Shared);
    if (hShm)
        CloseHandle(hShm);
    if (hReady)
        CloseHandle(hReady);
    if (hGo)
        CloseHandle(hGo);
}

/* Document windows of this process: closed, hidden, restyled or given another owner while the main window stays */
static
void
DocumentCases(void)
{
    HWND hMain, hDoc;
    LONG First;
    DWORD Base;

    hMain = MakeWindow(0, WS_OVERLAPPEDWINDOW | WS_VISIBLE, NULL, 0);
    Pump(300, NULL);

    /* an owned document window with its own button, destroyed */
    First = g_nEvents; Base = GetTickCount();
    hDoc = MakeWindow(WS_EX_APPWINDOW, WS_OVERLAPPEDWINDOW | WS_VISIBLE, hMain, 1);
    Pump(300, NULL);
    DestroyWindow(hDoc);
    Pump(300, NULL);
    TraceEvents("doc-destroy", First, Base);
    CheckGone("doc-destroy", "document window", hDoc, First, Base);

    /* the same, hidden first and destroyed later */
    First = g_nEvents; Base = GetTickCount();
    hDoc = MakeWindow(WS_EX_APPWINDOW, WS_OVERLAPPEDWINDOW | WS_VISIBLE, hMain, 1);
    Pump(300, NULL);
    ShowWindow(hDoc, SW_HIDE);
    Pump(300, NULL);
    DestroyWindow(hDoc);
    Pump(300, NULL);
    TraceEvents("doc-hide-destroy", First, Base);
    CheckGone("doc-hide-destroy", "document window", hDoc, First, Base);

    /* an owned document window with its own button that loses WS_VISIBLE without being hidden, then destroyed */
    First = g_nEvents; Base = GetTickCount();
    hDoc = MakeWindow(WS_EX_APPWINDOW, WS_OVERLAPPEDWINDOW | WS_VISIBLE, hMain, 1);
    Pump(300, NULL);
    SetWindowLongW(hDoc, GWL_STYLE, GetWindowLongW(hDoc, GWL_STYLE) & ~WS_VISIBLE);
    DestroyWindow(hDoc);
    Pump(300, NULL);
    TraceEvents("doc-unvisible-destroy", First, Base);
    CheckGone("doc-unvisible-destroy", "document window", hDoc, First, Base);

    /* a child window of the main window with WS_POPUP and WS_EX_APPWINDOW, destroyed while it is visible */
    First = g_nEvents; Base = GetTickCount();
    hDoc = MakeWindow(WS_EX_APPWINDOW, WS_CHILD | WS_POPUP | WS_CAPTION | WS_VISIBLE, hMain, 1);
    Pump(300, NULL);
    TraceEvents("child-popup-appwindow", First, Base);
    DestroyWindow(hDoc);
    Pump(300, NULL);
    TraceEvents("child-popup-appwindow-destroy", First, Base);
    CheckGone("child-popup-appwindow-destroy", "window", hDoc, First, Base);

    /* an unowned window that becomes a tool window, then is destroyed */
    First = g_nEvents; Base = GetTickCount();
    hDoc = MakeWindow(0, WS_OVERLAPPEDWINDOW | WS_VISIBLE, NULL, 1);
    Pump(300, NULL);
    SetWindowLongW(hDoc, GWL_EXSTYLE, GetWindowLongW(hDoc, GWL_EXSTYLE) | WS_EX_TOOLWINDOW);
    SetWindowPos(hDoc, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    Pump(300, NULL);
    TraceEvents("toolwindow-set", First, Base);
    DestroyWindow(hDoc);
    Pump(300, NULL);
    TraceEvents("toolwindow-destroy", First, Base);
    CheckGone("toolwindow-destroy", "window", hDoc, First, Base);

    /* an unowned window that is given an owner, then is destroyed */
    First = g_nEvents; Base = GetTickCount();
    hDoc = MakeWindow(0, WS_OVERLAPPEDWINDOW | WS_VISIBLE, NULL, 1);
    Pump(300, NULL);
    SetWindowLongPtrW(hDoc, GWLP_HWNDPARENT, (LONG_PTR)hMain);
    Pump(300, NULL);
    TraceEvents("owner-set", First, Base);
    DestroyWindow(hDoc);
    Pump(300, NULL);
    TraceEvents("owner-set-destroy", First, Base);
    CheckGone("owner-set-destroy", "window", hDoc, First, Base);

    /* the main window with an owned document window still open: both go with DestroyWindow of the main one */
    First = g_nEvents; Base = GetTickCount();
    hDoc = MakeWindow(WS_EX_APPWINDOW, WS_OVERLAPPEDWINDOW | WS_VISIBLE, hMain, 1);
    Pump(300, NULL);
    DestroyWindow(hMain);
    Pump(300, NULL);
    TraceEvents("main-destroy", First, Base);
    CheckGone("main-destroy", "document window", hDoc, First, Base);
    CheckGone("main-destroy", "main window", hMain, First, Base);
}

START_TEST(TaskButtonNotify)
{
    char **argv;
    DWORD Start = GetTickCount();

    if (winetest_get_mainargs(&argv) >= 4 && !strcmp(argv[2], "tbchild"))
    {
        Child(argv[3]);
        return;
    }

    RegisterClasses();
    g_uShellMsg = RegisterWindowMessageW(L"SHELLHOOK");
    g_hwndHook = CreateWindowExW(0, L"TaskButtonNotifyHook", L"TaskButtonNotify hook", WS_POPUP,
                                 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(g_hwndHook != NULL, "no hook window: %lu\n", GetLastError());
    if (!g_hwndHook)
        return;
    if (!RegisterShellHookWindow(g_hwndHook))
    {
        skip("RegisterShellHookWindow failed: %lu\n", GetLastError());
        DestroyWindow(g_hwndHook);
        return;
    }

    DocumentCases();
    ChildCase("exit", FALSE);
    ChildCase("crash", FALSE);
    ChildCase("hang", TRUE);
    ChildCase("late", FALSE);

    DeregisterShellHookWindow(g_hwndHook);
    DestroyWindow(g_hwndHook);
    trace("TaskButtonNotify took %lu ms\n", GetTickCount() - Start);
}
