/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The context of a thread that raises hardware exceptions in a loop, read and written while
 *              it is suspended: a write is never lost and the thread never runs on a half written frame
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A thread writes to address 0x10 in a loop; a vectored handler skips the instruction. The test
 * suspends it, reads its context and, when the thread is at the faulting instruction, moves it to a
 * stub that counts and goes on after the instruction. Every write that succeeded must run the stub
 * once, every read in the loop must show the loop's registers, and the thread must stop when asked.
 * Under WoW64 a read in the 64-bit part of the exception dispatch can fail with ERROR_RETRY; those
 * rounds are counted, not checked. EXCCTX_ROUNDS sets the number of rounds (default 100000);
 * EXCCTX_BENCH=N only measures N handled exceptions of one thread.
 */

#include "precomp.h"

#if (defined(_M_IX86) || defined(_M_AMD64)) && defined(__GNUC__)

typedef struct
{
    volatile LONG Stop;         /* 0 */
    volatile LONG Loops;        /* 4 */
    volatile LONG Faults;       /* 8 */
    volatile LONG StubRuns;     /* 12 */
    volatile LONG Stale;        /* 16: faults delivered after a write had moved the thread to the stub */
    volatile ULONG_PTR OddAddress, OddIp;
} EXCCTX_SHARED;

#define EXCCTX_MAGIC 0x3c5a7e11

ULONG_PTR __cdecl ExcCtxLoop(EXCCTX_SHARED *Shared);
extern const UCHAR ExcCtxFault[], ExcCtxAfter[], ExcCtxStub[], ExcCtxEnd[];

#ifdef _M_IX86
__asm__(
    ".text\n"
    ".globl _ExcCtxLoop\n"
    "_ExcCtxLoop:\n"
    "    pushl %ebx\n"
    "    pushl %esi\n"
    "    pushl %edi\n"
    "    pushl %ebp\n"
    "    movl 20(%esp), %esi\n"
    "    movl $0x3c5a7e11, %ebx\n"
    "1:\n"
    "    cmpl $0, (%esi)\n"
    "    jne 9f\n"
    "    lock incl 4(%esi)\n"
    ".globl _ExcCtxFault\n"
    "_ExcCtxFault:\n"
    "    movl %eax, 0x10\n"
    ".globl _ExcCtxAfter\n"
    "_ExcCtxAfter:\n"
    "    jmp 1b\n"
    "9:\n"
    "    movl %ebx, %eax\n"
    "    popl %ebp\n"
    "    popl %edi\n"
    "    popl %esi\n"
    "    popl %ebx\n"
    "    ret\n"
    ".globl _ExcCtxStub\n"
    "_ExcCtxStub:\n"
    "    lock incl 12(%esi)\n"
    "    jmp _ExcCtxAfter\n"
    ".globl _ExcCtxEnd\n"
    "_ExcCtxEnd:\n"
    "    ret\n");
#define CTX_IP(Context) ((Context)->Eip)
#define CTX_SHARED(Context) ((Context)->Esi)
#define CTX_MAGIC(Context) ((Context)->Ebx)
#else
__asm__(
    ".text\n"
    ".globl ExcCtxLoop\n"
    "ExcCtxLoop:\n"
    "    pushq %rbx\n"
    "    pushq %rsi\n"
    "    movq %rcx, %rsi\n"
    "    movl $0x3c5a7e11, %ebx\n"
    "1:\n"
    "    cmpl $0, (%rsi)\n"
    "    jne 9f\n"
    "    lock incl 4(%rsi)\n"
    ".globl ExcCtxFault\n"
    "ExcCtxFault:\n"
    "    movl %eax, 0x10\n"
    ".globl ExcCtxAfter\n"
    "ExcCtxAfter:\n"
    "    jmp 1b\n"
    "9:\n"
    "    movq %rbx, %rax\n"
    "    popq %rsi\n"
    "    popq %rbx\n"
    "    ret\n"
    ".globl ExcCtxStub\n"
    "ExcCtxStub:\n"
    "    lock incl 12(%rsi)\n"
    "    jmp ExcCtxAfter\n"
    ".globl ExcCtxEnd\n"
    "ExcCtxEnd:\n"
    "    ret\n");
#define CTX_IP(Context) ((Context)->Rip)
#define CTX_SHARED(Context) ((Context)->Rsi)
#define CTX_MAGIC(Context) ((Context)->Rbx)
#endif

static EXCCTX_SHARED *ExcCtxShared;

