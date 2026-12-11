/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DLL with global hook procedures (WH_GETMESSAGE, WH_CALLWNDPROC, WH_CBT) and an in-context
 *              WinEvent hook procedure: the first call of each in a process is remembered (GhSeenMask)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winuser.h>

static HINSTANCE g_hInst;
static volatile LONG g_seen[16];

static VOID
Note(int HookId)
{
    if (HookId >= 0 && HookId < 16)
        InterlockedExchange(&g_seen[HookId], 1);
}

/* the ids of the procedures that were called in this process, one bit each */
DWORD WINAPI
GhSeenMask(VOID)
{
    DWORD mask = 0;
    int i;

    for (i = 0; i < 16; i++)
        if (g_seen[i])
            mask |= 1u << i;
    return mask;
}

LRESULT WINAPI
GhGetMsgProc(int Code, WPARAM wParam, LPARAM lParam)
{
    Note(WH_GETMESSAGE);
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

LRESULT WINAPI
GhCwpProc(int Code, WPARAM wParam, LPARAM lParam)
{
    Note(WH_CALLWNDPROC);
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

LRESULT WINAPI
GhCbtProc(int Code, WPARAM wParam, LPARAM lParam)
{
    Note(WH_CBT);
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

/* the id 15 in the log is a WinEvent hook (WINEVENT_INCONTEXT) */
VOID WINAPI
GhWinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD thread, DWORD time)
{
    Note(15);
}

BOOL WINAPI
DllMain(HINSTANCE hInstDll, DWORD Reason, LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
        g_hInst = hInstDll;
    return TRUE;
}
