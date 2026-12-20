/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shell hook windows of several desktops: an entry goes with its window whichever thread
 *              registers or destroys it, and the list is only changed under the lock that guards it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The lists are checked by a Debug build of win32k (GDI_DBG_ESCAPE_SHELL_HOOK_CHECK in
 * win32ss/user/ntuser/win32.h): it returns the number of problems found in them since boot. On other
 * builds the test is skipped.
 */

#include "precomp.h"
#include <dbgescape.h>

#define ESCAPE_REGION_COUNT     0x7FFE5243
#define ESCAPE_SHELL_HOOK_CHECK 0x7FFE5348
#define RACE_ROUNDS 3000

static HDESK g_hdeskOther;
static HANDLE g_hReady, g_hGo;
static HWND g_hwndOther;
static volatile LONG g_bStop;

static
INT
ShellHookProblems(void)
{
    return ExtEscape(NULL, ESCAPE_SHELL_HOOK_CHECK, 0, NULL, 0, NULL);
}

static
HWND
CreateTestWindow(BOOL bVisible)
{
    return CreateWindowExA(0, "static", "ShellHookDesktops",
                           WS_OVERLAPPEDWINDOW | (bVisible ? WS_VISIBLE : 0),
                           20, 20, 120, 80, NULL, NULL, GetModuleHandleA(NULL), NULL);
}

