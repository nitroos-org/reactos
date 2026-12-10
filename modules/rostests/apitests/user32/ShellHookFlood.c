/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shell hook notifications under a flood of window creation and destruction: none is lost
 *              while the hook window's queue has room, and the queue holds at most the posted-message limit
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#ifndef HSHELL_WINDOWCREATED
#define HSHELL_WINDOWCREATED   1
#define HSHELL_WINDOWDESTROYED 2
#endif

#define PUMPED_ROUNDS   800
#define FLOOD_ROUNDS    2600
#define LIMIT           10000

static UINT g_uShellMsg;
static HWND g_hwndHook;
static HANDLE g_hReady, g_hPump, g_hDone, g_hDrained;
static volatile LONG g_Created, g_Destroyed, g_Other;
static LONG g_Kinds[64]; /* all shell hook messages of a drain by kind: 0..31, and 0x8000..0x801F as 32..63 */
static HWND g_Handles[FLOOD_ROUNDS];
static volatile LONG g_nHandles;

static
BOOL
IsTestHandle(HWND hWnd)
{
    LONG i, n = g_nHandles;

    for (i = 0; i < n; i++)
    {
        if (g_Handles[i] == hWnd)
            return TRUE;
    }
    return FALSE;
}

static
void
CountMessage(const MSG *pMsg)
{
    if (pMsg->message != g_uShellMsg)
        return;
    g_Kinds[(pMsg->wParam & 0x8000 ? 32 : 0) + (pMsg->wParam & 0x1F)]++;
    if (!IsTestHandle((HWND)pMsg->lParam))
    {
        InterlockedIncrement(&g_Other);
        return;
    }
    if (pMsg->wParam == HSHELL_WINDOWCREATED)
        InterlockedIncrement(&g_Created);
    else if (pMsg->wParam == HSHELL_WINDOWDESTROYED)
        InterlockedIncrement(&g_Destroyed);
    else
        InterlockedIncrement(&g_Other);
}

static
DWORD
WINAPI
HookThread(LPVOID Param)
{
    MSG Msg;
    HANDLE Events[2];

    g_hwndHook = CreateWindowExA(0, "static", "ShellHookFlood hook", WS_POPUP,
                                 0, 0, 10, 10, NULL, NULL, GetModuleHandleA(NULL), NULL);
    if (g_hwndHook)
        ok(RegisterShellHookWindow(g_hwndHook), "RegisterShellHookWindow failed\n");
    SetEvent(g_hReady);

    /* Reads its queue only when told to, until it is told that it is done: the windows of a flood are all
       known to the counting when the messages about them are read */
    Events[0] = g_hPump;
    Events[1] = g_hDone;
    while (WaitForMultipleObjects(2, Events, FALSE, INFINITE) == WAIT_OBJECT_0)
    {
        while (PeekMessageA(&Msg, NULL, 0, 0, PM_REMOVE))
            CountMessage(&Msg);
        ResetEvent(g_hPump);
        SetEvent(g_hDrained);
    }
    if (g_hwndHook)
    {
        DeregisterShellHookWindow(g_hwndHook);
        DestroyWindow(g_hwndHook);
    }
    return 0;
}

static
void
Drain(void)
{
    ResetEvent(g_hDrained);
    SetEvent(g_hPump);
    WaitForSingleObject(g_hDrained, INFINITE);
}

static
void
Round(void)
{
    HWND hWnd = CreateWindowExA(0, "static", "ShellHookFlood",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                20, 20, 120, 80, NULL, NULL, GetModuleHandleA(NULL), NULL);
    if (hWnd)
    {
        if (g_nHandles < FLOOD_ROUNDS)
            g_Handles[g_nHandles++] = hWnd;
        DestroyWindow(hWnd);
    }
}

static
void
Flood(INT Rounds)
{
    INT i;

    for (i = 0; i < Rounds; i++)
        Round();
}

START_TEST(ShellHookFlood)
{
    HANDLE hThread;
    BOOL bPost;
    DWORD Err;
    LONG Shell;

    g_uShellMsg = RegisterWindowMessageA("SHELLHOOK");
    g_hReady = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_hPump = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_hDone = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_hDrained = CreateEventA(NULL, TRUE, FALSE, NULL);

    hThread = CreateThread(NULL, 0, HookThread, NULL, 0, NULL);
    WaitForSingleObject(g_hReady, INFINITE);
    if (!g_hwndHook)
    {
        skip("The hook window was not created\n");
        return;
    }

    /* Part 1: below the limit nothing is lost. Every window is announced once when it is created and twice when it
       is destroyed (as measured on Windows Server 2022: no coalescing, one post for each event). */
    Flood(PUMPED_ROUNDS);
    Drain();
    ok(g_Created == PUMPED_ROUNDS, "HSHELL_WINDOWCREATED received %ld times, expected %d\n", g_Created, PUMPED_ROUNDS);
    ok(g_Destroyed == 2 * PUMPED_ROUNDS, "HSHELL_WINDOWDESTROYED received %ld times, expected %d\n", g_Destroyed, 2 * PUMPED_ROUNDS);

    /* Part 2: a hook window whose queue is not read holds at most the limit and the posts behind it are dropped,
       without a message to tell (Windows Server 2022: exactly 10000 messages in the queue, the first ones) */
    g_nHandles = 0;
    g_Created = g_Destroyed = g_Other = 0;
    Flood(FLOOD_ROUNDS);
    SetLastError(0);
    bPost = PostMessageA(g_hwndHook, WM_NULL, 0, 0);
    Err = GetLastError();
    ok(!bPost, "PostMessage to a queue that holds the limit succeeded\n");
    ok(Err == ERROR_NOT_ENOUGH_QUOTA, "PostMessage failed with %lu, expected %u\n", Err, ERROR_NOT_ENOUGH_QUOTA);
    Drain();
    Shell = g_Created + g_Destroyed + g_Other;
    trace("Drained: %ld shell hook messages (created %ld, destroyed %ld, other %ld)\n", Shell, g_Created, g_Destroyed, g_Other);
    {
        INT k;

        for (k = 0; k < 64; k++)
        {
            if (g_Kinds[k])
                trace("  kind 0x%04x: %ld\n", (k >= 32 ? 0x8000 : 0) + (k & 0x1F), g_Kinds[k]);
        }
    }
    ok(Shell == LIMIT, "The queue held %ld shell hook messages, expected the limit %d\n", Shell, LIMIT);

    /* Part 3: room again, nothing is lost any more and a post succeeds */
    g_Created = g_Destroyed = g_Other = 0;
    g_nHandles = 0;
    Flood(20);
    bPost = PostMessageA(g_hwndHook, WM_NULL, 0, 0);
    ok(bPost, "PostMessage failed with %lu after the queue was read\n", GetLastError());
    Drain();
    ok(g_Created == 20, "After the queue was read, HSHELL_WINDOWCREATED received %ld times, expected 20\n", g_Created);
    ok(g_Destroyed == 40, "After the queue was read, HSHELL_WINDOWDESTROYED received %ld times, expected 40\n", g_Destroyed);

    SetEvent(g_hDone);
    WaitForSingleObject(hThread, INFINITE);
    CloseHandle(hThread);
}
