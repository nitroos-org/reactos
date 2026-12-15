/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The move loop of a minimized window (WM_SYSCOMMAND SC_MOVE through DefWindowProc) uses the drag
 *              cursor of the window (its class icon, or the icon that WM_QUERYDRAGICON returns). Whether the
 *              loop ends with a move or without one, the icon can be destroyed afterwards and its handle is
 *              free again: the USER handle of a destroyed icon is given back, so the icons of successive rounds
 *              take only a few table slots (not one new one per round), and the USER object count of the
 *              process does not grow.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A fifth case ends the thread inside the loop (ExitThread in WM_ENTERSIZEMOVE).
 *
 * Functional only: nothing here makes the system fail. The loop is left with Escape that is posted before the
 * loop starts; a timer posts it again where the loop would still run (it never should). The window has no
 * system menu: a minimized window that is not moved and has one shows it when the loop ends (a click on an
 * icon), and that menu is a loop of its own.
 */

#include "precomp.h"

#define ROUNDS 150
/* A leak takes one new slot per round (150 here). On one processor the slots are the same one or two. The handle table
 * has one last-in first-out free list for the whole system: on more than one processor, handles that other threads (the
 * shell among them) free in between are handed out first, so 9 to 11 different slots are seen; the count does not grow
 * with the rounds (150, 600 and 2400 here). */
#define MAX_SLOTS 24

static HICON g_DragIcon;
static LONG g_Query, g_Enter, g_Exit;
static BOOL g_ExitInLoop;

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
        case WM_QUERYDRAGICON:
            g_Query++;
            return (LRESULT)g_DragIcon;
        case WM_ENTERSIZEMOVE:
            g_Enter++;
            if (g_ExitInLoop)
                ExitThread(0); /* the thread ends inside the move loop */
            break;
        case WM_EXITSIZEMOVE:
            g_Exit++;
            break;
        case WM_TIMER:
            /* safety only: the loop is still running, end it */
            PostMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static HICON MakeIcon(void)
{
    BYTE And[128], Xor[128];

    memset(And, 0xFF, sizeof(And));
    memset(Xor, 0, sizeof(Xor));
    return CreateIcon(GetModuleHandleW(NULL), 32, 32, 1, 1, And, Xor);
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

static BOOL Seen(UINT *Slots, int Count, UINT Slot)
{
    int i;

    for (i = 0; i < Count; i++)
        if (Slots[i] == Slot)
            return TRUE;
    return FALSE;
}

/* ClassIcon: the drag cursor is the icon of the class; otherwise the class has none and the window procedure
 * answers WM_QUERYDRAGICON. Move: the arrow keys move the window before Escape ends the loop. */
static void Test_Cell(BOOL ClassIcon, BOOL Move)
{
    UINT Slots[ROUNDS];
    int Distinct = 0, Round, Before, After, Failed = 0, NotIconic = 0;
    WNDCLASSEXW wc;
    WCHAR Name[64];
    HINSTANCE hInst = GetModuleHandleW(NULL);

    g_Query = g_Enter = g_Exit = 0;
    Before = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);

    for (Round = 0; Round < ROUNDS; Round++)
    {
        HICON Icon = MakeIcon();
        HWND hwnd;
        UINT Slot;

        if (!Icon)
        {
            ok(0, "CreateIcon failed: %lu\n", GetLastError());
            return;
        }
        Slot = (UINT)(ULONG_PTR)Icon & 0xFFFF;
        if (!Seen(Slots, Distinct, Slot))
            Slots[Distinct++] = Slot;
        g_DragIcon = Icon;

        wsprintfW(Name, L"DragCursorRefCls%d%d_%d", ClassIcon, Move, Round);
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = Name;
        wc.hIcon = ClassIcon ? Icon : NULL;
        if (!RegisterClassExW(&wc))
        {
            ok(0, "RegisterClassEx failed: %lu\n", GetLastError());
            DestroyIcon(Icon);
            return;
        }
        hwnd = CreateWindowExW(0, Name, L"DragCursorReference", WS_OVERLAPPED | WS_CAPTION | WS_MINIMIZEBOX | WS_VISIBLE,
                               10, 10, 200, 150, NULL, NULL, hInst, NULL);
        if (!hwnd)
        {
            ok(0, "CreateWindowEx failed: %lu\n", GetLastError());
            UnregisterClassW(Name, hInst);
            DestroyIcon(Icon);
            return;
        }
        ShowWindow(hwnd, SW_MINIMIZE);
        Pump();
        if (!IsIconic(hwnd))
            NotIconic++;

        SetTimer(hwnd, 1, 100, NULL);
        if (Move)
        {
            PostMessageW(hwnd, WM_KEYDOWN, VK_RIGHT, 0);
            PostMessageW(hwnd, WM_KEYDOWN, VK_DOWN, 0);
        }
        PostMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
        DefWindowProcW(hwnd, WM_SYSCOMMAND, SC_MOVE, 0);
        KillTimer(hwnd, 1);
        Pump();

        DestroyWindow(hwnd);
        UnregisterClassW(Name, hInst);
        if (!DestroyIcon(Icon))
            Failed++;
    }
    After = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);

    trace("class icon %d, move %d: %d handle slots over %d rounds, user objects %d -> %d, enter %ld exit %ld query %ld\n",
          ClassIcon, Move, Distinct, ROUNDS, Before, After, g_Enter, g_Exit, g_Query);
    ok(NotIconic == 0, "%d windows were not minimized\n", NotIconic);
    ok(g_Enter == ROUNDS && g_Exit == ROUNDS, "the move loop ran %ld times (exit %ld), expected %d\n",
       g_Enter, g_Exit, ROUNDS);
    ok(Failed == 0, "DestroyIcon failed in %d rounds\n", Failed);
    ok(Distinct <= MAX_SLOTS, "the icons of %d rounds took %d different handle slots (class icon %d, move %d): "
       "a destroyed icon's handle is not free again\n", ROUNDS, Distinct, ClassIcon, Move);
    ok(After <= Before + 2, "the USER object count grew from %d to %d (class icon %d, move %d)\n",
       Before, After, ClassIcon, Move);
}


