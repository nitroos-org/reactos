/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WinEvent hooks of a program that is not of the system's width (a 32-bit program on 64-bit):
 *              out-of-context and in-context hooks, unhooking, a hook whose owner has ended
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define CHILD_VARIABLE L"WINEVENTWOW64_CHILD"

typedef LONG (WINAPI *FN_WevGetCount)(VOID);

static volatile LONG g_Calls;
static struct
{
    HWINEVENTHOOK Hook;
    DWORD Event;
    HWND Hwnd;
    LONG IdObject, IdChild;
    DWORD Thread, Time, CallThread;
} g_Last;

static VOID CALLBACK
EventProc(HWINEVENTHOOK hHook, DWORD Event, HWND hWnd, LONG idObject, LONG idChild, DWORD Thread, DWORD Time)
{
    g_Last.Hook = hHook;
    g_Last.Event = Event;
    g_Last.Hwnd = hWnd;
    g_Last.IdObject = idObject;
    g_Last.IdChild = idChild;
    g_Last.Thread = Thread;
    g_Last.Time = Time;
    g_Last.CallThread = GetCurrentThreadId();
    InterlockedIncrement(&g_Calls);
}

/* Events of out-of-context hooks are delivered while the hook's thread looks at its message queue */
static VOID
Pump(DWORD Ms)
{
    DWORD Start = GetTickCount();
    MSG Msg;

    do
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
    } while (GetTickCount() - Start < Ms);
}

static HWND
MakeWindow(VOID)
{
    return CreateWindowExW(0, L"STATIC", L"WinEventWow64", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
}

static VOID
TestOutOfContext(VOID)
{
    HWND hWnd = MakeWindow();
    HWINEVENTHOOK hHook;
    BOOL Ret;
    LONG Before;

    ok(hWnd != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (!hWnd)
        return;

    g_Calls = 0;
    hHook = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE, NULL, EventProc,
                            GetCurrentProcessId(), GetCurrentThreadId(), WINEVENT_OUTOFCONTEXT);
    ok(hHook != NULL, "SetWinEventHook failed: %lu\n", GetLastError());
    if (!hHook)
    {
        DestroyWindow(hWnd);
        return;
    }

    NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, hWnd, OBJID_WINDOW, CHILDID_SELF);
    Pump(300);
    ok(g_Calls == 1, "The procedure ran %ld times\n", g_Calls);
    ok(g_Last.Hook == hHook, "Hook %p, expected %p\n", g_Last.Hook, hHook);
    ok(g_Last.Event == EVENT_OBJECT_NAMECHANGE, "Event 0x%lx\n", g_Last.Event);
    ok(g_Last.Hwnd == hWnd, "Window %p, expected %p\n", g_Last.Hwnd, hWnd);
    ok(g_Last.IdObject == OBJID_WINDOW, "idObject %ld\n", g_Last.IdObject);
    ok(g_Last.IdChild == CHILDID_SELF, "idChild %ld\n", g_Last.IdChild);
    ok(g_Last.Thread == GetCurrentThreadId(), "Event thread %lu, expected %lu\n", g_Last.Thread, GetCurrentThreadId());
    ok(g_Last.CallThread == GetCurrentThreadId(), "Called in thread %lu\n", g_Last.CallThread);
    ok(g_Last.Time != 0, "No event time\n");

    /* another event: outside of the range */
    Before = g_Calls;
    NotifyWinEvent(EVENT_OBJECT_SHOW, hWnd, OBJID_WINDOW, CHILDID_SELF);
    Pump(100);
    ok(g_Calls == Before, "An event outside the range reached the procedure\n");

    Ret = UnhookWinEvent(hHook);
    ok(Ret, "UnhookWinEvent failed: %lu\n", GetLastError());
    Before = g_Calls;
    NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, hWnd, OBJID_WINDOW, CHILDID_SELF);
    Pump(200);
    ok(g_Calls == Before, "The procedure ran after the hook was removed\n");
    Ret = UnhookWinEvent(hHook);
    ok(!Ret, "A hook removed twice\n");

    /* the window's own thread is skipped on request */
    g_Calls = 0;
    hHook = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE, NULL, EventProc,
                            0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    ok(hHook != NULL, "SetWinEventHook failed: %lu\n", GetLastError());
    NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, hWnd, OBJID_WINDOW, CHILDID_SELF);
    Pump(200);
    ok(g_Calls == 0, "An event of the own process reached a hook that skips it\n");
    if (hHook)
        UnhookWinEvent(hHook);

    /* the arguments the system checks */
    SetLastError(0xdeadbeef);
    hHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_CREATE, NULL, EventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
    ok(hHook == NULL, "A reversed range was accepted\n");
    SetLastError(0xdeadbeef);
    hHook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_SHOW, NULL, NULL, 0, 0, WINEVENT_OUTOFCONTEXT);
    ok(hHook == NULL, "A hook without a procedure was accepted\n");
    SetLastError(0xdeadbeef);
    hHook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_SHOW, NULL, EventProc, 0, 0, WINEVENT_INCONTEXT);
    ok(hHook == NULL, "An in-context hook without a module was accepted\n");
    if (hHook)
        UnhookWinEvent(hHook);

    DestroyWindow(hWnd);
}

