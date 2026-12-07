/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A thread whose context gets an instruction pointer the processor cannot return
 *              to faults in user mode, can handle that, and the system keeps running
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The kernel returns to user mode through the trap frame's Rip with sysretq (system calls) or
 * iretq (interrupts, exceptions, NtContinue). A context written with NtContinue or
 * SetThreadContext can put any value there. Each part gives a thread such a context on one of
 * those paths; the thread must take an access violation in user mode, which a vectored handler
 * here turns into a clean thread exit:
 *  1 NtContinue with a non-canonical Rip (leaves through iretq);
 *  2 a thread waiting in a system call, set to a non-canonical Rip (leaves through sysretq);
 *  3 a thread spinning in user mode, suspended, set to a non-canonical Rip (iretq);
 *  4 as 3 with the compatibility mode code selector and a Rip above 4 GB whose low 32 bits are
 *    not mapped (iretq to compatibility mode);
 *  5 NtContinue with a canonical kernel half Rip (a control: the processor takes it).
 * NCCTX_PART=n runs part n only. The test does not show the addresses it gets.
 */

#include "precomp.h"
#include <ndk/kefuncs.h>

#ifdef _M_AMD64

#define NC_NONCANONICAL     0x0000800000001000ULL
#define NC_KERNELHALF       0xFFFF800000001000ULL
#define NC_COMPAT_HIGH      0x0000000100001000ULL
#define NC_DONE             0x600D

static HANDLE NcGo, NcReady;
static volatile LONG NcFaults, NcCode, NcStop;
static volatile DWORD NcTargetId;
static volatile USHORT NcFaultCs;
static DECLSPEC_ALIGN(16) UCHAR NcRecoverStack[16384];

static DECLSPEC_NORETURN VOID NcRecover(VOID)
{
    ExitThread(NC_DONE);
}

static LONG CALLBACK NcHandler(PEXCEPTION_POINTERS Info)
{
    if (GetCurrentThreadId() != NcTargetId)
        return EXCEPTION_CONTINUE_SEARCH;

    InterlockedIncrement(&NcFaults);
    InterlockedExchange(&NcCode, (LONG)Info->ExceptionRecord->ExceptionCode);
    NcFaultCs = Info->ContextRecord->SegCs;

    /* Leave on a stack of our own, in 64-bit code (rsp as after a call) */
    Info->ContextRecord->SegCs = 0x33;
    Info->ContextRecord->Rip = (ULONG_PTR)NcRecover;
    Info->ContextRecord->Rsp = (ULONG_PTR)&NcRecoverStack[sizeof(NcRecoverStack) - 40];
    return EXCEPTION_CONTINUE_EXECUTION;
}

static DWORD WINAPI NcContinueThread(PVOID Parameter)
{
    CONTEXT Context;

    RtlZeroMemory(&Context, sizeof(Context));
    RtlCaptureContext(&Context);
    if (NcStop)
        return 1;
    NcStop = 1;
    Context.Rip = (ULONG64)(ULONG_PTR)Parameter;
    NtContinue(&Context, FALSE);
    return 2;
}

static DWORD WINAPI NcWaitThread(PVOID Parameter)
{
    SetEvent(NcReady);
    WaitForSingleObject(NcGo, INFINITE);
    return 3;
}

static DWORD WINAPI NcSpinThread(PVOID Parameter)
{
    SetEvent(NcReady);
    while (!NcStop)
        YieldProcessor();
    return 4;
}

static HANDLE NcStart(LPTHREAD_START_ROUTINE Routine, PVOID Parameter)
{
    DWORD Id;
    HANDLE Thread;

    NcFaults = 0;
    NcCode = 0;
    NcStop = 0;
    NcFaultCs = 0;
    ResetEvent(NcGo);
    ResetEvent(NcReady);
    Thread = CreateThread(NULL, 0, Routine, Parameter, CREATE_SUSPENDED, &Id);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        return NULL;
    NcTargetId = Id;
    ResumeThread(Thread);
    return Thread;
}

