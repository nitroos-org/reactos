/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A thread that suspends itself does not return from the call before another thread resumed it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define THREAD_COUNT 800
#define BATCH_COUNT 16
#define TIME_LIMIT 45000

typedef struct _SELF
{
    HANDLE Thread;
    volatile LONG Calling;
    volatile LONG Released;
    volatile LONG RanEarly;
    volatile DWORD PreviousCount;
} SELF, *PSELF;

static DWORD WINAPI SelfThread(PVOID Parameter)
{
    PSELF Self = Parameter;

    Self->Calling = 1;
    Self->PreviousCount = SuspendThread(GetCurrentThread());
    if (!Self->Released)
    {
        /* Stay here: a suspension that arrives now must not stop the thread with a lock of the thread exit held */
        Self->RanEarly = 1;
        while (!Self->Released) YieldProcessor();
    }
    return 0;
}

START_TEST(SuspendThreadSelf)
{
    SELF Selves[BATCH_COUNT];
    ULONG Total = 0, Early = 0, WrongCount = 0, NotEnded = 0, i, Tries;
    DWORD Start = GetTickCount();

    while (Total < THREAD_COUNT && !NotEnded && GetTickCount() - Start < TIME_LIMIT)
    {
        ZeroMemory(Selves, sizeof(Selves));
        for (i = 0; i < BATCH_COUNT; i++)
        {
            Selves[i].Thread = CreateThread(NULL, 0, SelfThread, &Selves[i], 0, NULL);
            ok(Selves[i].Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
        }

        /* All threads are at the call, and have time to come back from it */
        for (i = 0; i < BATCH_COUNT; i++)
        {
            for (Tries = 0; Selves[i].Thread && !Selves[i].Calling && Tries < 1000; Tries++) Sleep(1);
        }
        Sleep(10);

        for (i = 0; i < BATCH_COUNT; i++)
        {
            if (!Selves[i].Thread) continue;
            Selves[i].Released = 1;
            for (Tries = 0; Tries < 500; Tries++)
            {
                ResumeThread(Selves[i].Thread);
                if (WaitForSingleObject(Selves[i].Thread, 10) == WAIT_OBJECT_0) break;
            }
            if (Tries == 500) NotEnded++;
            if (Selves[i].RanEarly) Early++;
            if (Selves[i].PreviousCount != 0) WrongCount++;
            CloseHandle(Selves[i].Thread);
            Total++;
        }
    }
    trace("%lu threads, %lu ran past the call, %lu ms\n", Total, Early, GetTickCount() - Start);
    ok(Total >= BATCH_COUNT, "only %lu threads in the time\n", Total);
    ok(Early == 0, "%lu of %lu threads returned from SuspendThread before they were resumed\n", Early, Total);
    ok(WrongCount == 0, "%lu of %lu threads got a previous count other than 0\n", WrongCount, Total);
    ok(NotEnded == 0, "%lu threads did not end after ResumeThread\n", NotEnded);

    /* The stack holds the state of a thread that is still there */
    if (NotEnded) ExitProcess(1);
}
