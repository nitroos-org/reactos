/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     An out-of-context WinEvent hook that is unhooked after an event for it was queued to its
 *              thread and before the thread takes the event: unhooked by its own thread, by another thread,
 *              and with the thread ending without taking the events. The calls come back and the numbers
 *              of USER and GDI objects of the process stay the same over 200 rounds; the child process of
 *              the row ends within 60 s.
 */

#include "precomp.h"

#define CSE_CLASS L"CbStateEvtClass"
#define CSE_ROUNDS 200

static HINSTANCE ghInst;
static int gBad;
static volatile LONG gCalls;
static HWND ghwnd;

static void Check(BOOL Ok, const char *Text, int Round)
{
    if (!Ok)
        gBad++;
    ok(Ok, "round %d: %s\n", Round, Text);
}

static void CALLBACK EventProc(HWINEVENTHOOK h, DWORD Event, HWND hwnd, LONG idObject, LONG idChild, DWORD tid,
                               DWORD ms)
{
    InterlockedIncrement(&gCalls);
}

static void Pump(void)
{
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

/* The number of USER objects once it stays the same over three looks (a hook that is let go of by its thread
   as it ends is gone by then) */
static DWORD StableUserObjects(void)
{
    DWORD Last = 0xFFFFFFFF, n = 0;
    int i, Same = 0;

    for (i = 0; i < 40; i++)
    {
        Pump();
        Sleep(25);
        n = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        if (n == Last)
        {
            if (++Same >= 3)
                break;
        }
        else
            Same = 0;
        Last = n;
    }
    return n;
}

/* A hook thread: sets the hook, reports, waits for the main thread, then (by Mode) unhooks itself and/or
   takes the events, and ends */
static HANDLE ghReady, ghGo, ghUnhooked;
static HWINEVENTHOOK ghHook;
static int gMode;

static DWORD WINAPI HookThread(LPVOID Param)
{
    MSG msg;

    PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
    ghHook = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE, NULL, EventProc,
                             GetCurrentProcessId(), 0, WINEVENT_OUTOFCONTEXT);
    SetEvent(ghReady);
    WaitForSingleObject(ghGo, 10000);
    if (gMode == 1)
        UnhookWinEvent(ghHook);
    else if (gMode == 2)
        WaitForSingleObject(ghUnhooked, 10000);
    if (gMode == 2)
        Pump();
    /* mode 1: the thread ends with the events not taken */
    return 0;
}

static void Row(int Round)
{
    int i;

    gMode = Round % 3;
    gCalls = 0;
    if (gMode == 0)
    {
        /* own thread: events queued, hook gone, then the events are taken */
        HWINEVENTHOOK hHook = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE, NULL, EventProc,
                                              GetCurrentProcessId(), GetCurrentThreadId(), WINEVENT_OUTOFCONTEXT);
        Check(hHook != NULL, "the hook was not set", Round);
        for (i = 0; i < 3; i++)
            NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, ghwnd, OBJID_WINDOW, CHILDID_SELF);
        if (hHook)
            UnhookWinEvent(hHook);
        Pump();
    }
    else
    {
        HANDLE hThread;

        ResetEvent(ghReady);
        ResetEvent(ghGo);
        ResetEvent(ghUnhooked);
        hThread = CreateThread(NULL, 0, HookThread, NULL, 0, NULL);
        WaitForSingleObject(ghReady, 10000);
        for (i = 0; i < 3; i++)
            NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, ghwnd, OBJID_WINDOW, CHILDID_SELF);
        if (gMode == 2)
            UnhookWinEvent(ghHook);
        SetEvent(ghGo);
        SetEvent(ghUnhooked);
        WaitForSingleObject(hThread, 10000);
        CloseHandle(hThread);
    }
}

static void Child(void)
{
    WNDCLASSW wc = { 0 };
    DWORD User0, Gdi0, User1, Gdi1;
    int i;

    ghInst = GetModuleHandleW(NULL);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = ghInst;
    wc.lpszClassName = CSE_CLASS;
    RegisterClassW(&wc);
    ghwnd = CreateWindowExW(0, CSE_CLASS, L"cse", 0, 0, 0, 10, 10, NULL, NULL, ghInst, NULL);
    ghReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    ghGo = CreateEventW(NULL, TRUE, FALSE, NULL);
    ghUnhooked = CreateEventW(NULL, TRUE, FALSE, NULL);

    for (i = 0; i < 3; i++)
    {
        Row(i);
        trace("round %d (mode %d): USER objects %lu\n", i, i % 3, StableUserObjects());
    }
    Pump();
    User0 = StableUserObjects();
    Gdi0 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (i = 0; i < CSE_ROUNDS; i++)
    {
        Row(i);
        if (i < 9)
            trace("round %d (mode %d): USER objects %lu\n", i, i % 3, StableUserObjects());
    }
    Pump();
    User1 = StableUserObjects();
    Gdi1 = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    Check(User1 == User0, "the number of USER objects changed", i);
    Check(Gdi1 == Gdi0, "the number of GDI objects changed", i);
    trace("USER objects %lu -> %lu, GDI objects %lu -> %lu\n", User0, User1, Gdi0, Gdi1);
    DestroyWindow(ghwnd);
}

START_TEST(CallbackStateWinEventUnhook)
{
    char **argv;
    char CmdLine[MAX_PATH * 2];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD ExitCode = 1;
    int argc = winetest_get_mainargs(&argv);

    if (argc >= 3 && !lstrcmpA(argv[2], "child"))
    {
        Child();
        ExitProcess(gBad ? 1 : 0);
    }

    sprintf(CmdLine, "\"%s\" CallbackStateWinEventUnhook child", argv[0]);
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessA failed %lu\n", GetLastError());
        return;
    }
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0)
    {
        ok(0, "the child did not end\n");
        TerminateProcess(pi.hProcess, 99);
    }
    GetExitCodeProcess(pi.hProcess, &ExitCode);
    ok(ExitCode == 0, "the child ended with %lu\n", ExitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
}
