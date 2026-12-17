/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Records what SetWindowPos on a window of another thread (or process) returns before: the order of the
 *              calls of the window procedure of the owner and the return of the caller
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The rows ASSERT only what does not depend on the order: the call succeeds, and the owner receives the size message
 * within a few seconds. The order itself is printed (trace) as "CELL" lines: they are what the measurement on Windows
 * has to confirm (no Windows result is claimed here). A sequence number is taken from one counter in shared memory:
 * The numbers depend on how the scheduler runs the two threads (on one CPU the woken owner can run before the caller
 * has recorded its return); the cells in which the owner blocks (not pumping, or inside its WM_WINDOWPOSCHANGED or
 * WM_SIZE handler) decide without that: "returned within 1.5 s: NO" means the call waits for that.
 *
 * The program is its own owner process: "SetWindowPosOtherThread child <id> <blocked>".
 */

#include "precomp.h"

typedef struct _SHARED
{
    volatile LONG seq;          /* the one counter of the events */
    volatile LONG armed;
    volatile LONG block_msg;    /* 1: the owner's WM_WINDOWPOSCHANGED handler waits for the release, 2: its WM_SIZE handler */
    volatile LONG t_changing;   /* the owner: WM_WINDOWPOSCHANGING */
    volatile LONG t_changed;    /* the owner: WM_WINDOWPOSCHANGED */
    volatile LONG t_size;       /* the owner: WM_SIZE */
    volatile LONG t_return;     /* the caller: SetWindowPos returned */
    volatile LONG sizes;        /* WM_SIZE messages seen while armed */
    volatile LONG hwnd_lo;
    volatile LONG hwnd_hi;
} SHARED;

static char **g_argv;
static int g_argc;
static const WCHAR g_class[] = L"SetWindowPosOtherThreadWnd";

static HWND shared_hwnd(SHARED *s)
{
    return (HWND)(ULONG_PTR)(((ULONG_PTR)(ULONG)s->hwnd_hi << 31 << 1) | (ULONG)s->hwnd_lo);
}

static void mark(SHARED *s, volatile LONG *where)
{
    if (s->armed && !*where)
        InterlockedCompareExchange(where, InterlockedIncrement(&s->seq), 0);
}

static SHARED *g_wnd_shared;
static HANDLE g_wnd_release;

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    SHARED *s = g_wnd_shared;

    if (s)
    {
        switch (msg)
        {
            case WM_WINDOWPOSCHANGING: mark(s, &s->t_changing); break;
            case WM_WINDOWPOSCHANGED:
                mark(s, &s->t_changed);
                if (s->armed && s->block_msg == 1)
                    WaitForSingleObject(g_wnd_release, 5000);
                break;
            case WM_SIZE:
                if (s->armed)
                    InterlockedIncrement(&s->sizes);
                mark(s, &s->t_size);
                if (s->armed && s->block_msg == 2)
                    WaitForSingleObject(g_wnd_release, 5000);
                break;
        }
    }
    if (msg == WM_CLOSE)
    {
        DestroyWindow(hwnd);
        return 0;
    }
    if (msg == WM_DESTROY)
        PostQuitMessage(0);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

/* The owner: creates the window, tells it is there, optionally waits (without pumping messages) for the release, then pumps */
static void owner_run(SHARED *s, HANDLE ready, HANDLE release, BOOL blocked)
{
    WNDCLASSW wc;
    HWND hwnd;
    MSG msg;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = g_class;
    RegisterClassW(&wc);
    g_wnd_shared = s;
    g_wnd_release = release;
    hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, g_class, L"owner", WS_POPUP | WS_VISIBLE, 50, 50, 100, 50,
                           NULL, NULL, wc.hInstance, NULL);
    s->hwnd_lo = (LONG)(ULONG_PTR)hwnd;
    s->hwnd_hi = (LONG)((ULONG_PTR)hwnd >> 31 >> 1);
    /* the creation messages are not the ones of the rows */
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
    SetEvent(ready);
    if (blocked)
        WaitForSingleObject(release, 15000);
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
        DispatchMessageW(&msg);
}

typedef struct _OWNER
{
    SHARED *shared;
    HANDLE ready, release;
    BOOL blocked;
} OWNER;

static DWORD WINAPI owner_thread(void *arg)
{
    OWNER *o = arg;

    owner_run(o->shared, o->ready, o->release, o->blocked);
    return 0;
}

typedef struct _CALL
{
    SHARED *shared;
    UINT flags;
    BOOL result;
    DWORD error;
} CALL;

static DWORD WINAPI call_thread(void *arg)
{
    CALL *c = arg;
    HWND hwnd = shared_hwnd(c->shared);

    SetLastError(0);
    c->result = SetWindowPos(hwnd, NULL, 0, 0, 200, 80, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | c->flags);
    c->error = GetLastError();
    InterlockedExchange(&c->shared->t_return, InterlockedIncrement(&c->shared->seq));
    return 0;
}

static void shared_names(const WCHAR *id, WCHAR *map, WCHAR *ready, WCHAR *release)
{
    wsprintfW(map, L"Local\\%ls_map", id);
    wsprintfW(ready, L"Local\\%ls_ready", id);
    wsprintfW(release, L"Local\\%ls_release", id);
}

