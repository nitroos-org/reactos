/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     KeDetachStress: user-mode part (suspends and resumes the thread that runs the kernel part)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * Environment: KEDETACH_SECONDS (default 10), KEDETACH_MODE (default 0, the stress; see KeDetachStress.h).
 */

#include <kmt_test.h>
#include <stdlib.h>
#include "KeDetachStress.h"

static volatile LONG StopSuspender;
static volatile LONG Suspensions;

static
DWORD
WINAPI
Suspender(
    _In_ LPVOID Parameter)
{
    HANDLE Thread = Parameter;

    while (!StopSuspender)
    {
        if (SuspendThread(Thread) != (DWORD)-1)
        {
            InterlockedIncrement(&Suspensions);
            YieldProcessor();
            ResumeThread(Thread);
        }
        Sleep(1);
    }
    return 0;
}

static
ULONG
EnvValue(
    _In_ PCSTR Name,
    _In_ ULONG Default)
{
    CHAR Value[32];
    DWORD Length = GetEnvironmentVariableA(Name, Value, sizeof(Value));

    if (Length == 0 || Length >= sizeof(Value))
        return Default;
    return strtoul(Value, NULL, 10);
}

START_TEST(KeDetachStress)
{
    KE_DETACH_STRESS_DATA Data;
    HANDLE Self, Helper = NULL;
    DWORD Error;

    Data.Seconds = EnvValue("KEDETACH_SECONDS", 10);
    Data.Mode = EnvValue("KEDETACH_MODE", 0);

    if (Data.Mode == 0 &&
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &Self,
                        THREAD_SUSPEND_RESUME, FALSE, 0))
    {
        StopSuspender = 0;
        Helper = CreateThread(NULL, 0, Suspender, Self, 0, NULL);
        ok(Helper != NULL, "CreateThread failed with %lu\n", GetLastError());
    }

    Error = KmtRunKernelTestWithData("KeDetachStress", &Data, sizeof(Data));
    ok_eq_int(Error, ERROR_SUCCESS);

    if (Helper)
    {
        StopSuspender = 1;
        WaitForSingleObject(Helper, INFINITE);
        CloseHandle(Helper);
        CloseHandle(Self);
        trace("%ld suspensions\n", Suspensions);
    }
}
