/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     KeApcLost test, user-mode part: requests to a thread that runs user code only take effect while
 *              other threads free virtual memory
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * A thread that signals an event (one system call) and then runs only user code gets a request from another
 * thread, while further threads of the process allocate, touch and free memory in a loop:
 * - kill: TerminateThread; the thread must end. The termination is a kernel APC that makes a user APC pending;
 *   when the kernel APC runs while the thread leaves its system call, the thread must still get the user APC
 *   before it runs user code again.
 * - suspend: SuspendThread; the thread must stop running.
 * - context: GetThreadContext, which needs the thread to run a kernel APC; the call must return.
 * - exception: TerminateThread of a thread that executes an invalid instruction in a loop and resumes from a vectored
 *   handler without a system call; the termination's kernel APC then mostly runs while the exception is dispatched,
 *   and the return from the exception must deliver the user APC it makes pending.
 * Every request must take effect within 5 s. When one does not, the driver reports the APC state of the thread
 * and the request state of every processor, then queues a kernel APC without a routine of its own to the thread
 * (it only asks for an APC interrupt), so that the test can go on, and the test fails.
 * KEAPCLOST=<requests>,<noise threads>,<seconds>[,<mode: 0 kill, 1 suspend, 2 context, 3 exception>] in the
 * environment sets the run; the default is 20000 kills with 2 noise threads in at most 20 s, then 5000 kills in the
 * exception mode in at most 10 s.
 */

#include <kmt_test.h>
#include "KeApcLost.h"

#define WAIT_MS 5000

static const char *LostRequest = "";
static volatile LONG NoiseStop;
static volatile ULONG SpinCount;
static HANDLE Started;