/* One cell: mode 0 pumping owner, 1 owner that does not pump until the call had its chance; in a thread or in a process */
static void run_cell(BOOL process, BOOL blocked, UINT flags, LONG block_msg)
{
    static unsigned int counter;
    WCHAR id[64], mapname[96], readyname[96], releasename[96];
    HANDLE map, ready, release, owner = NULL, process_handle = NULL, caller = NULL;
    SHARED *s;
    CALL call;
    OWNER o;
    DWORD wait, t0;
    BOOL returned_in_time = FALSE;

    wsprintfW(id, L"SWPOT%lu_%lu_%u", GetCurrentProcessId(), GetTickCount(), ++counter);
    shared_names(id, mapname, readyname, releasename);
    map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(SHARED), mapname);
    ready = CreateEventW(NULL, TRUE, FALSE, readyname);
    release = CreateEventW(NULL, TRUE, FALSE, releasename);
    s = map ? MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SHARED)) : NULL;
    if (!s || !ready || !release)
    {
        skip("no shared memory or events (%lu)\n", GetLastError());
        goto done;
    }

    if (process)
    {
        WCHAR cmd[MAX_PATH + 160];
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi;

        GetModuleFileNameW(NULL, cmd, MAX_PATH);
        wsprintfW(cmd + lstrlenW(cmd), L" SetWindowPosOtherThread child %ls %d", id, blocked);
        if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        {
            skip("cannot start the owner process (%lu)\n", GetLastError());
            goto done;
        }
        CloseHandle(pi.hThread);
        process_handle = pi.hProcess;
    }
    else
    {
        o.shared = s;
        o.ready = ready;
        o.release = release;
        o.blocked = blocked;
        owner = CreateThread(NULL, 0, owner_thread, &o, 0, NULL);
    }
    wait = WaitForSingleObject(ready, 20000);
    ok(wait == WAIT_OBJECT_0, "the owner did not get ready: %lu\n", wait);
    if (wait != WAIT_OBJECT_0)
        goto done;

    /* the caller: SetWindowPos in a thread of its own, so that a call that does not return can be seen */
    call.shared = s;
    call.flags = flags;
    call.result = FALSE;
    call.error = 0;
    s->block_msg = block_msg;
    s->armed = 1;
    caller = CreateThread(NULL, 0, call_thread, &call, 0, NULL);
    wait = WaitForSingleObject(caller, (blocked || block_msg) ? 1500 : 10000);
    returned_in_time = (wait == WAIT_OBJECT_0);
    if (blocked || block_msg)
    {
        SetEvent(release);
        if (wait != WAIT_OBJECT_0)
            wait = WaitForSingleObject(caller, 10000);
    }
    ok(wait == WAIT_OBJECT_0, "SetWindowPos did not return\n");
    ok(call.result, "SetWindowPos failed: %lu\n", call.error);

    /* the owner gets the size message in the end */
    t0 = GetTickCount();
    while (!s->t_size && GetTickCount() - t0 < 5000)
        Sleep(10);
    ok(s->t_size != 0, "the owner did not receive WM_SIZE\n");
    ok(s->sizes == 1, "the owner received %ld WM_SIZE messages\n", s->sizes);

    trace("CELL %s owner=%s flags=%s: returned within %s: %s; sequence numbers (lower = earlier) changing=%ld return=%ld "
          "changed=%ld size=%ld\n",
          process ? "two-process" : "two-thread",
          blocked ? "not-pumping-until-1.5s" : block_msg == 1 ? "pumping,WM_WINDOWPOSCHANGED-handler-blocked" :
          block_msg == 2 ? "pumping,WM_SIZE-handler-blocked" : "pumping",
          flags ? "ASYNCWINDOWPOS" : "0", (blocked || block_msg) ? "1.5 s" : "10 s", returned_in_time ? "yes" : "NO",
          s->t_changing, s->t_return, s->t_changed, s->t_size);

    /* end the owner */
    PostMessageW(shared_hwnd(s), WM_CLOSE, 0, 0);
    if (process_handle)
        WaitForSingleObject(process_handle, 10000);
    else if (owner)
        WaitForSingleObject(owner, 10000);

done:
    if (caller)
        CloseHandle(caller);
    if (process_handle)
        CloseHandle(process_handle);
    if (owner)
        CloseHandle(owner);
    if (s)
        UnmapViewOfFile(s);
    if (map)
        CloseHandle(map);
    if (ready)
        CloseHandle(ready);
    if (release)
        CloseHandle(release);
}

static void child_main(void)
{
    WCHAR id[64], mapname[96], readyname[96], releasename[96];
    HANDLE map, ready, release;
    SHARED *s;
    BOOL blocked = g_argv[4][0] == '1';

    mbstowcs(id, g_argv[3], ARRAYSIZE(id));
    shared_names(id, mapname, readyname, releasename);
    map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, mapname);
    ready = OpenEventW(EVENT_ALL_ACCESS, FALSE, readyname);
    release = OpenEventW(EVENT_ALL_ACCESS, FALSE, releasename);
    s = map ? MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SHARED)) : NULL;
    if (s && ready && release)
        owner_run(s, ready, release, blocked);
}

START_TEST(SetWindowPosOtherThread)
{
    g_argc = winetest_get_mainargs(&g_argv);
    if (g_argc >= 5 && !strcmp(g_argv[2], "child"))
    {
        /* the argument list is: program, test name, "child", id, blocked */
        child_main();
        return;
    }

    run_cell(FALSE, FALSE, 0, 0);
    run_cell(FALSE, TRUE, 0, 0);
    run_cell(FALSE, FALSE, SWP_ASYNCWINDOWPOS, 0);
    run_cell(FALSE, FALSE, 0, 1);
    run_cell(FALSE, FALSE, 0, 2);
    run_cell(TRUE, FALSE, 0, 0);
    run_cell(TRUE, TRUE, 0, 0);
    run_cell(TRUE, FALSE, SWP_ASYNCWINDOWPOS, 0);
    run_cell(TRUE, FALSE, 0, 1);
    run_cell(TRUE, FALSE, 0, 2);
}
