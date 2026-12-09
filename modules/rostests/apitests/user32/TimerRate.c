/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A short timer period is delivered once per clock tick, not once per two ticks
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A 10 ms timer is raised to the system minimum and then runs at the clock tick (about 64 calls per second at a
 * 15.6 ms tick). The measured reference delivers about 61 per second; a count near half of that means a timer
 * waits for a second tick after it has expired. The threshold is a lower bound with room for a loaded machine.
 */

#include "precomp.h"

static LONG g_Calls;

static VOID CALLBACK TimerProc(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    g_Calls++;
}

START_TEST(TimerRate)
{
    UINT_PTR Id;
    DWORD Start, Elapsed;
    MSG Msg;
    LONG PerSecond;

    Id = SetTimer(NULL, 0, 10, TimerProc);
    ok(Id != 0, "SetTimer failed: %lu\n", GetLastError());
    if (!Id)
        return;

    Start = GetTickCount();
    do
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 5, QS_ALLINPUT);
        Elapsed = GetTickCount() - Start;
    } while (Elapsed < 2000);
    KillTimer(NULL, Id);

    PerSecond = (LONG)((ULONGLONG)g_Calls * 1000 / Elapsed);
    trace("%ld calls in %lu ms = %ld per second\n", g_Calls, Elapsed, PerSecond);
    ok(PerSecond >= 45, "A 10 ms timer ran %ld times per second, expected at least 45\n", PerSecond);
    ok(PerSecond <= 110, "A 10 ms timer ran %ld times per second, expected at most 110\n", PerSecond);
}
