/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     USER objects a process leaves behind do not keep its win32k process record alive
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A process that exits with menus, an accelerator table, a cursor, hooks or windows still in place has
 * them destroyed by win32k's process and thread cleanup. Each of these objects holds the process record
 * (PROCESSINFO, pool tag Uspi), so one that is not destroyed keeps the record of the ended process.
 * The record count must not grow with the number of children that ended this way.
 */

#include "precomp.h"

#define CHILD_COUNT 30

typedef struct
{
    ULONG Tag;
    ULONG PagedAllocs, PagedFrees;
    SIZE_T PagedUsed;
    ULONG NonPagedAllocs, NonPagedFrees;
    SIZE_T NonPagedUsed;
} MPE_POOLTAG;

typedef LONG (WINAPI *PNTQSI)(ULONG, PVOID, ULONG, PULONG);

/* Live allocations (allocations - frees) of a pool tag, -1 if the pool tags cannot be read */
static LONG PoolLive(ULONG Tag)
{
    static PNTQSI pNtQsi;
    static BYTE *Info;
    ULONG Size = 1 << 20, Ret, Count, i;
    MPE_POOLTAG *t;

    if (!pNtQsi)
        pNtQsi = (PNTQSI)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation");
    if (!Info)
        Info = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!pNtQsi || !Info || pNtQsi(22 /* SystemPoolTagInformation */, Info, Size, &Ret) != 0)
        return -1;
    Count = *(ULONG *)Info;
    t = (MPE_POOLTAG *)(Info + sizeof(SIZE_T));
    for (i = 0; i < Count; i++)
    {
        if (t[i].Tag == Tag)
            return (LONG)(t[i].PagedAllocs - t[i].PagedFrees + t[i].NonPagedAllocs - t[i].NonPagedFrees);
    }
    return 0;
}

#define TAG_USPI ((ULONG)'U' | ((ULONG)'s' << 8) | ((ULONG)'p' << 16) | ((ULONG)'i' << 24))

static LRESULT CALLBACK ChildWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK ChildCbt(int code, WPARAM wParam, LPARAM lParam)
{
    return CallNextHookEx(NULL, code, wParam, lParam);
}

static void CALLBACK ChildWinEvent(HWINEVENTHOOK h, DWORD e, HWND w, LONG o, LONG c, DWORD t, DWORD ms)
{
}

static HMENU MakeMenuBar(void)
{
    HMENU Bar = CreateMenu(), Sub = CreatePopupMenu(), SubSub = CreatePopupMenu();

    AppendMenuW(SubSub, MF_STRING, 3, L"inner");
    AppendMenuW(Sub, MF_STRING, 1, L"item");
    AppendMenuW(Sub, MF_POPUP, (UINT_PTR)SubSub, L"more");
    AppendMenuW(Bar, MF_POPUP, (UINT_PTR)Sub, L"menu");
    return Bar;
}

/* The child: creates the objects of its mode and exits without destroying them */
static void RunChild(const char *Mode)
{
    WNDCLASSW wc = { 0 };
    MSG msg;
    DWORD Start;
    HWND hwnd;

    wc.lpfnWndProc = ChildWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MenuProcessExit";
    RegisterClassW(&wc);

    if (!strcmp(Mode, "menus"))
    {
        HMENU Popup = CreatePopupMenu();

        /* A context menu and a menu bar that no window uses (the menus of Notepad++ and WinMerge) */
        AppendMenuW(Popup, MF_STRING, 1, L"copy");
        if (!Popup || !MakeMenuBar())
            ExitProcess(1);
    }
    else
    {
        /* The table on a 4-byte boundary: this test is about the process exit, not about the alignment */
        union { ACCEL Accel; ULONG Align; } Table = { { FVIRTKEY | FCONTROL, 'A', 1 } };
        BYTE AndMask[32 * 4], XorMask[32 * 4];

        memset(AndMask, 0xff, sizeof(AndMask));
        memset(XorMask, 0, sizeof(XorMask));
        /* A window with a menu bar and a timer, left open; an accelerator table, a cursor, hooks */
        hwnd = CreateWindowExW(0, L"MenuProcessExit", L"MenuProcessExit", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                               0, 0, 200, 100, NULL, MakeMenuBar(), wc.hInstance, NULL);
        if (!hwnd)
            ExitProcess(2);
        GetSystemMenu(hwnd, FALSE);
        SetTimer(hwnd, 1, 10, NULL);
        if (!CreateAcceleratorTableW(&Table.Accel, 1))
            ExitProcess(3);
        if (!CreateCursor(wc.hInstance, 0, 0, 32, 32, AndMask, XorMask))
            ExitProcess(4);
        if (!SetWindowsHookExW(WH_CBT, ChildCbt, NULL, GetCurrentThreadId()))
            ExitProcess(5);
        if (!SetWinEventHook(EVENT_MIN, EVENT_MAX, NULL, ChildWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT))
            ExitProcess(6);
    }

    Start = GetTickCount();
    while (GetTickCount() - Start < 100)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    }
    ExitProcess(0);
}

static void RunChildren(const char *Mode)
{
    CHAR Self[MAX_PATH], CommandLine[MAX_PATH + 64];
    LONG Before, After;
    UINT i, Done = 0, Waited;

    Before = PoolLive(TAG_USPI);
    if (Before < 0)
    {
        skip("%s: no pool tag information\n", Mode);
        return;
    }

    GetModuleFileNameA(NULL, Self, sizeof(Self));
    for (i = 0; i < CHILD_COUNT; i++)
    {
        STARTUPINFOA Startup = { sizeof(Startup) };
        PROCESS_INFORMATION Info;
        DWORD ExitCode = 0xDEADBEEF;

        sprintf(CommandLine, "\"%s\" MenuProcessExit child %s", Self, Mode);
        if (!CreateProcessA(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info))
        {
            ok(0, "%s: CreateProcess %u failed, error %lu\n", Mode, i, GetLastError());
            break;
        }
        ok(WaitForSingleObject(Info.hProcess, 60000) == WAIT_OBJECT_0, "%s: child %u did not exit\n", Mode, i);
        GetExitCodeProcess(Info.hProcess, &ExitCode);
        ok(ExitCode == 0, "%s: child %u exit code %lu\n", Mode, i, ExitCode);
        CloseHandle(Info.hThread);
        CloseHandle(Info.hProcess);
        if (ExitCode == 0)
            Done++;
    }
    ok(Done == CHILD_COUNT, "%s: %u of %u children worked\n", Mode, Done, CHILD_COUNT);

    /* The record of an ended process goes with its last reference: give the cleanup a moment */
    for (Waited = 0; ; Waited += 250)
    {
        After = PoolLive(TAG_USPI);
        if (After - Before < (LONG)CHILD_COUNT / 2 || Waited >= 5000)
            break;
        Sleep(250);
    }
    trace("%s: process records (Uspi) %ld -> %ld after %u children\n", Mode, Before, After, Done);
    ok(After - Before < (LONG)CHILD_COUNT / 2, "%s: %ld process records of ended children are left (%ld -> %ld, %u children)\n",
       Mode, After - Before, Before, After, Done);
}

START_TEST(MenuProcessExit)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        RunChild(argv[3]);
        return;
    }

    RunChildren("menus");
    RunChildren("objects");
}