static VOID
TestInContext(VOID)
{
    HMODULE hDll = LoadLibraryW(L"user32_wevhook1.dll");
    WINEVENTPROC pProc;
    FN_WevGetCount pGetCount;
    HWINEVENTHOOK hHook;
    HWND hWnd;
    LONG Count;

    if (!hDll)
    {
        skip("The hook DLL is missing\n");
        return;
    }
    pProc = (WINEVENTPROC)GetProcAddress(hDll, "WevHookProc");
    pGetCount = (FN_WevGetCount)GetProcAddress(hDll, "WevGetCount");
    ok(pProc && pGetCount, "Exports missing\n");
    hWnd = MakeWindow();
    ok(hWnd != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (pProc && pGetCount && hWnd)
    {
        Count = pGetCount();
        hHook = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE, hDll, pProc,
                                GetCurrentProcessId(), 0, WINEVENT_INCONTEXT);
        ok(hHook != NULL, "SetWinEventHook failed: %lu\n", GetLastError());
        if (hHook)
        {
            NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, hWnd, OBJID_WINDOW, CHILDID_SELF);
            ok(pGetCount() == Count + 1, "The hook procedure ran %ld times\n", pGetCount() - Count);
            ok(UnhookWinEvent(hHook), "UnhookWinEvent failed: %lu\n", GetLastError());
            NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, hWnd, OBJID_WINDOW, CHILDID_SELF);
            ok(pGetCount() == Count + 1, "The hook procedure ran after the hook was removed\n");
        }
    }
    if (hWnd)
        DestroyWindow(hWnd);
    FreeLibrary(hDll);
}

/* The child sets a hook of every process, raises one event and ends without removing the hook */
static VOID
RunChild(VOID)
{
    HWND hWnd = MakeWindow();
    HWINEVENTHOOK hHook;

    hHook = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE, NULL, EventProc,
                            0, 0, WINEVENT_OUTOFCONTEXT);
    ok(hHook != NULL, "child: SetWinEventHook failed: %lu\n", GetLastError());
    if (hWnd)
        NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, hWnd, OBJID_WINDOW, CHILDID_SELF);
    Pump(100);
}

static VOID
TestOwnerEnds(VOID)
{
    WCHAR Path[MAX_PATH + 64];
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    HWINEVENTHOOK hHook;
    HWND hWnd = MakeWindow();
    DWORD Wait;
    LONG Before;

    ok(hWnd != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (!hWnd)
        return;
    g_Calls = 0;
    hHook = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE, NULL, EventProc,
                            0, 0, WINEVENT_OUTOFCONTEXT);
    ok(hHook != NULL, "SetWinEventHook failed: %lu\n", GetLastError());

    Path[0] = L'"';
    GetModuleFileNameW(NULL, Path + 1, MAX_PATH);
    wcscat(Path, L"\" WinEventWow64");
    SetEnvironmentVariableW(CHILD_VARIABLE, L"1");
    if (CreateProcessW(NULL, Path, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        /* the owner of the hook is this process: the event of the child is delivered here */
        do
            Pump(50);
        while ((Wait = WaitForSingleObject(Pi.hProcess, 0)) == WAIT_TIMEOUT);
        ok(Wait == WAIT_OBJECT_0, "The child did not end\n");
        Pump(200);
        ok(g_Calls >= 1, "The event of the child did not reach the global hook\n");
        CloseHandle(Pi.hThread);
        CloseHandle(Pi.hProcess);
    }
    else
        skip("Cannot start the child: %lu\n", GetLastError());
    SetEnvironmentVariableW(CHILD_VARIABLE, NULL);

    /* the hook of the ended child is gone: nothing hangs or crashes, this hook still works */
    Before = g_Calls;
    NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, hWnd, OBJID_WINDOW, CHILDID_SELF);
    Pump(300);
    ok(g_Calls == Before + 1, "After the child ended the procedure ran %ld times\n", g_Calls - Before);
    if (hHook)
        UnhookWinEvent(hHook);
    DestroyWindow(hWnd);
}

START_TEST(WinEventWow64)
{
    if (GetEnvironmentVariableW(CHILD_VARIABLE, NULL, 0))
    {
        RunChild();
        return;
    }
    TestOutOfContext();
    TestInContext();
    TestOwnerEnds();
}
