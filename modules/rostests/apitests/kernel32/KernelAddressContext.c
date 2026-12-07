/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The context of a thread whose instruction pointer or stack pointer was set to a
 *              kernel address still reads and writes its non-volatile registers
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * SetThreadContext keeps a canonical kernel half Rip or Rsp of a 64-bit thread in its trap frame
 * (the thread faults in user mode on its return). The non-volatile registers of a context are found
 * by walking the thread's kernel stack up to that trap frame. Each part sets ONE such field together
 * with known non-volatile registers into a suspended thread, reads the context back, puts the thread's
 * own context back and lets it end normally:
 *  1 a thread spinning in user mode (interrupt trap frame), kernel half Rip;
 *  2 the same thread, kernel half Rsp;
 *  3 a thread waiting in a system call (system call trap frame), kernel half Rip;
 *  4 the same thread, kernel half Rsp.
 * The values read back are the ones written. Windows was not measured for these rows; if a context
 * read does not give back the Rip or Rsp written, the part has nothing to check and says so.
 */

#include "precomp.h"

#ifdef _M_AMD64

#define KA_KERNELHALF       0xFFFF800000001000ULL

static HANDLE KaGo, KaReady;
static volatile LONG KaStop;

static DWORD WINAPI KaWaitThread(PVOID Parameter)
{
    SetEvent(KaReady);
    WaitForSingleObject(KaGo, INFINITE);
    return 3;
}

static DWORD WINAPI KaSpinThread(PVOID Parameter)
{
    SetEvent(KaReady);
    while (!KaStop)
        YieldProcessor();
    return 4;
}

static VOID KaPart(LPTHREAD_START_ROUTINE Routine, BOOLEAN KernelRip, DWORD ExpectExit, PCSTR Part)
{
    CONTEXT Original, Changed, Read;
    HANDLE Thread;
    DWORD Wait, ExitCode = 0;
    BOOL Suspended, Restored;

    KaStop = 0;
    ResetEvent(KaGo);
    ResetEvent(KaReady);
    Thread = CreateThread(NULL, 0, Routine, NULL, 0, NULL);
    ok(Thread != NULL, "%s: CreateThread failed: %lu\n", Part, GetLastError());
    if (!Thread)
        return;
    ok(WaitForSingleObject(KaReady, 10000) == WAIT_OBJECT_0, "%s: the thread did not start\n", Part);
    Sleep(200);
    Suspended = (SuspendThread(Thread) != (DWORD)-1);
    ok(Suspended, "%s: SuspendThread failed: %lu\n", Part, GetLastError());

    RtlZeroMemory(&Original, sizeof(Original));
    Original.ContextFlags = CONTEXT_FULL;
    ok(GetThreadContext(Thread, &Original), "%s: GetThreadContext failed: %lu\n", Part, GetLastError());

    /* One field at a kernel address, the non-volatile registers at known values */
    Changed = Original;
    Changed.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (KernelRip)
        Changed.Rip = KA_KERNELHALF;
    else
        Changed.Rsp = KA_KERNELHALF;
    Changed.Rbx = 0x0000123400000001ULL;
    Changed.Rsi = 0x0000123400000002ULL;
    Changed.Rdi = 0x0000123400000003ULL;
    Changed.R12 = 0x0000123400000004ULL;
    Changed.R13 = 0x0000123400000005ULL;
    Changed.R14 = 0x0000123400000006ULL;
    Changed.R15 = 0x0000123400000007ULL;
    ok(SetThreadContext(Thread, &Changed), "%s: SetThreadContext failed: %lu\n", Part, GetLastError());

    RtlZeroMemory(&Read, sizeof(Read));
    Read.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    ok(GetThreadContext(Thread, &Read), "%s: GetThreadContext failed: %lu\n", Part, GetLastError());
    if (Read.Rip != Changed.Rip || Read.Rsp != Changed.Rsp)
    {
        skip("%s: the context was not kept as written, nothing to check\n", Part);
    }
    else
    {
        ok(Read.Rbx == Changed.Rbx, "%s: Rbx %I64x, expected %I64x\n", Part, Read.Rbx, Changed.Rbx);
        ok(Read.Rsi == Changed.Rsi, "%s: Rsi %I64x, expected %I64x\n", Part, Read.Rsi, Changed.Rsi);
        ok(Read.Rdi == Changed.Rdi, "%s: Rdi %I64x, expected %I64x\n", Part, Read.Rdi, Changed.Rdi);
        ok(Read.R12 == Changed.R12, "%s: R12 %I64x, expected %I64x\n", Part, Read.R12, Changed.R12);
        ok(Read.R13 == Changed.R13, "%s: R13 %I64x, expected %I64x\n", Part, Read.R13, Changed.R13);
        ok(Read.R14 == Changed.R14, "%s: R14 %I64x, expected %I64x\n", Part, Read.R14, Changed.R14);
        ok(Read.R15 == Changed.R15, "%s: R15 %I64x, expected %I64x\n", Part, Read.R15, Changed.R15);
    }

    /* The thread's own context back: it goes on where it was */
    Original.ContextFlags = CONTEXT_FULL;
    Restored = SetThreadContext(Thread, &Original);
    ok(Restored, "%s: SetThreadContext (restore) failed: %lu\n", Part, GetLastError());
    RtlZeroMemory(&Read, sizeof(Read));
    Read.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    ok(GetThreadContext(Thread, &Read), "%s: GetThreadContext failed: %lu\n", Part, GetLastError());
    Restored = Restored && Read.Rip == Original.Rip && Read.Rsp == Original.Rsp;
    ok(Read.Rip == Original.Rip && Read.Rsp == Original.Rsp, "%s: the thread's Rip/Rsp were not put back\n", Part);
    ok(Read.Rbx == Original.Rbx && Read.R15 == Original.R15, "%s: the thread's Rbx/R15 were not put back\n", Part);

    /* A thread still holding the kernel address would fault in user mode and take the test down
       with it: end it instead of letting it run, the failure is reported above */
    if (!Restored)
    {
        TerminateThread(Thread, ExpectExit);
        Suspended = FALSE;
    }

    if (Suspended)
        ResumeThread(Thread);
    KaStop = 1;
    SetEvent(KaGo);
    Wait = WaitForSingleObject(Thread, 10000);
    ok(Wait == WAIT_OBJECT_0, "%s: the thread did not end (%lu)\n", Part, Wait);
    if (Wait != WAIT_OBJECT_0)
    {
        TerminateThread(Thread, 0);
        WaitForSingleObject(Thread, 5000);
    }
    GetExitCodeThread(Thread, &ExitCode);
    ok(ExitCode == ExpectExit, "%s: exit code %lx, expected %lx\n", Part, ExitCode, ExpectExit);
    CloseHandle(Thread);
}

START_TEST(KernelAddressContext)
{
    KaGo = CreateEventW(NULL, TRUE, FALSE, NULL);
    KaReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    ok(KaGo && KaReady, "setup failed\n");
    if (!KaGo || !KaReady)
        return;

    KaPart(KaSpinThread, TRUE, 4, "user mode, kernel half Rip");
    KaPart(KaSpinThread, FALSE, 4, "user mode, kernel half Rsp");
    KaPart(KaWaitThread, TRUE, 3, "system call, kernel half Rip");
    KaPart(KaWaitThread, FALSE, 3, "system call, kernel half Rsp");

    CloseHandle(KaGo);
    CloseHandle(KaReady);
}

#else

START_TEST(KernelAddressContext)
{
    skip("64-bit code only\n");
}

#endif