static
DWORD
WINAPI
Noise(LPVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    while (!NoiseStop)
    {
        char *m = VirtualAlloc(NULL, 0x40000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (m)
        {
            m[0] = 1;
            m[0x3f000] = 1;
            VirtualFree(m, 0, MEM_RELEASE);
        }
    }
    return 0;
}

static
DWORD
WINAPI
Spinner(LPVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    SetEvent(Started);
    for (;;)
        SpinCount++;
    return 0;
}

#ifdef __GNUC__
#define HAVE_FAULTER
/* Where the vectored handler resumes the thread that executes invalid instructions; one such thread at a time */
static void *ResumePoint[5];

static
LONG
CALLBACK
InvalidInstructionHandler(PEXCEPTION_POINTERS Exception)
{
    if (Exception->ExceptionRecord->ExceptionCode != STATUS_ILLEGAL_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
    /* Back to the loop without a system call (returning EXCEPTION_CONTINUE_EXECUTION would make NtContinue) */
    __builtin_longjmp(ResumePoint, 1);
}

static
DECLSPEC_NOINLINE
DWORD
WINAPI
Faulter(LPVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    SetEvent(Started);
    __builtin_setjmp(ResumePoint);
    SpinCount++;
    __asm__ __volatile__("ud2");
    return 0;
}
#endif

static
DWORD
WINAPI
ContextGetter(LPVOID Context)
{
    CONTEXT ThreadContext;

    ThreadContext.ContextFlags = CONTEXT_CONTROL;
    return GetThreadContext((HANDLE)Context, &ThreadContext) ? 0 : GetLastError();
}

static
VOID
Report(DWORD ThreadId)
{
    KEAPCLOST_STATE State;
    DWORD Length = sizeof(State), Error;
    ULONG i;

    *(PULONG)&State = ThreadId;
    Error = KmtSendBufferToDriver(IOCTL_KEAPCLOST_STATE, &State, sizeof(ULONG), &Length);
    if (Error || !State.Found)
    {
        trace("no state (%lu)\n", Error);
        return;
    }
    trace("thread %lu state %lu next %lu kapc-pending %lu uapc-pending %lu kapc-in-progress %lu klist-empty %lu "
          "ulist-empty %lu kdisable %ld sdisable %ld waitirql %lu switches %lu\n", ThreadId, State.State,
          State.NextProcessor, State.KernelApcPending, State.UserApcPending, State.KernelApcInProgress,
          State.KernelListEmpty, State.UserListEmpty, State.KernelApcDisable, State.SpecialApcDisable, State.WaitIrql,
          State.ContextSwitches);
    for (i = 0; i < State.Cpus && i < KEAPCLOST_MAX_CPUS; i++)
    {
        PKEAPCLOST_CPU Cpu = &State.Cpu[i];
        trace("cpu %lu runs-thread %lu ipi-summary 0x%lx apic %lu tpr 0x%lx irr 0x%08lx/0x%08lx/0x%08lx "
              "isr 0x%08lx/0x%08lx/0x%08lx\n", Cpu->Number, Cpu->RunsThread, Cpu->IpiSummary, Cpu->ApicMode,
              Cpu->Tpr, Cpu->Irr0, Cpu->Irr1, Cpu->Irr7, Cpu->Isr0, Cpu->Isr1, Cpu->Isr7);
    }
}

/* The thread did not take the request in time: report, let an APC interrupt reach it, tell whether that helped */
static
VOID
Lost(HANDLE Thread, DWORD ThreadId, const char *Request)
{
    DWORD Error, Length = 0;

    UNREFERENCED_PARAMETER(Thread);
    LostRequest = Request;
    Report(ThreadId);
    Error = KmtSendBufferToDriver(IOCTL_KEAPCLOST_POKE, &ThreadId, sizeof(ThreadId), &Length);
    trace("%s: an APC interrupt asked for (%lu)\n", Request, Error);
}

/* One request; FALSE when it did not take effect within WAIT_MS */
static
BOOLEAN
Request(ULONG Mode, HANDLE Thread, DWORD ThreadId)
{
    ULONG Before;
    DWORD Wait, Start;
    HANDLE Getter;

    switch (Mode)
    {
        case 1:
            if (SuspendThread(Thread) == (DWORD)-1)
                return TRUE;
            /* it stops: the counter it increments stands still */
            Start = GetTickCount();
            do
            {
                Before = SpinCount;
                Sleep(10);
            } while (SpinCount != Before && GetTickCount() - Start < WAIT_MS);
            if (SpinCount != Before)
            {
                Lost(Thread, ThreadId, "suspend");
                return FALSE;
            }
            ResumeThread(Thread);
            break;

        case 2:
            Getter = CreateThread(NULL, 0, ContextGetter, Thread, 0, NULL);
            if (!Getter)
                return TRUE;
            Wait = WaitForSingleObject(Getter, WAIT_MS);
            if (Wait != WAIT_OBJECT_0)
            {
                Lost(Thread, ThreadId, "context");
                WaitForSingleObject(Getter, WAIT_MS);
            }
            CloseHandle(Getter);
            if (Wait != WAIT_OBJECT_0)
                return FALSE;
            break;
    }

    /* every mode ends the thread */
    while (WaitForSingleObject(Thread, 0) == WAIT_TIMEOUT && !TerminateThread(Thread, 1))
        ;
    if (WaitForSingleObject(Thread, WAIT_MS) != WAIT_OBJECT_0)
    {
        Lost(Thread, ThreadId, "kill");
        if (WaitForSingleObject(Thread, WAIT_MS) == WAIT_OBJECT_0)
            trace("kill: the thread ended after the APC interrupt\n");
        return FALSE;
    }
    return TRUE;
}

static
VOID
RunRequests(ULONG Mode, ULONG Requests, ULONG Noises, ULONG Seconds)
{
    static const char *ModeNames[] = { "kill", "suspend", "context", "exception" };
    LPTHREAD_START_ROUTINE Victim = Spinner;
    HANDLE NoiseThreads[16], Thread;
    PVOID Handler = NULL;
    DWORD Error, ThreadId, Start;
    ULONG i, Done = 0;
    BOOLEAN Ok = TRUE;

    if (Noises > RTL_NUMBER_OF(NoiseThreads))
        Noises = RTL_NUMBER_OF(NoiseThreads);
    if (Mode == 3)
    {
#ifdef HAVE_FAULTER
        Victim = Faulter;
        Handler = AddVectoredExceptionHandler(1, InvalidInstructionHandler);
        ok(Handler != NULL, "AddVectoredExceptionHandler failed with %lu\n", GetLastError());
        if (!Handler)
            return;
#else
        skip(0, "no exception mode in this build\n");
        return;
#endif
    }

    LostRequest = "";
    NoiseStop = 0;
    for (i = 0; i < Noises; i++)
        NoiseThreads[i] = CreateThread(NULL, 0, Noise, NULL, 0, NULL);

    Start = GetTickCount();
    for (i = 0; Ok && i < Requests && GetTickCount() - Start < Seconds * 1000; i++)
    {
        /* A small stack: a thread ended by TerminateThread keeps its stack here (a known difference from
           Windows), and a 32-bit process would run out of address space after about a thousand of them */
        Thread = CreateThread(NULL, 0x10000, Victim, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, &ThreadId);
        if (!Thread)
        {
            Error = GetLastError();
            if (Error == ERROR_NOT_ENOUGH_MEMORY)
                trace("the address space is used up after %lu threads\n", Done);
            else
                ok(0, "CreateThread failed with %lu\n", Error);
            break;
        }
        WaitForSingleObject(Started, INFINITE);
        Ok = Request(Mode == 3 ? 0 : Mode, Thread, ThreadId);
        if (Ok)
            Done++;
        CloseHandle(Thread);
    }
    ok(Ok, "%s run: %s of a thread in user code did not take effect within %u ms (after %lu)\n", ModeNames[Mode],
       LostRequest, WAIT_MS, Done);
    trace("%s: %lu in %lu ms, %lu noise threads\n", ModeNames[Mode], Done, GetTickCount() - Start, Noises);

    NoiseStop = 1;
    for (i = 0; i < Noises; i++)
    {
        if (NoiseThreads[i])
        {
            WaitForSingleObject(NoiseThreads[i], 10000);
            CloseHandle(NoiseThreads[i]);
        }
    }
    if (Handler)
        RemoveVectoredExceptionHandler(Handler);
}

START_TEST(KeApcLost)
{
    char Config[64];
    ULONG Requests = 20000, Noises = 2, Seconds = 30, Mode = 0;
    DWORD Error;

    Error = KmtLoadAndOpenDriver(L"KeApcLost", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
        return;
    Started = CreateEventW(NULL, FALSE, FALSE, NULL);

    if (GetEnvironmentVariableA("KEAPCLOST", Config, sizeof(Config)))
    {
        sscanf(Config, "%lu,%lu,%lu,%lu", &Requests, &Noises, &Seconds, &Mode);
        if (Mode > 3)
            Mode = 0;
        RunRequests(Mode, Requests, Noises, Seconds);
    }
    else
    {
        /* The default: kills of a thread that left a system call, then of one that returns from exceptions */
        RunRequests(0, 20000, 2, 20);
        RunRequests(3, 5000, 2, 10);
    }

    CloseHandle(Started);
    KmtCloseDriver();
    KmtUnloadDriver();
}