static VOID NcFinish(HANDLE Thread, PCSTR Part, USHORT ExpectCs)
{
    DWORD Wait, ExitCode = 0;

    Wait = WaitForSingleObject(Thread, 10000);
    ok(Wait == WAIT_OBJECT_0, "%s: the thread did not end (%lu)\n", Part, Wait);
    if (Wait != WAIT_OBJECT_0)
    {
        TerminateThread(Thread, 0);
        WaitForSingleObject(Thread, 5000);
    }
    GetExitCodeThread(Thread, &ExitCode);
    ok(ExitCode == NC_DONE, "%s: exit code %lx, expected the handler's exit\n", Part, ExitCode);
    ok(NcFaults == 1, "%s: %ld exceptions in the thread, expected 1\n", Part, NcFaults);
    ok(NcCode == (LONG)STATUS_ACCESS_VIOLATION, "%s: exception %lx, expected an access violation\n", Part, (ULONG)NcCode);
    ok(NcFaultCs == ExpectCs, "%s: code selector %x at the exception, expected %x\n", Part, NcFaultCs, ExpectCs);
    CloseHandle(Thread);
    NcTargetId = 0;
}

/* Parts 1 and 5: NtContinue */
static VOID NcPartContinue(ULONG64 Rip, PCSTR Part)
{
    HANDLE Thread = NcStart(NcContinueThread, (PVOID)(ULONG_PTR)Rip);
    if (Thread)
        NcFinish(Thread, Part, 0x33);
}

/* Parts 2, 3 and 4: a context written into a suspended thread */
static VOID NcPartSet(LPTHREAD_START_ROUTINE Routine, ULONG64 Rip, USHORT Cs, PCSTR Part)
{
    CONTEXT Context;
    HANDLE Thread = NcStart(Routine, NULL);

    if (!Thread)
        return;
    ok(WaitForSingleObject(NcReady, 10000) == WAIT_OBJECT_0, "%s: the thread did not start\n", Part);
    Sleep(200);
    ok(SuspendThread(Thread) != (DWORD)-1, "%s: SuspendThread failed: %lu\n", Part, GetLastError());
    RtlZeroMemory(&Context, sizeof(Context));
    Context.ContextFlags = CONTEXT_CONTROL;
    ok(GetThreadContext(Thread, &Context), "%s: GetThreadContext failed: %lu\n", Part, GetLastError());
    Context.Rip = Rip;
    Context.SegCs = Cs;
    ok(SetThreadContext(Thread, &Context), "%s: SetThreadContext failed: %lu\n", Part, GetLastError());
    ResumeThread(Thread);
    SetEvent(NcGo);
    NcFinish(Thread, Part, Cs);
    NcStop = 1;
}

START_TEST(NonCanonicalContext)
{
    PVOID Handler;
    ULONG Part = 0;
    CHAR Buffer[16];

    if (GetEnvironmentVariableA("NCCTX_PART", Buffer, sizeof(Buffer)) && Buffer[0] >= '1' && Buffer[0] <= '5')
        Part = Buffer[0] - '0';

    NcGo = CreateEventW(NULL, TRUE, FALSE, NULL);
    NcReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    Handler = AddVectoredExceptionHandler(1, NcHandler);
    ok(NcGo && NcReady && Handler, "setup failed\n");
    if (!NcGo || !NcReady || !Handler)
        return;

    if (!Part || Part == 1)
        NcPartContinue(NC_NONCANONICAL, "NtContinue, non-canonical");
    if (!Part || Part == 2)
        NcPartSet(NcWaitThread, NC_NONCANONICAL, 0x33, "system call return, non-canonical");
    if (!Part || Part == 3)
        NcPartSet(NcSpinThread, NC_NONCANONICAL, 0x33, "interrupt return, non-canonical");
    if (!Part || Part == 4)
        NcPartSet(NcSpinThread, NC_COMPAT_HIGH, 0x23, "interrupt return, compatibility mode above 4 GB");
    if (!Part || Part == 5)
        NcPartContinue(NC_KERNELHALF, "NtContinue, kernel half");

    RemoveVectoredExceptionHandler(Handler);
    CloseHandle(NcGo);
    CloseHandle(NcReady);
}

#else

START_TEST(NonCanonicalContext)
{
    skip("64-bit code only\n");
}

#endif
