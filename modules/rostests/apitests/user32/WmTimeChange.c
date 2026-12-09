/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:         Test that setting the system time or the time zone broadcasts WM_TIMECHANGE,
 *                  and that the change to daylight saving time does, which a system thread makes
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
EnablePrivilege(PCWSTR pszName)
{
    HANDLE hToken;
    TOKEN_PRIVILEGES tp;
    BOOL ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &hToken))
        return FALSE;

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    ret = LookupPrivilegeValueW(NULL, pszName, &tp.Privileges[0].Luid) &&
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

/* A system time that is Seconds from now, as a SYSTEMTIME */
static void
TimeFromNow(LONGLONG Seconds, SYSTEMTIME *pst)
{
    FILETIME ft;
    ULARGE_INTEGER ul;

    GetSystemTimeAsFileTime(&ft);
    ul.LowPart = ft.dwLowDateTime;
    ul.HighPart = ft.dwHighDateTime;
    ul.QuadPart += (ULONGLONG)Seconds * 10000000;
    ft.dwLowDateTime = ul.LowPart;
    ft.dwHighDateTime = ul.HighPart;
    FileTimeToSystemTime(&ft, pst);
}

/*
 * The change to daylight saving time is made by a work item of the system, which is in no session.
 * The windows still get WM_TIMECHANGE when it happens, not only with the next tick of the clock.
 */
static void
TestDaylightTransition(void)
{
    TIME_ZONE_INFORMATION oldZone, zone = { 0 };
    DWORD oldRet;
    BOOL ret;

    if (!EnablePrivilege(L"SeTimeZonePrivilege"))
    {
        skip("SeTimeZonePrivilege is not available (error %lu)\n", GetLastError());
        return;
    }

    oldRet = GetTimeZoneInformation(&oldZone);
    ok(oldRet != TIME_ZONE_ID_INVALID, "GetTimeZoneInformation failed %lu\n", GetLastError());
    if (oldRet == TIME_ZONE_ID_INVALID)
        return;

    /* UTC, with daylight saving time that starts in 10 s and ends in an hour, both on absolute dates */
    zone.DaylightBias = -60;
    wcscpy(zone.StandardName, L"WmTime Standard");
    wcscpy(zone.DaylightName, L"WmTime Daylight");
    TimeFromNow(10, &zone.DaylightDate);
    TimeFromNow(3600, &zone.StandardDate);

    s_TimeChanges = 0;
    ret = SetTimeZoneInformation(&zone);
    ok(ret, "SetTimeZoneInformation failed %lu\n", GetLastError());
    if (ret)
    {
        ok(WaitForTimeChanges(1, 5000), "no WM_TIMECHANGE after SetTimeZoneInformation\n");

        /* The message of the change itself came at once; the transition is 10 s after it, well before the clock's minute */
        ok(WaitForTimeChanges(2, 20000), "no WM_TIMECHANGE when daylight saving time started\n");

        ok(GetTimeZoneInformation(&zone) == TIME_ZONE_ID_DAYLIGHT, "daylight saving time did not start\n");
    }

    SetTimeZoneInformation(&oldZone);
}

START_TEST(WmTimeChange)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    HANDLE hThread;
    BOOL ret, threadRet = FALSE;

    if (!EnablePrivilege(L"SeSystemtimePrivilege"))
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

    TestDaylightTransition();

    DestroyWindow(hwnd);
Quit:
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