/* Makes the shell hook list of the caller's desktop be built: a new visible top-level window is announced */
static
void
AnnounceWindow(void)
{
    HWND hWnd = CreateTestWindow(TRUE);
    MSG Msg;

    while (PeekMessageA(&Msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageA(&Msg);
    if (hWnd)
        DestroyWindow(hWnd);
}

/* A window on the other desktop; RegisterSelf: its own thread registers it. It is destroyed when g_hGo is set */
static
DWORD
WINAPI
OtherDesktopThread(LPVOID Param)
{
    BOOL RegisterSelf = (BOOL)(ULONG_PTR)Param;
    MSG Msg;

    if (!SetThreadDesktop(g_hdeskOther))
    {
        SetEvent(g_hReady);
        return 1;
    }
    g_hwndOther = CreateTestWindow(FALSE);
    if (g_hwndOther && RegisterSelf)
        ok(RegisterShellHookWindow(g_hwndOther), "RegisterShellHookWindow on its own desktop failed\n");
    SetEvent(g_hReady);
    while (MsgWaitForMultipleObjects(1, &g_hGo, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0)
    {
        while (PeekMessageA(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageA(&Msg);
    }
    if (Param == (LPVOID)2)
        return 0; /* ends with its window: the thread's cleanup destroys it */
    if (g_hwndOther)
        DestroyWindow(g_hwndOther);
    AnnounceWindow();
    return 0;
}

static
HANDLE
StartOtherDesktopThread(ULONG_PTR Mode)
{
    HANDLE hThread;

    ResetEvent(g_hReady);
    ResetEvent(g_hGo);
    g_hwndOther = NULL;
    hThread = CreateThread(NULL, 0, OtherDesktopThread, (LPVOID)Mode, 0, NULL);
    ok(hThread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (hThread)
        WaitForSingleObject(g_hReady, 10000);
    ok(g_hwndOther != NULL, "no window on the other desktop\n");
    return hThread;
}

static
void
EndOtherDesktopThread(HANDLE hThread)
{
    if (!hThread)
        return;
    SetEvent(g_hGo);
    ok(WaitForSingleObject(hThread, 20000) == WAIT_OBJECT_0, "the thread of the other desktop did not end\n");
    CloseHandle(hThread);
}

/* Registers and deregisters its own window while the main thread makes the list be built */
static
DWORD
WINAPI
RegisterLoopThread(LPVOID Param)
{
    HWND hWnd = CreateTestWindow(FALSE);
    ULONG i;

    UNREFERENCED_PARAMETER(Param);
    SetEvent(g_hReady);
    for (i = 0; hWnd && i < RACE_ROUNDS && !g_bStop; i++)
    {
        RegisterShellHookWindow(hWnd);
        DeregisterShellHookWindow(hWnd);
    }
    if (hWnd)
        DestroyWindow(hWnd);
    return 0;
}

START_TEST(ShellHookDesktops)
{
    HDESK hdeskInput, hdeskThread = GetThreadDesktop(GetCurrentThreadId());
    HANDLE hThread;
    INT First, Before, After;
    ULONG i;

    if (!EnableDebugEscapePrivilege())
    {
        skip("SeDebugPrivilege is not held\n");
        return;
    }

    if (ExtEscape(NULL, ESCAPE_REGION_COUNT, 0, NULL, 0, NULL) <= 0)
    {
        skip("No shell hook list check (not a Debug build of win32k)\n");
        return;
    }
    First = ShellHookProblems();
    trace("problems in the shell hook lists since boot: %d\n", First);

    g_hReady = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_hGo = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_hdeskOther = CreateDesktopA("ShellHookDesktops", NULL, NULL, 0, GENERIC_ALL, NULL);
    ok(g_hdeskOther != NULL, "CreateDesktop failed with %lu\n", GetLastError());
    if (!g_hdeskOther || !g_hReady || !g_hGo)
        return;

    /* 1. Registered by its own thread and once more by a thread of another desktop, destroyed by its own thread */
    Before = ShellHookProblems();
    hThread = StartOtherDesktopThread(1);
    if (g_hwndOther)
        ok(RegisterShellHookWindow(g_hwndOther), "RegisterShellHookWindow of another desktop's window failed\n");
    AnnounceWindow();
    EndOtherDesktopThread(hThread);
    AnnounceWindow();
    After = ShellHookProblems();
    ok(After == Before, "registered from another desktop: %d problems in the shell hook lists\n", After - Before);

    /* 2. Registered only by a thread of another desktop, deregistered by that thread, destroyed by its own thread */
    Before = ShellHookProblems();
    hThread = StartOtherDesktopThread(0);
    if (g_hwndOther)
    {
        ok(RegisterShellHookWindow(g_hwndOther), "RegisterShellHookWindow of another desktop's window failed\n");
        AnnounceWindow();
        ok(DeregisterShellHookWindow(g_hwndOther), "DeregisterShellHookWindow of another desktop's window failed\n");
        ok(RegisterShellHookWindow(g_hwndOther), "RegisterShellHookWindow of another desktop's window failed\n");
    }
    EndOtherDesktopThread(hThread);
    AnnounceWindow();
    After = ShellHookProblems();
    ok(After == Before, "destroyed while registered from another desktop: %d problems in the shell hook lists\n", After - Before);

    /* 3. Registered by its own thread, which ends with it while the input desktop is switched to its desktop and back */
    Before = ShellHookProblems();
    hdeskInput = OpenInputDesktop(0, FALSE, DESKTOP_SWITCHDESKTOP);
    hThread = StartOtherDesktopThread(2);
    if (hdeskInput && SwitchDesktop(g_hdeskOther))
    {
        SetEvent(g_hGo);
        Sleep(50);
        SwitchDesktop(hdeskInput);
    }
    else
    {
        skip("SwitchDesktop failed with %lu\n", GetLastError());
    }
    EndOtherDesktopThread(hThread);
    if (hdeskInput)
        CloseDesktop(hdeskInput);
    AnnounceWindow();
    After = ShellHookProblems();
    ok(After == Before, "ended at a desktop switch: %d problems in the shell hook lists\n", After - Before);

    /* 4. Another thread registers and deregisters while this one makes the list be built */
    Before = ShellHookProblems();
    ResetEvent(g_hReady);
    g_bStop = FALSE;
    hThread = CreateThread(NULL, 0, RegisterLoopThread, NULL, 0, NULL);
    ok(hThread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (hThread)
    {
        WaitForSingleObject(g_hReady, 10000);
        for (i = 0; i < 400 && WaitForSingleObject(hThread, 0) == WAIT_TIMEOUT; i++)
            AnnounceWindow();
        g_bStop = TRUE;
        ok(WaitForSingleObject(hThread, 60000) == WAIT_OBJECT_0, "the register thread did not end\n");
        CloseHandle(hThread);
    }
    After = ShellHookProblems();
    ok(After == Before, "registered while the list was built: %d problems in the shell hook lists\n", After - Before);

    /* The other desktop goes: no entry may be left in its list */
    Before = ShellHookProblems();
    SetThreadDesktop(hdeskThread);
    CloseDesktop(g_hdeskOther);
    Sleep(200);
    After = ShellHookProblems();
    ok(After == Before, "desktop deleted: %d problems in the shell hook lists\n", After - Before);

    CloseHandle(g_hReady);
    CloseHandle(g_hGo);
    trace("problems in the shell hook lists: %d -> %d\n", First, After);
}