typedef struct _LOOPTHREAD
{
    HICON Icon;
    WCHAR Name[64];
} LOOPTHREAD;

static DWORD WINAPI LoopThread(LPVOID Param)
{
    LOOPTHREAD *Data = Param;
    HICON Icon = Data->Icon;
    PCWSTR Name = Data->Name;
    WNDCLASSEXW wc;
    HINSTANCE hInst = GetModuleHandleW(NULL);
    HWND hwnd;

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = Name;
    wc.hIcon = Icon;
    if (!RegisterClassExW(&wc))
        return 1;
    hwnd = CreateWindowExW(0, Name, L"DragCursorReference", WS_OVERLAPPED | WS_CAPTION | WS_MINIMIZEBOX | WS_VISIBLE,
                           10, 10, 200, 150, NULL, NULL, hInst, NULL);
    if (hwnd)
    {
        ShowWindow(hwnd, SW_MINIMIZE);
        Pump();
        SetTimer(hwnd, 1, 100, NULL);
        PostMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
        DefWindowProcW(hwnd, WM_SYSCOMMAND, SC_MOVE, 0); /* the window procedure ends the thread inside */
    }
    return 2;
}

/* The thread that runs the move loop ends inside it (ExitThread in the WM_ENTERSIZEMOVE the loop sends). */
static void Test_ThreadEnds(void)
{
    UINT Slots[ROUNDS];
    int Distinct = 0, Round, Before, After, Failed = 0, Bad = 0;

    g_Query = g_Enter = g_Exit = 0;
    g_ExitInLoop = TRUE;
    Before = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for (Round = 0; Round < ROUNDS; Round++)
    {
        HICON Icon = MakeIcon();
        HANDLE hThread;
        LOOPTHREAD Data;
        UINT Slot;
        DWORD Wait;

        if (!Icon)
        {
            ok(0, "CreateIcon failed: %lu\n", GetLastError());
            break;
        }
        Slot = (UINT)(ULONG_PTR)Icon & 0xFFFF;
        if (!Seen(Slots, Distinct, Slot))
            Slots[Distinct++] = Slot;
        g_DragIcon = Icon;

        Data.Icon = Icon;
        wsprintfW(Data.Name, L"DragCursorRefThr%d", Round);
        hThread = CreateThread(NULL, 0, LoopThread, &Data, 0, NULL);
        if (!hThread)
        {
            ok(0, "CreateThread failed: %lu\n", GetLastError());
            DestroyIcon(Icon);
            break;
        }
        Wait = WaitForSingleObject(hThread, 10000);
        if (Wait != WAIT_OBJECT_0)
        {
            Bad++;
            TerminateThread(hThread, 0);
        }
        CloseHandle(hThread);
        /* the thread ended in the loop: its class is left, the window went with the thread */
        UnregisterClassW(Data.Name, GetModuleHandleW(NULL));
        if (!DestroyIcon(Icon))
            Failed++;
    }
    g_ExitInLoop = FALSE;
    After = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);

    trace("thread ends in the loop: %d handle slots over %d rounds, user objects %d -> %d, enter %ld\n",
          Distinct, ROUNDS, Before, After, g_Enter);
    ok(Bad == 0, "%d threads did not end\n", Bad);
    ok(g_Enter == ROUNDS, "the move loop ran %ld times, expected %d\n", g_Enter, ROUNDS);
    ok(Failed == 0, "DestroyIcon failed in %d rounds\n", Failed);
    ok(Distinct <= MAX_SLOTS, "the icons of %d rounds took %d different handle slots (thread ended in the loop)\n",
       ROUNDS, Distinct);
    ok(After <= Before + 2, "the USER object count grew from %d to %d (thread ended in the loop)\n", Before, After);
}

START_TEST(DragCursorReference)
{
    Test_Cell(TRUE, FALSE);
    Test_Cell(TRUE, TRUE);
    Test_Cell(FALSE, FALSE);
    Test_Cell(FALSE, TRUE);
    Test_ThreadEnds();
}
