/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     List calls that take a count of entries: a count whose size in bytes is not a size is refused
 *              (32-bit kernel), and the calls answer well-formed requests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "../win32nt.h"

#define SENTINEL ((ULONG_PTR)0x5A5A5A5A)

static BOOL CALLBACK
CountMonitor(HMONITOR Monitor, HDC Dc, LPRECT Rect, LPARAM Param)
{
    ULONG *Count = (ULONG *)Param;

    ok(Monitor != NULL, "A monitor without a handle\n");
    ok(Rect->right > Rect->left && Rect->bottom > Rect->top, "An empty monitor\n");
    (*Count)++;
    return TRUE;
}

/* The monitor list is reached through user32 alone (the system call is not exported to programs), which asks
   for the count and then for a list of that size: the well-formed walk */
static void
TestMonitorList(void)
{
    ULONG Count = 0;

    ok(EnumDisplayMonitors(NULL, NULL, CountMonitor, (LPARAM)&Count), "EnumDisplayMonitors failed (%lu)\n",
       GetLastError());
    ok(Count >= 1, "No monitor was listed\n");
    ok(Count == (ULONG)GetSystemMetrics(SM_CMONITORS), "Listed %lu monitors, the system has %d\n",
       Count, GetSystemMetrics(SM_CMONITORS));
}

static void
TestInputContextList(void)
{
    HIMC List[8];
    DWORD Count = 0xdeadbeef;
    NTSTATUS Status;
    ULONG i;

    /* Well-formed. Without the input method manager the call is not served at all. */
    for (i = 0; i < RTL_NUMBER_OF(List); i++)
        List[i] = (HIMC)SENTINEL;
    Status = NtUserBuildHimcList(0, RTL_NUMBER_OF(List), List, &Count);
    ok(Status == STATUS_SUCCESS || Status == STATUS_BUFFER_TOO_SMALL || Status == STATUS_UNSUCCESSFUL,
       "Status 0x%lx\n", Status);
    if (Status == STATUS_SUCCESS)
        ok(Count <= RTL_NUMBER_OF(List), "Count %lu\n", Count);

#ifndef _WIN64
    {
        /* Counts whose list is not a 32-bit size */
        static const DWORD Counts[] = { 0x40000000, 0x40000001, 0x80000000, 0xFFFFFFFF };
        ULONG j;

        for (j = 0; j < RTL_NUMBER_OF(Counts); j++)
        {
            for (i = 0; i < RTL_NUMBER_OF(List); i++)
                List[i] = (HIMC)SENTINEL;
            Count = 0xdeadbeef;
            Status = NtUserBuildHimcList(0, Counts[j], List, &Count);
            ok(Status == STATUS_INVALID_PARAMETER, "Count 0x%lx: status 0x%lx\n", Counts[j], Status);
            ok(Count == 0xdeadbeef, "Count 0x%lx: the count was written (%lu)\n", Counts[j], Count);
            for (i = 0; i < RTL_NUMBER_OF(List); i++)
                ok(List[i] == (HIMC)SENTINEL, "Count 0x%lx: entry %lu was written\n", Counts[j], i);
        }
    }
#endif
}

static void
TestDeferredPositions(void)
{
    HWND Windows[5] = { NULL };
    HDWP Positions;
    RECT Rect;
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Windows); i++)
    {
        Windows[i] = CreateWindowExW(0, L"STATIC", L"NtUserListCounts", WS_POPUP, 0, 0, 10, 10,
                                     NULL, NULL, NULL, NULL);
        ok(Windows[i] != NULL, "CreateWindowExW failed (%lu)\n", GetLastError());
        if (!Windows[i])
            goto Cleanup;
    }

    /* Well-formed: a list made for one window grows to five */
    Positions = BeginDeferWindowPos(1);
    ok(Positions != NULL, "BeginDeferWindowPos failed (%lu)\n", GetLastError());
    for (i = 0; i < RTL_NUMBER_OF(Windows) && Positions; i++)
    {
        Positions = DeferWindowPos(Positions, Windows[i], NULL, 20 + i, 30 + i, 40, 50,
                                   SWP_NOZORDER | SWP_NOACTIVATE);
        ok(Positions != NULL, "DeferWindowPos %lu failed (%lu)\n", i, GetLastError());
    }
    if (Positions)
    {
        ok(EndDeferWindowPos(Positions), "EndDeferWindowPos failed (%lu)\n", GetLastError());
        for (i = 0; i < RTL_NUMBER_OF(Windows); i++)
        {
            ok(GetWindowRect(Windows[i], &Rect), "GetWindowRect failed (%lu)\n", GetLastError());
            ok(Rect.left == (LONG)(20 + i) && Rect.top == (LONG)(30 + i) &&
               Rect.right - Rect.left == 40 && Rect.bottom - Rect.top == 50,
               "Window %lu is at (%ld,%ld)-(%ld,%ld)\n", i, Rect.left, Rect.top, Rect.right, Rect.bottom);
        }
    }

    /* The default list */
    Positions = BeginDeferWindowPos(0);
    ok(Positions != NULL, "BeginDeferWindowPos(0) failed (%lu)\n", GetLastError());
    if (Positions)
        ok(EndDeferWindowPos(Positions), "EndDeferWindowPos failed (%lu)\n", GetLastError());

    /* A negative count */
    SetLastError(0xdeadbeef);
    Positions = BeginDeferWindowPos(-1);
    ok(Positions == NULL, "BeginDeferWindowPos(-1) returned %p\n", Positions);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "Error %lu\n", GetLastError());

#ifndef _WIN64
    {
        /* Counts whose list is not a 32-bit size */
        static const INT Counts[] = { 0x40000000, 0x7FFFFFFF };
        ULONG j;

        for (j = 0; j < RTL_NUMBER_OF(Counts); j++)
        {
            SetLastError(0xdeadbeef);
            Positions = BeginDeferWindowPos(Counts[j]);
            ok(Positions == NULL, "BeginDeferWindowPos(0x%x) returned %p\n", Counts[j], Positions);
            ok(GetLastError() == ERROR_INVALID_PARAMETER, "Count 0x%x: error %lu\n", Counts[j], GetLastError());
            if (Positions)
                EndDeferWindowPos(Positions);
        }
    }
#endif

Cleanup:
    for (i = 0; i < RTL_NUMBER_OF(Windows); i++)
    {
        if (Windows[i])
            DestroyWindow(Windows[i]);
    }
}

START_TEST(NtUserListCounts)
{
    TestMonitorList();
    TestInputContextList();
    TestDeferredPositions();
}
