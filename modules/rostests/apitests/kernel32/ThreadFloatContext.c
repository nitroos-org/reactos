/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The floating point part of the context that GetThreadContext reads from another 64-bit thread:
 *              a thread that was created suspended and has not run yet, and a running thread that is suspended
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A new thread starts with the x87 control word 0x27F and MXCSR 0x1F80 (measured on Windows 10 22H2, x64).
 * A suspended thread reads back the control word and MXCSR it was running with.
 */

#include "precomp.h"

#ifdef _M_AMD64

#include <xmmintrin.h>

#define START_FPCSR 0x027F
#define START_MXCSR 0x1F80
#define WORK_MXCSR  0x5F80   /* round up */

static volatile LONG gReady, gStop;

static DWORD WINAPI Spinner(LPVOID Param)
{
    _mm_setcsr(WORK_MXCSR);
#ifdef __GNUC__
    {
        unsigned short Cw = 0x037F; /* extended precision */
        __asm__ __volatile__("fldcw %0" : : "m"(Cw));
    }
#endif
    InterlockedExchange(&gReady, 1);
    while (!gStop)
        YieldProcessor();
    return 0;
}

static DWORD WINAPI Idle(LPVOID Param)
{
    return 0;
}

START_TEST(ThreadFloatContext)
{
    CONTEXT Context;
    HANDLE hThread;
    DWORD Id;

    /* A thread that has not run yet */
    hThread = CreateThread(NULL, 0, Idle, NULL, CREATE_SUSPENDED, &Id);
    ok(hThread != NULL, "CreateThread failed %lu\n", GetLastError());
    if (hThread)
    {
        ZeroMemory(&Context, sizeof(Context));
        Context.ContextFlags = CONTEXT_FLOATING_POINT;
        ok(GetThreadContext(hThread, &Context), "GetThreadContext failed %lu\n", GetLastError());
        ok_hex(Context.FltSave.ControlWord, START_FPCSR);
        ok_hex(Context.FltSave.MxCsr, START_MXCSR);
        ok_hex(Context.MxCsr, START_MXCSR);
        ResumeThread(hThread);
        WaitForSingleObject(hThread, 5000);
        CloseHandle(hThread);
    }

    /* A running thread, suspended */
    hThread = CreateThread(NULL, 0, Spinner, NULL, 0, &Id);
    ok(hThread != NULL, "CreateThread failed %lu\n", GetLastError());
    if (hThread)
    {
        int i;

        for (i = 0; i < 500 && !gReady; i++)
            Sleep(10);
        ok(gReady, "the thread did not start\n");
        ok(SuspendThread(hThread) == 0, "SuspendThread failed %lu\n", GetLastError());
        ZeroMemory(&Context, sizeof(Context));
        Context.ContextFlags = CONTEXT_FLOATING_POINT;
        ok(GetThreadContext(hThread, &Context), "GetThreadContext failed %lu\n", GetLastError());
        ok_hex(Context.FltSave.MxCsr, WORK_MXCSR);
        ok_hex(Context.MxCsr, WORK_MXCSR);
#ifdef __GNUC__
        ok_hex(Context.FltSave.ControlWord, 0x037F);
#endif
        ResumeThread(hThread);
        InterlockedExchange(&gStop, 1);
        WaitForSingleObject(hThread, 5000);
        CloseHandle(hThread);
    }
}

#else

START_TEST(ThreadFloatContext)
{
    skip("Test only for x64\n");
}

#endif
