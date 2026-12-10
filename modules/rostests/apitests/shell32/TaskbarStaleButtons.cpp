/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Test that the taskbar drops the button of a window whose destruction it was never told about
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The shell hook messages are posted to the queue of the taskbar's thread, and a post to a full queue is dropped.
 * The test stops that thread, fills its queue, destroys windows that have a button, lets the thread go and shows
 * one more window: the buttons of the destroyed windows must be gone.
 */

#include "shelltest.h"
#include <commctrl.h>

#define FLOOD_ROUNDS_MAX 6000

static const WCHAR s_szClassName[] = L"TaskbarStaleButtonsTest";

typedef struct
{
    HWND hwndTray;
    HWND hwndToolbar;
} FINDTASKS;

static BOOL CALLBACK FindToolbarProc(HWND hwnd, LPARAM lParam)
{
    FINDTASKS *pFind = (FINDTASKS *)lParam;
    WCHAR szClass[64];
    HWND hwndToolbar;

    if (!GetClassNameW(hwnd, szClass, _countof(szClass)) || wcscmp(szClass, L"MSTaskSwWClass"))
        return TRUE;

    hwndToolbar = FindWindowExW(hwnd, NULL, L"ToolbarWindow32", NULL);
    if (hwndToolbar)
        pFind->hwndToolbar = hwndToolbar;
    return !hwndToolbar;
}

static HWND GetTaskToolbar(HWND hwndTray)
{
    FINDTASKS Find = { hwndTray, NULL };
    EnumChildWindows(hwndTray, FindToolbarProc, (LPARAM)&Find);
    return Find.hwndToolbar;
}

static INT ButtonCount(HWND hwndToolbar)
{
    return (INT)SendMessageW(hwndToolbar, TB_BUTTONCOUNT, 0, 0);
}

static void Pump(DWORD dwMilliseconds)
{
    MSG msg;
    DWORD dwStart = GetTickCount();

    while (GetTickCount() - dwStart < dwMilliseconds)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(20);
    }
}

static HWND ShowTestWindow(PCWSTR pszTitle)
{
    HWND hwnd = CreateWindowW(s_szClassName, pszTitle, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 200, 100,
                              NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (hwnd)
        UpdateWindow(hwnd);
    return hwnd;
}

/* Wait until the number of buttons has the wanted value */
static BOOL WaitForButtons(HWND hwndToolbar, INT nWanted, DWORD dwMilliseconds)
{
    DWORD dwStart = GetTickCount();

    do
    {
        if (ButtonCount(hwndToolbar) == nWanted)
            return TRUE;
        Pump(100);
    } while (GetTickCount() - dwStart < dwMilliseconds);

    return ButtonCount(hwndToolbar) == nWanted;
}

START_TEST(TaskbarStaleButtons)
{
    WNDCLASSW wc;
    HWND hwndTray, hwndToolbar, hwnd[3], hwndMore, hwndFlood;
    DWORD dwThreadId, dwProcessId;
    HANDLE hThread;
    INT nBefore, nWith, nAfter, i, Round;
    BOOL bFull = FALSE;

    hwndTray = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!hwndTray || !IsWindowVisible(hwndTray))
    {
        skip("Taskbar not found\n");
        return;
    }

    hwndToolbar = GetTaskToolbar(hwndTray);
    if (!hwndToolbar)
    {
        skip("The list of the task buttons was not found\n");
        return;
    }

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = s_szClassName;
    if (!RegisterClassW(&wc))
    {
        skip("RegisterClassW failed\n");
        return;
    }

    dwThreadId = GetWindowThreadProcessId(hwndTray, &dwProcessId);
    hThread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, dwThreadId);
    if (!hThread)
    {
        skip("Cannot open the thread of the taskbar: %lu\n", GetLastError());
        return;
    }

    nBefore = ButtonCount(hwndToolbar);
    for (i = 0; i < 3; i++)
        hwnd[i] = ShowTestWindow(L"Stale button test");
    Pump(500);
    nWith = nBefore + 3;
    if (!WaitForButtons(hwndToolbar, nWith, 5000))
    {
        skip("The windows did not get one button each (%d buttons, %d before)\n", ButtonCount(hwndToolbar), nBefore);
        goto cleanup;
    }

    /* Stop the taskbar and fill the queue of its thread */
    if (SuspendThread(hThread) == (DWORD)-1)
    {
        skip("SuspendThread failed: %lu\n", GetLastError());
        goto cleanup;
    }

    for (Round = 0; Round < FLOOD_ROUNDS_MAX && !bFull; Round++)
    {
        hwndFlood = ShowTestWindow(L"Flood");
        if (hwndFlood)
            DestroyWindow(hwndFlood);
        if (Round % 20 == 19)
        {
            SetLastError(0);
            if (!PostMessageW(hwndTray, WM_NULL, 0, 0))
                bFull = TRUE;
        }
    }

    for (i = 0; i < 3; i++)
        DestroyWindow(hwnd[i]);
    hwnd[0] = hwnd[1] = hwnd[2] = NULL;

    ResumeThread(hThread);

    ok(bFull, "The queue of the taskbar did not fill up in %d rounds\n", Round);
    if (!bFull)
        goto cleanup;

    /* The taskbar works through its queue, then another window is shown */
    Pump(10000);
    hwndMore = ShowTestWindow(L"Stale button test, last");
    Pump(3000);
    nAfter = ButtonCount(hwndToolbar);
    ok(nAfter == nBefore + 1, "%d buttons after the windows were destroyed, expected %d (before: %d)\n",
       nAfter, nBefore + 1, nBefore);
    if (hwndMore)
        DestroyWindow(hwndMore);
    WaitForButtons(hwndToolbar, nBefore, 5000);

cleanup:
    for (i = 0; i < 3; i++)
    {
        if (hwnd[i] && IsWindow(hwnd[i]))
            DestroyWindow(hwnd[i]);
    }
    CloseHandle(hThread);
    UnregisterClassW(s_szClassName, GetModuleHandleW(NULL));
}
