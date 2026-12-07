/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:         Test that setting the system time broadcasts WM_TIMECHANGE
 */

#include "precomp.h"

static volatile LONG s_TimeChanges;

static LRESULT CALLBACK
TimeChangeWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_TIMECHANGE)
        InterlockedIncrement(&s_TimeChanges);
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static BOOL
EnableSystemTimePrivilege(void)
{
    HANDLE hToken;
    TOKEN_PRIVILEGES tp;
    BOOL ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &hToken))
        return FALSE;

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    ret = LookupPrivilegeValueW(NULL, L"SeSystemtimePrivilege", &tp.Privileges[0].Luid) &&
          AdjustTokenPrivileges(hToken, FALSE, &tp, 0, NULL, NULL) &&
          GetLastError() == ERROR_SUCCESS;
    CloseHandle(hToken);
    return ret;
}

/* Sets the system time to the time it has now */
static BOOL
SetClockToNow(void)
{
    SYSTEMTIME st;

    GetSystemTime(&st);
    return SetSystemTime(&st);
}

static DWORD CALLBACK
SetClockThread(PVOID pParam)
{
    *(BOOL *)pParam = SetClockToNow();
    return 0;
}

/* Pumps the messages of this thread until the counter reaches Wanted or the time is up */
static BOOL
WaitForTimeChanges(LONG Wanted, DWORD Timeout)
{
    DWORD Start = GetTickCount();
    MSG msg;

    while (s_TimeChanges < Wanted)
    {
        DWORD Elapsed = GetTickCount() - Start;
        if (Elapsed >= Timeout)
            break;
        MsgWaitForMultipleObjects(0, NULL, FALSE, Timeout - Elapsed, QS_ALLINPUT);
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return s_TimeChanges >= Wanted;
}

START_TEST(WmTimeChange)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    HANDLE hThread;
    BOOL ret, threadRet = FALSE;

    if (!EnableSystemTimePrivilege())
    {
        skip("SeSystemtimePrivilege is not available (error %lu)\n", GetLastError());
        return;
    }

    wc.lpfnWndProc = TimeChangeWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"WmTimeChangeClass";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed %lu\n", GetLastError());

    hwnd = CreateWindowExW(0, wc.lpszClassName, L"WmTimeChange", WS_OVERLAPPED,
                           0, 0, 100, 100, NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed %lu\n", GetLastError());
    if (!hwnd)
        goto Quit;

    /* The time is set from the thread that owns the window */
    s_TimeChanges = 0;
    ret = SetClockToNow();
    ok(ret, "SetSystemTime failed %lu\n", GetLastError());
    ok(WaitForTimeChanges(1, 5000), "no WM_TIMECHANGE after SetSystemTime\n");

    /* The same from the local time call */
    s_TimeChanges = 0;
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        ret = SetLocalTime(&st);
        ok(ret, "SetLocalTime failed %lu\n", GetLastError());
    }
    ok(WaitForTimeChanges(1, 5000), "no WM_TIMECHANGE after SetLocalTime\n");

    /* The time is set from a thread that has no window and no message queue */
    s_TimeChanges = 0;
    hThread = CreateThread(NULL, 0, SetClockThread, &threadRet, 0, NULL);
    ok(hThread != NULL, "CreateThread failed %lu\n", GetLastError());
    if (hThread)
    {
        WaitForSingleObject(hThread, 5000);
        CloseHandle(hThread);
        ok(threadRet, "SetSystemTime failed in the thread\n");
        ok(WaitForTimeChanges(1, 5000), "no WM_TIMECHANGE after SetSystemTime from another thread\n");
    }

    DestroyWindow(hwnd);
Quit:
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