static LONG WINAPI ExcCtxHandler(PEXCEPTION_POINTERS Pointers)
{
    PVOID Address = Pointers->ExceptionRecord->ExceptionAddress;
    ULONG_PTR Ip = CTX_IP(Pointers->ContextRecord);

    if (Pointers->ExceptionRecord->ExceptionCode != STATUS_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    if ((Address == (PVOID)ExcCtxFault || Address == (PVOID)ExcCtxStub) && Ip != (ULONG_PTR)Address &&
        !ExcCtxShared->OddIp)
    {
        /* The record and the context disagree: note the first such fault */
        ExcCtxShared->OddAddress = (ULONG_PTR)Address;
        ExcCtxShared->OddIp = Ip;
    }
    if (Address == (PVOID)ExcCtxFault && Ip == (ULONG_PTR)ExcCtxFault)
    {
        CTX_IP(Pointers->ContextRecord) = (ULONG_PTR)ExcCtxAfter;
        InterlockedIncrement(&ExcCtxShared->Faults);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    /* The thread had faulted, and the kernel had not dispatched the fault yet (it was resolving the page
     * fault), when a write moved it to the stub: the fault comes with the moved context. Go on at the stub,
     * where the write put the thread. Whether Windows dispatches such a fault: verify on the reference. */
    if ((Address == (PVOID)ExcCtxFault || Address == (PVOID)ExcCtxStub) && Ip == (ULONG_PTR)ExcCtxStub)
    {
        InterlockedIncrement(&ExcCtxShared->Stale);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI ExcCtxVictim(PVOID Parameter)
{
    return (DWORD)ExcCtxLoop(Parameter);
}

static ULONG EnvNumber(PCSTR Name, ULONG Default)
{
    char Text[32];
    if (GetEnvironmentVariableA(Name, Text, sizeof(Text)) && Text[0]) return strtoul(Text, NULL, 0);
    return Default;
}

static void Bench(ULONG Count)
{
    LARGE_INTEGER Start, End, Frequency;
    HANDLE Thread;
    LONG Target;

    ExcCtxShared->Faults = 0;
    Target = (LONG)Count;
    QueryPerformanceFrequency(&Frequency);
    QueryPerformanceCounter(&Start);
    Thread = CreateThread(NULL, 0, ExcCtxVictim, ExcCtxShared, 0, NULL);
    ok(Thread != NULL, "CreateThread failed %lu\n", GetLastError());
    if (!Thread) return;
    while (ExcCtxShared->Faults < Target) Sleep(1);
    QueryPerformanceCounter(&End);
    ExcCtxShared->Stop = 1;
    WaitForSingleObject(Thread, INFINITE);
    CloseHandle(Thread);
    trace("EXCCTX-BENCH exceptions=%ld ms=%lu\n", ExcCtxShared->Faults,
          (ULONG)((End.QuadPart - Start.QuadPart) * 1000 / Frequency.QuadPart));
}

START_TEST(ExceptionDispatchContext)
{
    HANDLE Thread;
    PVOID Handler;
    CONTEXT Context;
    ULONG Rounds, i, BenchCount, Sets = 0, AtFault = 0, GetFail = 0, Retry = 0, SetFail = 0, Mixed = 0, Waits;
    ULONG_PTR FirstMixedIp = 0, FirstMixedShared = 0, FirstMixedMagic = 0;
    DWORD Wait, LastError = 0, ExitCode = 0;
    BOOL Wow64 = FALSE;
    LONG Loops;

    ExcCtxShared = VirtualAlloc(NULL, sizeof(*ExcCtxShared), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(ExcCtxShared != NULL, "VirtualAlloc failed %lu\n", GetLastError());
    if (!ExcCtxShared) return;
    IsWow64Process(GetCurrentProcess(), &Wow64);
    Handler = AddVectoredExceptionHandler(1, ExcCtxHandler);
    ok(Handler != NULL, "AddVectoredExceptionHandler failed\n");
    if (!Handler) return;

    BenchCount = EnvNumber("EXCCTX_BENCH", 0);
    if (BenchCount)
    {
        Bench(BenchCount);
        RemoveVectoredExceptionHandler(Handler);
        VirtualFree(ExcCtxShared, 0, MEM_RELEASE);
        return;
    }
    Rounds = EnvNumber("EXCCTX_ROUNDS", 100000);

    Thread = CreateThread(NULL, 0, ExcCtxVictim, ExcCtxShared, 0, NULL);
    ok(Thread != NULL, "CreateThread failed %lu\n", GetLastError());
    if (!Thread) goto Done;
    for (Waits = 0; ExcCtxShared->Faults < 100 && Waits < 1000; ++Waits) Sleep(10);
    ok(ExcCtxShared->Faults >= 100, "the thread raises no exceptions (%ld)\n", ExcCtxShared->Faults);

    for (i = 0; i < Rounds && ExcCtxShared->Faults >= 100; ++i)
    {
        if (SuspendThread(Thread) == (DWORD)-1)
        {
            ok(0, "SuspendThread failed %lu\n", GetLastError());
            break;
        }
        ZeroMemory(&Context, sizeof(Context));
        Context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        if (!GetThreadContext(Thread, &Context))
        {
            LastError = GetLastError();
            if (LastError == ERROR_RETRY) ++Retry;
            else ++GetFail;
            ResumeThread(Thread);
            continue;
        }
        /* In the loop the registers are the loop's */
        if (CTX_IP(&Context) >= (ULONG_PTR)ExcCtxLoop && CTX_IP(&Context) < (ULONG_PTR)ExcCtxEnd &&
            (CTX_SHARED(&Context) != (ULONG_PTR)ExcCtxShared || (ULONG)CTX_MAGIC(&Context) != EXCCTX_MAGIC))
        {
            if (!Mixed++)
            {
                FirstMixedIp = CTX_IP(&Context);
                FirstMixedShared = CTX_SHARED(&Context);
                FirstMixedMagic = CTX_MAGIC(&Context);
            }
        }
        if (CTX_IP(&Context) == (ULONG_PTR)ExcCtxFault)
        {
            ++AtFault;
            CTX_IP(&Context) = (ULONG_PTR)ExcCtxStub;
            if (SetThreadContext(Thread, &Context)) ++Sets;
            else
            {
                LastError = GetLastError();
                if (LastError == ERROR_RETRY) ++Retry;
                else ++SetFail;
            }
        }
        ResumeThread(Thread);
    }

    /* The thread must go on and stop when asked */
    Loops = ExcCtxShared->Loops;
    Sleep(100);
    ok(ExcCtxShared->Loops != Loops, "the thread does not run any more (%ld loops)\n", Loops);
    ExcCtxShared->Stop = 1;
    Wait = WaitForSingleObject(Thread, 10000);
    ok(Wait == WAIT_OBJECT_0, "the thread did not stop (%lu)\n", Wait);
    if (Wait == WAIT_OBJECT_0)
    {
        GetExitCodeThread(Thread, &ExitCode);
        ok(ExitCode == EXCCTX_MAGIC, "the thread ended with %08lx\n", ExitCode);
        ok(ExcCtxShared->StubRuns == (LONG)Sets, "%lu writes moved the thread to the stub, it ran %ld times\n",
           Sets, ExcCtxShared->StubRuns);
    }
    else TerminateThread(Thread, 0);
    CloseHandle(Thread);

    ok(GetFail == 0, "%lu of %lu reads failed, last error %lu\n", GetFail, Rounds, LastError);
    ok(SetFail == 0, "%lu writes failed, last error %lu\n", SetFail, LastError);
    if (!Wow64) ok(Retry == 0, "%lu requests failed with ERROR_RETRY\n", Retry);
    ok(Mixed == 0, "%lu reads in the loop showed other registers: first IP %p, ESI/RSI %p, EBX/RBX %p\n",
       Mixed, (PVOID)FirstMixedIp, (PVOID)FirstMixedShared, (PVOID)FirstMixedMagic);
    trace("%lu rounds, %lu at the faulting instruction, %lu moved, %lu ERROR_RETRY, %ld exceptions, %ld stub runs, "
          "%ld faults delivered after the move\n", Rounds, AtFault, Sets, Retry, ExcCtxShared->Faults,
          ExcCtxShared->StubRuns, ExcCtxShared->Stale);
    if (ExcCtxShared->OddIp)
        trace("a fault at %p came with the instruction pointer %p\n", (PVOID)ExcCtxShared->OddAddress,
              (PVOID)ExcCtxShared->OddIp);
Done:
    RemoveVectoredExceptionHandler(Handler);
    VirtualFree(ExcCtxShared, 0, MEM_RELEASE);
}

#else

START_TEST(ExceptionDispatchContext)
{
    skip("The test is for x86 and x64 threads (built with GCC)\n");
}

#endif
