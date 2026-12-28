/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The context of a suspended 32-bit thread that makes system calls in a loop can
 *              always be read and written, and the thread resumes with what was read or written
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A thread calls a system call through the i386 ntdll stub in a loop and keeps a value in EBX,
 * its complement in EDI and the value again in the low dword of XMM7; after every call it checks
 * that the call succeeded and that the three registers agree. The test suspends it, reads its
 * context (it must succeed and show the value), resumes it, and on some rounds writes a new value
 * or writes back what it read. The thread accepts a new value only when the test announced it.
 * Two services: NtQueryPerformanceCounter and NtQueryTimerResolution (under WoW64 the first is
 * passed through, the second translated, and the layer saves the x87/SSE registers for it).
 *
 * Then the transitions of the WoW64 layer around them (an alertable wait that runs user APCs, a
 * handled exception before each call, a window message sent by the kernel, so a user mode
 * callback): a read or a write of the suspended thread never fails there either and never shows
 * or leaves other values than the thread holds; where the read shows the thread's own registers
 * (in its loop outside the checks, or in the system call stub it calls) a write gives them a new
 * value, which the thread must see exactly once. Each delivery runs once (handler runs = faults,
 * APC runs <= APCs queued). A read of the same thread while it runs (not suspended) never fails.
 * Under WoW64 the test also changes the
 * description of the layer's code the kernel uses (WOW64_LAYER_CODE, a pointer in the thread's CPU
 * area) to ones that are wrong in each way it can be: the kernel must refuse (ERROR_RETRY), never
 * give or set another context. A debugger then attaches to a child in a system call loop and
 * single-steps it.
 * SYSCTX_LOOPS sets the number of rounds per service (default 100000); SYSCTX_BENCH=N only
 * measures N calls of each service.
 */

#include "precomp.h"
#include <wingdi.h>
#include <winuser.h>

#if defined(_M_IX86) && defined(__GNUC__)

/* user32 is loaded only by the row that needs a window: the module does not import it */
static LRESULT (WINAPI *pDefWindowProcW)(HWND, UINT, WPARAM, LPARAM);
static HWND (WINAPI *pCreateWindowExW)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
static BOOL (WINAPI *pDestroyWindow)(HWND);
static ATOM (WINAPI *pRegisterClassW)(const WNDCLASSW *);
static BOOL (WINAPI *pUnregisterClassW)(LPCWSTR, HINSTANCE);

static BOOL LoadUser32(void)
{
    HMODULE User32 = LoadLibraryW(L"user32.dll");

    if (!User32) return FALSE;
    pDefWindowProcW = (PVOID)GetProcAddress(User32, "DefWindowProcW");
    pCreateWindowExW = (PVOID)GetProcAddress(User32, "CreateWindowExW");
    pDestroyWindow = (PVOID)GetProcAddress(User32, "DestroyWindow");
    pRegisterClassW = (PVOID)GetProcAddress(User32, "RegisterClassW");
    pUnregisterClassW = (PVOID)GetProcAddress(User32, "UnregisterClassW");
    return pDefWindowProcW && pCreateWindowExW && pDestroyWindow && pRegisterClassW && pUnregisterClassW;
}

typedef struct
{
    volatile LONG Stop;         /* 0 */
    volatile ULONG Value;       /* 4: the value the thread holds */
    volatile ULONG Requested;   /* 8: the value the test is writing */
    volatile LONG Errors;       /* 12 */
    volatile ULONG BadValue;    /* 16 */
    volatile ULONG BadStatus;   /* 20 */
    volatile LONG Loops;        /* 24 */
    PVOID Service;              /* 28 */
    ULONG Kind;                 /* 32: see SYSCTX_KIND_* */
    ULONG Minimum, Maximum, Current; /* 36, 40, 44 */
    LARGE_INTEGER Counter;      /* 48 */
    volatile ULONG BadWhat;     /* 56: 1 EBX, 2 EDI, 3 XMM7 */
    volatile ULONG Teb32;       /* 60 */
    HWND Window;                /* 64 */
    volatile ULONG X;           /* 68 */
    LARGE_INTEGER Interval;     /* 72 */
    volatile LONG Faults;       /* 80 */
    volatile LONG FaultIters;   /* 84: faulting instructions executed (each must reach the handler once) */
    volatile LONG ApcRuns;      /* 88 */
} SYSCTX_SHARED;

#define SYSCTX_KIND_COUNTER     0   /* NtQueryPerformanceCounter */
#define SYSCTX_KIND_TIMER       1   /* NtQueryTimerResolution */
#define SYSCTX_KIND_ALERTABLE   2   /* NtDelayExecution(TRUE, 0): user APCs */
#define SYSCTX_KIND_EXCEPTION   3   /* a handled access violation, then NtQueryPerformanceCounter */
#define SYSCTX_KIND_CALLBACK    4   /* MoveWindow: messages sent by the kernel */

C_ASSERT(FIELD_OFFSET(SYSCTX_SHARED, Service) == 28);
C_ASSERT(FIELD_OFFSET(SYSCTX_SHARED, Counter) == 48);
C_ASSERT(FIELD_OFFSET(SYSCTX_SHARED, BadWhat) == 56);
C_ASSERT(FIELD_OFFSET(SYSCTX_SHARED, Window) == 64);
C_ASSERT(FIELD_OFFSET(SYSCTX_SHARED, Interval) == 72);
C_ASSERT(FIELD_OFFSET(SYSCTX_SHARED, FaultIters) == 84);

ULONG __cdecl SysCtxLoop(SYSCTX_SHARED *Shared);
/* SysCtxCheck-SysCtxCheckEnd: the thread's checks, which compare copies of its registers in EAX with them: a new value
 * written there would be seen as a wrong one */
extern const UCHAR SysCtxLoopEnd[], SysCtxFault[], SysCtxAfterFault[], SysCtxCheck[], SysCtxCheckEnd[];

__asm__(
    ".text\n"
    ".globl _SysCtxLoop\n"
    "_SysCtxLoop:\n"
    "    pushl %ebx\n"
    "    pushl %esi\n"
    "    pushl %edi\n"
    "    pushl %ebp\n"
    "    movl 20(%esp), %esi\n"
    "    movl 4(%esi), %ebx\n"
    "    movl %ebx, %edi\n"
    "    notl %edi\n"
    "    movd %ebx, %xmm7\n"
    "1:\n"
    "    cmpl $0, (%esi)\n"
    "    jne 9f\n"
    "    movl 32(%esi), %eax\n"
    "    cmpl $1, %eax\n"
    "    je 21f\n"
    "    cmpl $2, %eax\n"
    "    je 22f\n"
    "    cmpl $3, %eax\n"
    "    je 23f\n"
    "    cmpl $4, %eax\n"
    "    je 24f\n"
    "20:\n"
    "    pushl $0\n"
    "    leal 48(%esi), %eax\n"
    "    pushl %eax\n"
    "    call *28(%esi)\n"
    "    jmp 3f\n"
    "21:\n"
    "    leal 44(%esi), %eax\n"
    "    pushl %eax\n"
    "    leal 40(%esi), %eax\n"
    "    pushl %eax\n"
    "    leal 36(%esi), %eax\n"
    "    pushl %eax\n"
    "    call *28(%esi)\n"
    "    jmp 3f\n"
    "22:\n"
    "    leal 72(%esi), %eax\n"
    "    pushl %eax\n"
    "    pushl $1\n"
    "    call *28(%esi)\n"
    "    cmpl $0xc0, %eax\n"            /* STATUS_USER_APC */
    "    je 25f\n"
    "    cmpl $0x40000024, %eax\n"      /* STATUS_NO_YIELD_PERFORMED */
    "    jne 3f\n"
    "25:\n"
    "    xorl %eax, %eax\n"
    "    jmp 3f\n"
    "23:\n"
    "    lock incl 84(%esi)\n"
    ".globl _SysCtxFault\n"
    "_SysCtxFault:\n"
    "    movl %eax, 0x10\n"
    ".globl _SysCtxAfterFault\n"
    "_SysCtxAfterFault:\n"
    "    jmp 20b\n"
    "24:\n"
    "    xorl $1, 68(%esi)\n"
    "    pushl $0\n"
    "    pushl $50\n"
    "    pushl $50\n"
    "    pushl $0\n"
    "    pushl 68(%esi)\n"
    "    pushl 64(%esi)\n"
    "    call *28(%esi)\n"
    "    movd %ebx, %xmm7\n"            /* user mode code ran in the call: XMM7 is not kept */
    "    subl $1, %eax\n"               /* TRUE -> 0 */
    "3:\n"
    "    testl %eax, %eax\n"
    "    jz 4f\n"
    "    lock incl 12(%esi)\n"
    "    movl %eax, 20(%esi)\n"
    ".globl _SysCtxCheck\n"
    "_SysCtxCheck:\n"
    "4:\n"
    "    cmpl 4(%esi), %ebx\n"
    "    je 5f\n"
    "    cmpl 8(%esi), %ebx\n"
    "    je 41f\n"
    "    lock incl 12(%esi)\n"
    "    movl %ebx, 16(%esi)\n"
    "    movl $1, 56(%esi)\n"
    "41:\n"
    "    movl %ebx, 4(%esi)\n"
    "5:\n"
    "    movl %edi, %eax\n"
    "    notl %eax\n"
    "    cmpl %eax, %ebx\n"
    "    je 6f\n"
    "    lock incl 12(%esi)\n"
    "    movl %edi, 16(%esi)\n"
    "    movl $2, 56(%esi)\n"
    "    movl %ebx, %edi\n"
    "    notl %edi\n"
    "6:\n"
    "    movd %xmm7, %eax\n"
    "    cmpl %eax, %ebx\n"
    "    je 7f\n"
    "    lock incl 12(%esi)\n"
    "    movl %eax, 16(%esi)\n"
    "    movl $3, 56(%esi)\n"
    "    movd %ebx, %xmm7\n"
    ".globl _SysCtxCheckEnd\n"
    "_SysCtxCheckEnd:\n"
    "7:\n"
    "    lock incl 24(%esi)\n"
    "    jmp 1b\n"
    "9:\n"
    "    movl %ebx, %eax\n"
    "    popl %ebp\n"
    "    popl %edi\n"
    "    popl %esi\n"
    "    popl %ebx\n"
    "    ret\n"
    ".globl _SysCtxLoopEnd\n"
    "_SysCtxLoopEnd:\n"
    "    ret\n");

static LRESULT CALLBACK SysCtxWindowProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
    return pDefWindowProcW(Window, Message, wParam, lParam);
}

static DWORD WINAPI SysCtxVictim(PVOID Parameter)
{
    SYSCTX_SHARED *Shared = Parameter;
    ULONG Result;

    Shared->Teb32 = (ULONG_PTR)NtCurrentTeb();
    if (Shared->Kind == SYSCTX_KIND_CALLBACK)
    {
        Shared->Window = pCreateWindowExW(0, L"SysCtxWindow", L"", WS_OVERLAPPEDWINDOW, 0, 0, 50, 50,
                                          NULL, NULL, GetModuleHandleW(NULL), NULL);
        if (!Shared->Window) return 0;
    }
    Result = SysCtxLoop(Shared);
    if (Shared->Window) pDestroyWindow(Shared->Window);
    return Result;
}

static SYSCTX_SHARED *SysCtxFaulting;
static DWORD SysCtxVictimId;    /* the thread of the current rows */
/* A table the kernel cannot read at all is refused with ERROR_NOACCESS (as before the sequences): counted as
 * a refusal in that row */
static BOOL SysCtxNoAccessIsRefusal;

static LONG WINAPI SysCtxHandler(PEXCEPTION_POINTERS Pointers)
{
    if (Pointers->ExceptionRecord->ExceptionCode != STATUS_ACCESS_VIOLATION ||
        Pointers->ExceptionRecord->ExceptionAddress != (PVOID)SysCtxFault)
        return EXCEPTION_CONTINUE_SEARCH;
    Pointers->ContextRecord->Eip = (ULONG_PTR)SysCtxAfterFault;
    if (SysCtxFaulting) InterlockedIncrement(&SysCtxFaulting->Faults);
    return EXCEPTION_CONTINUE_EXECUTION;
}

static VOID CALLBACK SysCtxApc(ULONG_PTR Parameter)
{
    if (Parameter) InterlockedIncrement(&((SYSCTX_SHARED *)Parameter)->ApcRuns);
}

/* A system call stub: from its start up to and with its RET (C3, or C2 and a word), at most 48 bytes */
static void StubRange(PVOID Stub, ULONG_PTR *Start, ULONG_PTR *End)
{
    const UCHAR *p = Stub;
    ULONG i;

    *Start = *End = (ULONG_PTR)Stub;
    for (i = 0; p && i < 48; ++i)
    {
        if (p[i] == 0xc3) { *End = *Start + i + 1; return; }
        if (p[i] == 0xc2) { *End = *Start + i + 3; return; }
    }
}

#define XMM7_LOW(Context) (*(ULONG *)((Context)->ExtendedRegisters + 160 + 7 * 16))

static PVOID SysCtxService(ULONG Kind)
{
    switch (Kind)
    {
    case SYSCTX_KIND_TIMER: return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryTimerResolution");
    case SYSCTX_KIND_ALERTABLE: return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtDelayExecution");
    case SYSCTX_KIND_CALLBACK: return GetProcAddress(GetModuleHandleW(L"user32.dll"), "MoveWindow");
    default: return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryPerformanceCounter");
    }
}

/* What a run saw */
typedef struct
{
    ULONG Rounds, GetFail, Retry, SetFail, SetRetry, Wrong, Sets, RoundTrips, InCall;
    ULONG FirstWrongEbx, FirstWrongEdi, FirstWrongXmm, FirstWrongEip;
    DWORD LastError, ExitCode;
    LONG Errors, BadWhat, BadValue, BadStatus, Loops, Faults;
    BOOL Started, Stopped;
    ULONG DiagEip, DiagEax, DiagEsp, DiagRound;
    ULONG BadFound, BadRound, BadEip, BadKind, BadPrevRound, BadPrevEip;
    ULONG BadFlags, FirstBadFlags, FirstBadFlagsEip;
    ULONG Moved, MovedEip, MovedEip2, Again;
    LONG FaultIters, ApcRuns, ApcQueued;
} SYSCTX_RESULT;

/* SYSCTX_PARTS 64: every write also sets IOPL 3 and NT in EFlags, which no thread may run with: the thread must
 * run on, and no read may show them */
#define SYSCTX_FLAGS_REFUSED 0x7000
static BOOL SysCtxHostileFlags;

/* SYSCTX_DIAG=1: find the first round after which the thread saw a wrong value (slow) */
static BOOL SysCtxDiag;

/* The successful writes of a run: which one gave a value the thread did not expect */
static struct { ULONG Round, Eip, Value, Kind; } SysCtxNoted[65536];
static struct { ULONG Eip, Esp, Eax, Ebx; } SysCtxRead[32768];
static ULONG SysCtxNotes;

static void SysCtxNote(ULONG Round, ULONG Eip, ULONG Value, ULONG Kind)
{
    if (SysCtxNotes >= RTL_NUMBER_OF(SysCtxNoted)) return;
    SysCtxNoted[SysCtxNotes].Round = Round;
    SysCtxNoted[SysCtxNotes].Eip = Eip;
    SysCtxNoted[SysCtxNotes].Value = Value;
    SysCtxNoted[SysCtxNotes].Kind = Kind;
    ++SysCtxNotes;
}

/* The thread description changer of the WoW64 rows (TestLayerTable), or NULL */
typedef void (*SYSCTX_HOOK)(SYSCTX_SHARED *Shared, BOOL Start);

static void RunRounds(ULONG Kind, ULONG Rounds, SYSCTX_HOOK Hook, SYSCTX_RESULT *R)
{
    SYSCTX_SHARED *Shared;
    HANDLE Thread;
    CONTEXT Context;
    ULONG i, Expected = 0x5a5a0001, Next, Waits;
    ULONG_PTR StubStart, StubEnd;
    DWORD Wait;
    BOOL InLoop, InStub, Own, CheckXmm = (Kind != SYSCTX_KIND_CALLBACK), Simple = (Kind <= SYSCTX_KIND_TIMER);

    ZeroMemory(R, sizeof(*R));
    R->Rounds = Rounds;
    Shared = VirtualAlloc(NULL, sizeof(*Shared), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!Shared) return;
    Shared->Value = Shared->Requested = Expected;
    Shared->Kind = Kind;
    Shared->Service = SysCtxService(Kind);
    if (!Shared->Service) goto Done;
    /* (the exception loop calls the counter, the others their service: all through Shared->Service) */
    StubRange(Shared->Service, &StubStart, &StubEnd);
    SysCtxFaulting = Shared;

    Thread = CreateThread(NULL, 0, SysCtxVictim, Shared, 0, NULL);
    if (!Thread) goto Done;
    for (Waits = 0; Shared->Loops < 100 && Waits < 1000; ++Waits) Sleep(10);
    R->Started = Shared->Loops >= 100;
    SysCtxVictimId = GetThreadId(Thread);
    if (Hook && R->Started) Hook(Shared, TRUE);

    for (i = 0; i < Rounds && R->Started; ++i)
    {
        if (SuspendThread(Thread) == (DWORD)-1) break;
        ZeroMemory(&Context, sizeof(Context));
        Context.ContextFlags = CONTEXT_FULL | CONTEXT_EXTENDED_REGISTERS;
        if (!GetThreadContext(Thread, &Context))
        {
            R->LastError = GetLastError();
            if (R->LastError == ERROR_RETRY || (SysCtxNoAccessIsRefusal && R->LastError == ERROR_NOACCESS)) ++R->Retry;
            else ++R->GetFail;
            SysCtxRead[i % RTL_NUMBER_OF(SysCtxRead)].Eip = 0;
            ResumeThread(Thread);
            continue;
        }
        SysCtxRead[i % RTL_NUMBER_OF(SysCtxRead)].Eip = Context.Eip;
        SysCtxRead[i % RTL_NUMBER_OF(SysCtxRead)].Esp = Context.Esp;
        SysCtxRead[i % RTL_NUMBER_OF(SysCtxRead)].Eax = Context.Eax;
        SysCtxRead[i % RTL_NUMBER_OF(SysCtxRead)].Ebx = Context.Ebx;
        InLoop = Context.Eip >= (ULONG_PTR)SysCtxLoop && Context.Eip < (ULONG_PTR)SysCtxLoopEnd;
        InStub = Context.Eip >= StubStart && Context.Eip < StubEnd;
        /* The registers are the loop's own: in its code outside the checks, or in the stub of its system call (in an
         * APC, a handler, a window procedure or a dispatcher they belong to that code) */
        Own = (InLoop && !(Context.Eip >= (ULONG_PTR)SysCtxCheck && Context.Eip < (ULONG_PTR)SysCtxCheckEnd)) || InStub;
        if (!InLoop) ++R->InCall;
        if (Context.EFlags & SYSCTX_FLAGS_REFUSED)
        {
            if (!R->BadFlags++)
            {
                R->FirstBadFlags = Context.EFlags;
                R->FirstBadFlagsEip = Context.Eip;
            }
        }
        /* A suspended thread stays where the read found it: a second read gives the same (not with a description of
         * the layer that the process changes between the reads) */
        if ((i & 3) == 2 && !Hook)
        {
            CONTEXT Again;

            ZeroMemory(&Again, sizeof(Again));
            Again.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
            if (!GetThreadContext(Thread, &Again))
            {
                R->LastError = GetLastError();
                if (R->LastError == ERROR_RETRY || (SysCtxNoAccessIsRefusal && R->LastError == ERROR_NOACCESS))
                    ++R->Retry;
                else ++R->GetFail;
            }
            else
            {
                ++R->Again;
                if (Again.Eip != Context.Eip || Again.Esp != Context.Esp || Again.Ebx != Context.Ebx ||
                    Again.Eax != Context.Eax)
                {
                    if (!R->Moved++)
                    {
                        R->MovedEip = Context.Eip;
                        R->MovedEip2 = Again.Eip;
                    }
                }
            }
        }
        if (SysCtxHostileFlags) Context.EFlags |= SYSCTX_FLAGS_REFUSED;
        /* Outside the loop a system call loop is in the system call (the stub, the gate, the kernel), where
         * the registers are the loop's; the other kinds may be in an APC, a handler or a window procedure,
         * whose registers are their own: there they are neither checked nor changed */
        if ((Simple || InLoop || InStub) &&
            (Context.Ebx != Expected || Context.Edi != ~Expected || (CheckXmm && XMM7_LOW(&Context) != Expected)))
        {
            if (!R->Wrong++)
            {
                R->FirstWrongEbx = Context.Ebx;
                R->FirstWrongEdi = Context.Edi;
                R->FirstWrongXmm = XMM7_LOW(&Context);
                R->FirstWrongEip = Context.Eip;
            }
        }
        /* A new value only where the registers are the loop's and outside its own checks, which compare the
         * registers among themselves (the system call loops: in the system call; the other kinds also in the loop,
         * where an exception is delivered with them, an APC interrupts the stub); a write back of what was read
         * anywhere */
        if ((i & 3) == 1 && (Simple ? !InLoop : Own))
        {
            Next = Expected * 1103515245 + 12345;
            Shared->Requested = Next;
            MemoryBarrier();
            Context.Ebx = Next;
            Context.Edi = ~Next;
            /* XMM7 too in the callback loop, which reloads it from EBX after its call: a write between the
             * reload and the check must change both */
            XMM7_LOW(&Context) = Next;
            if (SetThreadContext(Thread, &Context))
            {
                Expected = Next;
                SysCtxNote(i, Context.Eip, Next, 1);
                ++R->Sets;
            }
            else
            {
                R->LastError = GetLastError();
                if (R->LastError == ERROR_RETRY || (SysCtxNoAccessIsRefusal && R->LastError == ERROR_NOACCESS))
                    ++R->SetRetry;
                else ++R->SetFail;
            }
        }
        else if ((i & 3) == 3)
        {
            if (SetThreadContext(Thread, &Context))
            {
                ++R->RoundTrips;
                SysCtxNote(i, Context.Eip, Context.Ebx, 3);
            }
            else
            {
                R->LastError = GetLastError();
                if (R->LastError == ERROR_RETRY || (SysCtxNoAccessIsRefusal && R->LastError == ERROR_NOACCESS))
                    ++R->SetRetry;
                else ++R->SetFail;
            }
        }
        ResumeThread(Thread);
        if (SysCtxDiag && !R->DiagEip)
        {
            /* Which round made the thread see a wrong value: wait for two more checks of the thread */
            LONG Loops = Shared->Loops, Errors = Shared->Errors;
            DWORD Tick = GetTickCount();
            while (Shared->Loops < Loops + 2 && GetTickCount() - Tick < 50) YieldProcessor();
            if (Shared->Errors != Errors)
            {
                R->DiagEip = Context.Eip;
                R->DiagEax = Context.Eax;
                R->DiagEsp = Context.Esp;
                R->DiagRound = i;
            }
        }
        if (Kind == SYSCTX_KIND_ALERTABLE && QueueUserAPC(SysCtxApc, Thread, (ULONG_PTR)Shared)) ++R->ApcQueued;
    }
    if (Hook && R->Started) Hook(Shared, FALSE);

    Shared->Stop = 1;
    Wait = WaitForSingleObject(Thread, 30000);
    R->Stopped = (Wait == WAIT_OBJECT_0);
    if (R->Stopped)
    {
        GetExitCodeThread(Thread, &R->ExitCode);
        if (R->ExitCode != Expected) ++R->Wrong;
    }
    else TerminateThread(Thread, 0);
    CloseHandle(Thread);
    R->Errors = Shared->Errors;
    R->BadWhat = Shared->BadWhat;
    R->BadValue = Shared->BadValue;
    /* Which write gave the thread the value it did not expect (the last one), and the write before it */
    for (Waits = SysCtxNotes; Waits-- > 0 && R->Errors;)
    {
        if (SysCtxNoted[Waits].Value != (ULONG)R->BadValue) continue;
        R->BadFound = 1;
        R->BadRound = SysCtxNoted[Waits].Round;
        R->BadEip = SysCtxNoted[Waits].Eip;
        R->BadKind = SysCtxNoted[Waits].Kind;
        if (Waits + 1 < SysCtxNotes)
        {
            R->BadPrevRound = SysCtxNoted[Waits + 1].Round;
            R->BadPrevEip = SysCtxNoted[Waits + 1].Eip;
        }
        break;
    }
    SysCtxNotes = 0;
    R->BadStatus = Shared->BadStatus;
    R->Loops = Shared->Loops;
    R->Faults = Shared->Faults;
    R->FaultIters = Shared->FaultIters;
    R->ApcRuns = Shared->ApcRuns;
Done:
    SysCtxFaulting = NULL;
    VirtualFree(Shared, 0, MEM_RELEASE);
}

/*
 * Reads of the thread while it runs, without suspending it (a thread that is not stopped is between two states of
 * the WoW64 layer only for microseconds: the request waits for it instead of failing). Only the outcome is counted:
 * the registers of a thread that runs change under the reader.
 */
static void RunRunning(ULONG Kind, ULONG Reads, PCSTR Name)
{
    SYSCTX_SHARED *Shared;
    HANDLE Thread;
    CONTEXT Context;
    ULONG i, Waits, Retry = 0, Other = 0;
    DWORD LastError = 0, Start;
    BOOL Started;

    Shared = VirtualAlloc(NULL, sizeof(*Shared), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!Shared) return;
    Shared->Value = Shared->Requested = 0x5a5a0001;
    Shared->Kind = Kind;
    Shared->Service = SysCtxService(Kind);
    if (!Shared->Service) goto Done;
    SysCtxFaulting = Shared;
    Thread = CreateThread(NULL, 0, SysCtxVictim, Shared, 0, NULL);
    if (!Thread) goto Done;
    for (Waits = 0; Shared->Loops < 100 && Waits < 1000; ++Waits) Sleep(10);
    Started = Shared->Loops >= 100;
    ok(Started, "%s, running: the thread does not run\n", Name);
    Start = GetTickCount();
    for (i = 0; i < Reads && Started; ++i)
    {
        ZeroMemory(&Context, sizeof(Context));
        Context.ContextFlags = CONTEXT_FULL | CONTEXT_EXTENDED_REGISTERS;
        if (!GetThreadContext(Thread, &Context))
        {
            LastError = GetLastError();
            if (LastError == ERROR_RETRY) ++Retry;
            else ++Other;
        }
        if (Kind == SYSCTX_KIND_ALERTABLE) QueueUserAPC(SysCtxApc, Thread, 0);
        if ((i & 63) == 0) Sleep(0);
    }
    ok(Retry == 0, "%s, running: %lu of %lu reads of the running thread failed with ERROR_RETRY\n", Name, Retry, Reads);
    ok(Other == 0, "%s, running: %lu reads failed, last error %lu\n", Name, Other, LastError);
    trace("%s, running: %lu reads in %lu ms, %lu ERROR_RETRY, %ld loops\n", Name, Reads, GetTickCount() - Start, Retry,
          Shared->Loops);
    Shared->Stop = 1;
    if (WaitForSingleObject(Thread, 30000) != WAIT_OBJECT_0) TerminateThread(Thread, 0);
    CloseHandle(Thread);
Done:
    SysCtxFaulting = NULL;
    VirtualFree(Shared, 0, MEM_RELEASE);
}

/* Every read and write either succeeds and is right, or (AllowRetry) fails with ERROR_RETRY */
static void CheckRounds(PCSTR Name, const SYSCTX_RESULT *R, BOOL AllowRetry)
{
    ok(R->Started, "%s: the thread does not run (%ld loops)\n", Name, R->Loops);
    ok(R->Stopped, "%s: the thread did not stop\n", Name);
    ok(R->GetFail == 0, "%s: %lu of %lu reads failed, last error %lu\n", Name, R->GetFail, R->Rounds, R->LastError);
    ok(R->SetFail == 0, "%s: %lu writes failed, last error %lu\n", Name, R->SetFail, R->LastError);
    if (!AllowRetry)
    {
        ok(R->Retry == 0, "%s: %lu of %lu reads failed with ERROR_RETRY\n", Name, R->Retry, R->Rounds);
        ok(R->SetRetry == 0, "%s: %lu writes failed with ERROR_RETRY\n", Name, R->SetRetry);
    }
    /* Each exception reaches the handler once, each APC runs once at most (a delivery that runs twice shows here) */
    ok(R->Faults == R->FaultIters, "%s: %ld handler runs for %ld faults\n", Name, R->Faults, R->FaultIters);
    ok(R->ApcRuns <= R->ApcQueued, "%s: %ld APC runs for %ld APCs queued\n", Name, R->ApcRuns, R->ApcQueued);
    ok(R->Wrong == 0, "%s: %lu reads (or the end) showed other values than the thread holds: first EBX %08lx "
       "EDI %08lx XMM7 %08lx at EIP %08lx, end %08lx\n", Name, R->Wrong, R->FirstWrongEbx, R->FirstWrongEdi,
       R->FirstWrongXmm, R->FirstWrongEip, R->ExitCode);
    ok(R->Errors == 0, "%s: the thread saw %ld wrong values or results (what %ld, value %08lx, status %08lx)\n",
       Name, R->Errors, R->BadWhat, R->BadValue, R->BadStatus);
    ok(R->BadFlags == 0, "%s: %lu reads showed IOPL or NT in EFlags, first %08lx at EIP %08lx\n", Name, R->BadFlags,
       R->FirstBadFlags, R->FirstBadFlagsEip);
    ok(R->Moved == 0, "%s: %lu of %lu second reads of the suspended thread showed another state, first EIP %08lx "
       "then %08lx\n", Name, R->Moved, R->Again, R->MovedEip, R->MovedEip2);
    if (R->BadFound)
    {
        ULONG k;
        trace("%s: the unexpected value %08lx came from the write of round %lu (kind %lu) at EIP %08lx; the next write: "
              "round %lu at EIP %08lx\n", Name, R->BadValue, R->BadRound, R->BadKind, R->BadEip, R->BadPrevRound,
              R->BadPrevEip);
        for (k = R->BadRound - 3; k <= R->BadPrevRound + 4 && k < R->Rounds; ++k)
        {
            ULONG j = k % RTL_NUMBER_OF(SysCtxRead);
            trace("  round %lu: read EIP %08lx ESP %08lx EAX %08lx EBX %08lx\n", k, SysCtxRead[j].Eip,
                  SysCtxRead[j].Esp, SysCtxRead[j].Eax, SysCtxRead[j].Ebx);
        }
    }
    if (R->DiagEip)
        trace("%s: first wrong value after round %lu (kind %lu): read EIP %08lx EAX %08lx ESP %08lx\n", Name,
              R->DiagRound, R->DiagRound & 3, R->DiagEip, R->DiagEax, R->DiagEsp);
    trace("%s: %lu rounds, %lu outside the loop's code, %lu writes, %lu written back, %lu reads and %lu writes "
          "ERROR_RETRY, %ld calls, %ld exceptions, %ld of %ld APCs\n", Name, R->Rounds, R->InCall, R->Sets,
          R->RoundTrips, R->Retry, R->SetRetry, R->Loops, R->Faults, R->ApcRuns, R->ApcQueued);
}

static void Bench(ULONG Count)
{
    static const ULONG Kinds[] = { SYSCTX_KIND_COUNTER, SYSCTX_KIND_TIMER };
    LARGE_INTEGER Start, End, Frequency, Counter;
    ULONG Minimum, Maximum, Current, i, k;
    NTSTATUS (NTAPI *QueryCounter)(PLARGE_INTEGER, PLARGE_INTEGER);
    NTSTATUS (NTAPI *QueryTimer)(PULONG, PULONG, PULONG);

    QueryCounter = SysCtxService(SYSCTX_KIND_COUNTER);
    QueryTimer = SysCtxService(SYSCTX_KIND_TIMER);
    QueryPerformanceFrequency(&Frequency);
    for (k = 0; k < RTL_NUMBER_OF(Kinds); ++k)
    {
        QueryPerformanceCounter(&Start);
        for (i = 0; i < Count; ++i)
        {
            if (Kinds[k] == SYSCTX_KIND_COUNTER) QueryCounter(&Counter, NULL);
            else QueryTimer(&Minimum, &Maximum, &Current);
        }
        QueryPerformanceCounter(&End);
        trace("SYSCTX-BENCH service=%s calls=%lu us=%I64u\n", k ? "NtQueryTimerResolution" : "NtQueryPerformanceCounter",
              Count, (End.QuadPart - Start.QuadPart) * 1000000 / Frequency.QuadPart);
    }
}

/* ---- The description of the layer's code (WoW64 only) ---- */

/* WOW64_LAYER_CODE (wow64.h): Range[5] { Start, End }, then Gate, Entry, ServiceReturn, Return, SaveFp */
typedef struct
{
    ULONG64 Range[5][2];
    ULONG64 Gate, Entry, ServiceReturn, Return, SaveFp;
} SYSCTX_LAYER;
C_ASSERT(sizeof(SYSCTX_LAYER) == 120);

/* The victim's WOW64_CPU_STATE.LayerCode (offset 624 of its CPU area, which TLS slot 1 of its 64-bit TEB points
 * to) is changed by a 64-bit helper: this same test of the 64-bit build (SYSCTX_HELPER64, default
 * %WINDIR%\bin\kernel32_apitest.exe), which writes the old value to SysCtxOld first */
static volatile ULONG64 SysCtxOld;
static ULONG64 SysCtxRealLayer, SysCtxBadLayer;
static BOOL SysCtxLayerFound;
static HANDLE SysCtxFlipper, SysCtxFlipStop;

static HANDLE StartHelper(PCSTR Mode, ULONG64 Value, ULONG64 Other)
{
    char Path[MAX_PATH], CommandLine[MAX_PATH + 128];
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;

    if (!GetEnvironmentVariableA("SYSCTX_HELPER64", Path, sizeof(Path)))
    {
        GetWindowsDirectoryA(Path, sizeof(Path));
        strcat(Path, "\\bin\\kernel32_apitest.exe");
    }
    _snprintf(CommandLine, sizeof(CommandLine), "\"%s\" SuspendedSyscallContext %s %lu %lu %I64x %lx %I64x", Path, Mode,
              GetCurrentProcessId(), SysCtxVictimId, Value, (ULONG)(ULONG_PTR)&SysCtxOld, Other);
    CommandLine[sizeof(CommandLine) - 1] = 0;
    /* The helper that writes without pause runs below the test's threads: the context requests are served by the
     * thread they ask about, which else can wait for the end of one of the helper's time slices before it runs. The
     * helper still runs while the test waits for a request, on the processor the thread does not use. */
    if (!CreateProcessA(Path, CommandLine, NULL, NULL, FALSE,
                        strcmp(Mode, "flip") ? 0 : BELOW_NORMAL_PRIORITY_CLASS, NULL, NULL, &Startup, &Process))
        return NULL;
    CloseHandle(Process.hThread);
    return Process.hProcess;
}

static BOOL RunHelper(PCSTR Mode, ULONG64 Value)
{
    HANDLE Helper = StartHelper(Mode, Value, 0);
    DWORD ExitCode = 1;

    if (!Helper) return FALSE;
    WaitForSingleObject(Helper, 30000);
    GetExitCodeProcess(Helper, &ExitCode);
    CloseHandle(Helper);
    return ExitCode == 0;
}

static void HookBad(SYSCTX_SHARED *Shared, BOOL Start)
{
    UNREFERENCED_PARAMETER(Shared);
    if (Start)
    {
        SysCtxOld = 0;
        SysCtxLayerFound = RunHelper("set", SysCtxBadLayer) && SysCtxOld;
        SysCtxRealLayer = SysCtxOld;
    }
    else if (SysCtxLayerFound) RunHelper("set", SysCtxRealLayer);
}

static void HookFlip(SYSCTX_SHARED *Shared, BOOL Start)
{
    char Name[64];

    UNREFERENCED_PARAMETER(Shared);
    if (Start)
    {
        SysCtxOld = 0;
        SysCtxLayerFound = RunHelper("get", 0) && SysCtxOld;
        if (!SysCtxLayerFound) return;
        SysCtxRealLayer = SysCtxOld;
        _snprintf(Name, sizeof(Name), "SysCtxFlipStop%lu", GetCurrentProcessId());
        SysCtxFlipStop = CreateEventA(NULL, TRUE, FALSE, Name);
        SysCtxFlipper = StartHelper("flip", SysCtxBadLayer, SysCtxRealLayer);
    }
    else if (SysCtxLayerFound)
    {
        if (SysCtxFlipStop) SetEvent(SysCtxFlipStop);
        if (SysCtxFlipper)
        {
            WaitForSingleObject(SysCtxFlipper, 30000);
            CloseHandle(SysCtxFlipper);
            SysCtxFlipper = NULL;
        }
        if (SysCtxFlipStop) CloseHandle(SysCtxFlipStop);
        SysCtxFlipStop = NULL;
        RunHelper("set", SysCtxRealLayer);
    }
}

/* Where the 64-bit helper puts its copy of the gate and the sequences (below 4 GB, executable) */
static ULONG64 SysCtxCopyBuffer;

static void HookCopy(SYSCTX_SHARED *Shared, BOOL Start)
{
    UNREFERENCED_PARAMETER(Shared);
    if (Start)
    {
        SysCtxOld = 0;
        SysCtxLayerFound = RunHelper("copy", SysCtxCopyBuffer) && SysCtxOld;
        SysCtxRealLayer = SysCtxOld;
    }
    else if (SysCtxLayerFound) RunHelper("set", SysCtxRealLayer);
}

static const char *SysCtxVariants[] = { "no table", "kernel addresses", "past the end of user space", "another module",
                                         "a copy of the code", "a table in memory that is not there",
                                         "a table that changes",
                                         "kernel addresses after the table was kept",
                                         "a copy of the gate and the sequences, kept" };

/* One way the table can be wrong, in a process of its own (the kernel keeps the first table whose code checks
 * out for the process, so these run before any context request of the process): every request must either
 * be refused (ERROR_RETRY) or be right. The last one runs after requests with the real table. */
static void TestLayerVariant(ULONG Variant, ULONG Rounds)
{
    SYSCTX_LAYER *Table;
    SYSCTX_RESULT R;
    UCHAR *Copy;
    ULONG Gate, i;
    ULONG64 Entry;
    PVOID Sleep32 = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Sleep");
    PVOID Freed;
    char Name[96];
    const char **Names = SysCtxVariants;

    Table = VirtualAlloc(NULL, 0x10000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    ok(Table != NULL, "VirtualAlloc failed %lu\n", GetLastError());
    if (!Table) return;
    Copy = (UCHAR *)Table + 0x1000;
    if (Variant == 7)
    {
        /* The real table is kept now */
        RunRounds(SYSCTX_KIND_TIMER, Rounds, NULL, &R);
        CheckRounds("the real table", &R, FALSE);
    }
    /* Every fake table counts all of user space as the layer's code, so a thread in 64-bit code while
     * InTransition is set is in a transition (STATUS_RETRY), as with the real table */
    {
        ZeroMemory(Table, sizeof(*Table));
        Table->Range[0][0] = 0x10000;
        Table->Range[0][1] = 0x7FFFFFFF0000ull;
        SysCtxBadLayer = (ULONG_PTR)Table;
        switch (Variant)
        {
        case 0:
            SysCtxBadLayer = 0;
            break;
        case 1:
            Table->Gate = Table->Entry = Table->ServiceReturn = Table->Return = Table->SaveFp = 0xFFFFF80000001000ull;
            break;
        case 2:
            Table->Gate = 0xFFFFFF00;
            Table->Entry = Table->ServiceReturn = Table->Return = Table->SaveFp = 0x7FFFFFFEFFF0ull;
            break;
        case 3:
            Table->Gate = Table->Entry = Table->ServiceReturn = Table->Return = Table->SaveFp = (ULONG_PTR)Sleep32;
            break;
        case 4:
            /* The gate (TEB32 WOW32Reserved) and the code it jumps to, copied into this program's memory, the gate
             * patched to jump to the copy: the same bytes, but no thread runs there */
            Gate = *(ULONG *)((PUCHAR)NtCurrentTeb() + 0xC0);
            Entry = *(ULONG64 UNALIGNED *)(ULONG_PTR)(Gate + 18);
            if (Entry > 0xFFFFE000ull)
            {
                skip("%s: the entry %I64x is not below 4 GB\n", Names[Variant], Entry);
                VirtualFree(Table, 0, MEM_RELEASE);
                return;
            }
            memcpy(Copy, (PVOID)(ULONG_PTR)Gate, 64);
            memcpy(Copy + 0x100, (PVOID)(ULONG_PTR)Entry, 0x400);
            *(ULONG *)(Copy + 2) = (ULONG_PTR)Copy + 32;
            *(ULONG *)(Copy + 32) = (ULONG_PTR)Copy + 16;
            *(ULONG64 UNALIGNED *)(Copy + 18) = (ULONG_PTR)Copy + 0x100;
            Table->Gate = (ULONG_PTR)Copy;
            Table->Entry = Table->ServiceReturn = Table->Return = Table->SaveFp = (ULONG_PTR)Copy + 0x100;
            break;
        case 5:
            /* Reserved, never committed (a freed block could be reused by the next row) */
            Freed = VirtualAlloc(NULL, 0x10000, MEM_RESERVE, PAGE_READWRITE);
            if (!Freed)
            {
                VirtualFree(Table, 0, MEM_RELEASE);
                return;
            }
            SysCtxBadLayer = (ULONG_PTR)Freed;
            SysCtxNoAccessIsRefusal = TRUE;
            break;
        case 6:
        case 7:
            Table->Gate = Table->Entry = Table->ServiceReturn = Table->Return = Table->SaveFp = 0xFFFFF80000001000ull;
            break;
        case 8:
            /* The 64-bit helper copies the gate and the five sequences into Copy (this program's memory, below
             * 4 GB) and publishes a table of the copy: the same bytes, which the kernel keeps for the process,
             * but no thread runs there */
            SysCtxCopyBuffer = (ULONG_PTR)Copy;
            break;
        }
        for (i = SYSCTX_KIND_COUNTER; i <= SYSCTX_KIND_TIMER; ++i)
        {
            RunRounds(i, Rounds, Variant == 6 ? HookFlip : (Variant == 8 ? HookCopy : HookBad), &R);
            if (!SysCtxLayerFound)
            {
                skip("the 64-bit helper (SYSCTX_HELPER64) could not reach the thread's CPU area\n");
                VirtualFree(Table, 0, MEM_RELEASE);
                return;
            }
            sprintf(Name, "%s, %s", Names[Variant], i ? "NtQueryTimerResolution" : "NtQueryPerformanceCounter");
            /* A table that changes may be kept when it is the real one: then nothing is refused */
            CheckRounds(Name, &R, Variant != 7);
            /* Else the kernel falls back to refusing (a thread in a system call loop is often in the layer's
             * code; on a busy machine it can also be found only in the kernel or in its own code, so this
             * is not checked: what is checked is that no read or write gave or left another value) */
            if (Variant < 6 && !R.Retry)
                trace("%s: no read was refused (the thread was never found in the layer's code)\n", Name);
        }
        if (Variant == 8)
        {
            /* The real table is back, the copy kept by the kernel is changed: the thread's real sequences are not
             * the kept ones, so requests there are refused; never another value */
            Copy[0x100] ^= 0x01;
            for (i = SYSCTX_KIND_COUNTER; i <= SYSCTX_KIND_TIMER; ++i)
            {
                RunRounds(i, Rounds, NULL, &R);
                sprintf(Name, "the real table after a kept copy that changed, %s",
                        i ? "NtQueryTimerResolution" : "NtQueryPerformanceCounter");
                CheckRounds(Name, &R, TRUE);
                trace("%s: %lu reads refused (more than 0: the kept table is the copy)\n", Name, R.Retry);
            }
        }
    }
    VirtualFree(Table, 0, MEM_RELEASE);
}

static void TestLayerTable(ULONG Rounds)
{
    WCHAR Image[MAX_PATH], CommandLine[MAX_PATH + 64];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    DWORD ExitCode;
    ULONG Variant;

    GetModuleFileNameW(NULL, Image, RTL_NUMBER_OF(Image));
    for (Variant = 0; Variant < RTL_NUMBER_OF(SysCtxVariants); ++Variant)
    {
        _snwprintf(CommandLine, RTL_NUMBER_OF(CommandLine), L"\"%s\" SuspendedSyscallContext tablechild %lu %lu",
                   Image, Variant, Rounds);
        CommandLine[RTL_NUMBER_OF(CommandLine) - 1] = 0;
        /* The child writes its results to the same output */
        if (!CreateProcessW(Image, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Process))
        {
            ok(0, "%s: CreateProcess failed %lu\n", SysCtxVariants[Variant], GetLastError());
            continue;
        }
        if (WaitForSingleObject(Process.hProcess, 300000) != WAIT_OBJECT_0)
        {
            ok(0, "%s: the child did not end\n", SysCtxVariants[Variant]);
            /* Its threads and its helper would run on beside what follows */
            TerminateProcess(Process.hProcess, 0xdead);
        }
        ExitCode = 0xdead;
        GetExitCodeProcess(Process.hProcess, &ExitCode);
        ok(ExitCode == 0, "%s: %lu failures in the child\n", SysCtxVariants[Variant], ExitCode);
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }
}

/* ---- A debugger single-steps a system call loop ---- */

static DWORD WINAPI ChildStopper(PVOID Parameter)
{
    Sleep(30000);
    ((SYSCTX_SHARED *)Parameter)->Stop = 1;
    return 0;
}

static void ChildLoop(void)
{
    SYSCTX_SHARED *Shared = VirtualAlloc(NULL, sizeof(*Shared), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ULONG Result;

    if (!Shared) ExitProcess(1);
    Shared->Value = Shared->Requested = 0x77770001;
    Shared->Kind = SYSCTX_KIND_COUNTER;
    Shared->Service = SysCtxService(SYSCTX_KIND_COUNTER);
    /* The loop runs on the main thread, which the debugger steps, and stops after 30 s */
    CreateThread(NULL, 0, ChildStopper, Shared, 0, NULL);
    Result = SysCtxLoop(Shared);
    ExitProcess(Shared->Errors ? 2 : (Result == 0x77770001 ? 0 : 3));
}

static BOOL ArmStep(HANDLE Thread, ULONG *Retry)
{
    CONTEXT Context;

    Context.ContextFlags = CONTEXT_CONTROL;
    if (!GetThreadContext(Thread, &Context))
    {
        if (GetLastError() == ERROR_RETRY) ++*Retry;
        return FALSE;
    }
    Context.EFlags |= 0x100;
    if (!SetThreadContext(Thread, &Context))
    {
        if (GetLastError() == ERROR_RETRY) ++*Retry;
        return FALSE;
    }
    return TRUE;
}

static void TestDebuggerStep(void)
{
    WCHAR Image[MAX_PATH], CommandLine[MAX_PATH + 64];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    DEBUG_EVENT Event;
    HANDLE Main;
    ULONG Steps = 0, Steps32 = 0, Retry = 0, Breaks = 0, Arms = 0, Events = 0, Lost = 0;
    BOOL Armed = FALSE, Stepping = TRUE, NeedBreak = FALSE;
    DWORD Status, Start, ExitCode = 0;
    CONTEXT Context;

    GetModuleFileNameW(NULL, Image, RTL_NUMBER_OF(Image));
    _snwprintf(CommandLine, RTL_NUMBER_OF(CommandLine), L"\"%s\" SuspendedSyscallContext child", Image);
    CommandLine[RTL_NUMBER_OF(CommandLine) - 1] = 0;
    if (!CreateProcessW(Image, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        ok(0, "CreateProcess failed %lu\n", GetLastError());
        return;
    }
    Main = Process.hThread;
    Sleep(300);
    ok(DebugActiveProcess(Process.dwProcessId), "DebugActiveProcess failed %lu\n", GetLastError());
    Start = GetTickCount();
    while (GetTickCount() - Start < 20000)
    {
        if (!WaitForDebugEvent(&Event, 500))
        {
            if (!Stepping) break;
            /* No step came (a write that set the trap flag can be lost, or not arrive yet): stop the process
             * and arm again */
            if (Armed) ++Lost;
            Armed = FALSE;
            DebugBreakProcess(Process.hProcess);
            ++Breaks;
            continue;
        }
        ++Events;
        Status = DBG_CONTINUE;
        if (Event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT)
        {
            DWORD Code = Event.u.Exception.ExceptionRecord.ExceptionCode;
            if (Code == STATUS_SINGLE_STEP || Code == 0x4000001E /* STATUS_WX86_SINGLE_STEP */)
            {
                if (Event.dwThreadId == Process.dwThreadId)
                {
                    ++Steps;
                    Armed = FALSE;
                    Context.ContextFlags = CONTEXT_CONTROL;
                    if (GetThreadContext(Main, &Context))
                    {
                        if (Context.Eip < 0x80000000) ++Steps32;
                    }
                    else if (GetLastError() == ERROR_RETRY) ++Retry;
                    if (Steps >= 300) Stepping = FALSE;
                }
            }
            else if (Code != STATUS_BREAKPOINT && Code != 0x4000001F /* STATUS_WX86_BREAKPOINT */)
                Status = DBG_EXCEPTION_NOT_HANDLED;
            /* Every stop of the process: step the loop's thread once more, else stop it again later */
            if (Stepping && !Armed)
            {
                if (ArmStep(Main, &Retry)) { Armed = TRUE; ++Arms; }
                else NeedBreak = Breaks < 2000;
            }
        }
        else if (Event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT)
        {
            ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, Status);
            break;
        }
        else if (Event.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT && Event.u.CreateProcessInfo.hFile)
            CloseHandle(Event.u.CreateProcessInfo.hFile);
        else if (Event.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT && Event.u.LoadDll.hFile)
            CloseHandle(Event.u.LoadDll.hFile);
        ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, Status);
        if (!Stepping) break;
        if (NeedBreak) { DebugBreakProcess(Process.hProcess); ++Breaks; NeedBreak = FALSE; }
    }
    ok(DebugActiveProcessStop(Process.dwProcessId), "DebugActiveProcessStop failed %lu\n", GetLastError());
    ok(Steps > 0, "no single step\n");
    ok(WaitForSingleObject(Process.hProcess, 0) == WAIT_TIMEOUT, "the child ended while it was debugged\n");
    /* A trap flag left set would end the child with an unhandled single step: it must run on to its end */
    ok(WaitForSingleObject(Process.hProcess, 90000) == WAIT_OBJECT_0, "the child did not end\n");
    GetExitCodeProcess(Process.hProcess, &ExitCode);
    ok(ExitCode == 0 || ExitCode == (DWORD)STATUS_SINGLE_STEP, "the child ended with %lx\n", ExitCode);
    trace("debugger: %lu events, %lu single steps of the loop's thread (%lu in 32-bit code), %lu arms (%lu without a "
          "step), %lu break-ins, %lu ERROR_RETRY, child exit %lx\n", Events, Steps, Steps32, Arms, Lost, Breaks, Retry,
          ExitCode);
    if (WaitForSingleObject(Process.hProcess, 0) != WAIT_OBJECT_0) TerminateProcess(Process.hProcess, 0);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
}

START_TEST(SuspendedSyscallContext)
{
    static const PCSTR Names[] = { "NtQueryPerformanceCounter", "NtQueryTimerResolution", "alertable wait with APCs",
                                   "handled exceptions", "messages sent by the kernel" };
    ULONG Rounds = 100000, Count, Kind, Parts = 127;
    SYSCTX_RESULT R;
    WNDCLASSW Class = { 0 };
    PVOID Handler;
    BOOL Wow64 = FALSE;
    char Text[32];
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);

    if (Argc >= 3 && !strcmp(Argv[2], "child"))
    {
        ChildLoop();
        return;
    }
    /* The thread that asks for the contexts runs above the threads it asks about and the helper, which never wait:
     * it is mostly waiting itself, and at their priority it can wait for the end of a time slice each time it is
     * woken, which makes a run with all processors busy take many times as long */
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    if (Argc >= 5 && !strcmp(Argv[2], "tablechild"))
    {
        TestLayerVariant(strtoul(Argv[3], NULL, 0), strtoul(Argv[4], NULL, 0));
        return;
    }
    if (GetEnvironmentVariableA("SYSCTX_BENCH", Text, sizeof(Text)) && (Count = strtoul(Text, NULL, 0)))
    {
        Bench(Count);
        return;
    }
    if (GetEnvironmentVariableA("SYSCTX_LOOPS", Text, sizeof(Text)) && Text[0])
        Rounds = strtoul(Text, NULL, 0);
    SysCtxDiag = GetEnvironmentVariableA("SYSCTX_DIAG", Text, sizeof(Text)) && Text[0] == '1';
    /* SYSCTX_PARTS: 1 the system call loops, 2 alertable wait, 4 exceptions, 8 messages, 16 the layer's
     * description, 32 the debugger, 64 the loops with IOPL and NT written (default all) */
    if (GetEnvironmentVariableA("SYSCTX_PARTS", Text, sizeof(Text)) && Text[0])
        Parts = strtoul(Text, NULL, 0);
    IsWow64Process(GetCurrentProcess(), &Wow64);

    /* The system call loops: no failure at all */
    for (Kind = SYSCTX_KIND_COUNTER; Kind <= SYSCTX_KIND_TIMER && (Parts & 1); ++Kind)
    {
        RunRounds(Kind, Rounds, NULL, &R);
        CheckRounds(Names[Kind], &R, FALSE);
    }

    /* The same with IOPL 3 and NT in every write: no read shows them and the thread runs on (WoW64: the new
     * paths of the system call transitions; a native i386 run is not part of this row) */
    SysCtxHostileFlags = TRUE;
    for (Kind = SYSCTX_KIND_COUNTER; Kind <= SYSCTX_KIND_TIMER && (Parts & 64) && Wow64; ++Kind)
    {
        char Name[96];

        RunRounds(Kind, Rounds / 5, NULL, &R);
        sprintf(Name, "%s, writes with IOPL and NT", Names[Kind]);
        CheckRounds(Name, &R, FALSE);
    }
    SysCtxHostileFlags = FALSE;

    /* The transitions that may still refuse: ERROR_RETRY, never another value */
    Handler = AddVectoredExceptionHandler(1, SysCtxHandler);
    for (Kind = SYSCTX_KIND_ALERTABLE; Kind <= SYSCTX_KIND_CALLBACK; ++Kind)
    {
        if (!(Parts & (1 << (Kind - 1)))) continue;
        if (Kind == SYSCTX_KIND_CALLBACK)
        {
            if (!LoadUser32())
            {
                skip("no user32\n");
                continue;
            }
            Class.lpfnWndProc = SysCtxWindowProc;
            Class.hInstance = GetModuleHandleW(NULL);
            Class.lpszClassName = L"SysCtxWindow";
            pRegisterClassW(&Class);
        }
        RunRounds(Kind, Rounds / 5, NULL, &R);
        /* (Under WoW64 a request during the delivery of an exception or an APC is answered from where the delivery
         * takes the context, and a write makes the delivery start again from it: no request is refused) */
        CheckRounds(Names[Kind], &R, FALSE);
        /* A thread that is not suspended is never refused */
        RunRunning(Kind, Rounds / 5, Names[Kind]);
    }
    if (Handler) RemoveVectoredExceptionHandler(Handler);
    if (pUnregisterClassW) pUnregisterClassW(L"SysCtxWindow", GetModuleHandleW(NULL));

    if ((Parts & 16) && Wow64) TestLayerTable(Rounds / 5);
    else if (Parts & 16) skip("Not under WoW64: the description of the layer's code is not tested\n");

    if (Parts & 32) TestDebuggerStep();
}

#else

#ifdef _M_AMD64
#include <ndk/pstypes.h>
#include <ndk/psfuncs.h>

/* The helper of the 32-bit test under WoW64: "get|set|flip PID TID VALUE OUTADDR OTHER" reads the LayerCode
 * pointer of thread TID's CPU area, writes it to OUTADDR in process PID and, for set, writes VALUE there; flip
 * writes VALUE and OTHER in turn until the event SysCtxFlipStop<PID> is set, then OTHER; copy puts a copy of the
 * gate and the sequences at VALUE and publishes a table of it. */
static int LayerHelper(char **Argv)
{
    ULONG Pid = strtoul(Argv[3], NULL, 0), Tid = strtoul(Argv[4], NULL, 0);
    ULONG64 Value = _strtoui64(Argv[5], NULL, 16), Out = _strtoui64(Argv[6], NULL, 16), Other = _strtoui64(Argv[7], NULL, 16);
    THREAD_BASIC_INFORMATION Basic;
    HANDLE Process, Thread, Stop = NULL;
    ULONG64 Cpu = 0, Old = 0;
    char Name[64];
    NTSTATUS Status;

    Process = OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION, FALSE, Pid);
    Thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, Tid);
    if (!Process || !Thread) return 2;
    Status = NtQueryInformationThread(Thread, ThreadBasicInformation, &Basic, sizeof(Basic), NULL);
    if (!NT_SUCCESS(Status)) return 3;
    if (!ReadProcessMemory(Process, (PUCHAR)Basic.TebBaseAddress + FIELD_OFFSET(TEB, TlsSlots) + sizeof(PVOID),
                           &Cpu, sizeof(Cpu), NULL) || !Cpu)
        return 4;
    if (!ReadProcessMemory(Process, (PVOID)(ULONG_PTR)(Cpu + 624), &Old, sizeof(Old), NULL)) return 5;
    if (!WriteProcessMemory(Process, (PVOID)(ULONG_PTR)Out, &Old, sizeof(Old), NULL)) return 6;
    if (!strcmp(Argv[2], "set"))
    {
        if (!WriteProcessMemory(Process, (PVOID)(ULONG_PTR)(Cpu + 624), &Value, sizeof(Value), NULL)) return 7;
    }
    else if (!strcmp(Argv[2], "copy"))
    {
        /* VALUE: 4 KB of executable memory of the process below 4 GB. Copy the gate there (patched to jump to the
         * copy of the entry) and 256 bytes from each sequence (each is shorter), then a table of the copy at
         * VALUE + 0x800 (the ranges of the real one), and publish it */
        struct { ULONG64 Range[5][2]; ULONG64 Gate, Entry, ServiceReturn, Return, SaveFp; } Layer;
        UCHAR Code[0x100];
        ULONG64 *Part;
        ULONG i;

        if (!Old || !ReadProcessMemory(Process, (PVOID)(ULONG_PTR)Old, &Layer, sizeof(Layer), NULL)) return 10;
        if (!ReadProcessMemory(Process, (PVOID)(ULONG_PTR)Layer.Gate, Code, 64, NULL)) return 11;
        *(ULONG *)(Code + 2) = (ULONG)(Value + 32);
        *(ULONG *)(Code + 32) = (ULONG)(Value + 16);
        *(ULONG64 UNALIGNED *)(Code + 18) = Value + 0x100;
        if (!WriteProcessMemory(Process, (PVOID)(ULONG_PTR)Value, Code, 64, NULL)) return 12;
        Layer.Gate = Value;
        for (i = 0, Part = &Layer.Entry; i < 4; ++i, ++Part)
        {
            if (!ReadProcessMemory(Process, (PVOID)(ULONG_PTR)*Part, Code, sizeof(Code), NULL)) return 13;
            *Part = Value + 0x100 * (i + 1);
            if (!WriteProcessMemory(Process, (PVOID)(ULONG_PTR)*Part, Code, sizeof(Code), NULL)) return 14;
        }
        if (!WriteProcessMemory(Process, (PVOID)(ULONG_PTR)(Value + 0x800), &Layer, sizeof(Layer), NULL)) return 15;
        Value += 0x800;
        if (!WriteProcessMemory(Process, (PVOID)(ULONG_PTR)(Cpu + 624), &Value, sizeof(Value), NULL)) return 16;
    }
    else if (!strcmp(Argv[2], "flip"))
    {
        _snprintf(Name, sizeof(Name), "SysCtxFlipStop%lu", Pid);
        Stop = OpenEventA(SYNCHRONIZE, FALSE, Name);
        if (!Stop) return 8;
        while (WaitForSingleObject(Stop, 0) == WAIT_TIMEOUT)
        {
            /* The writes fail once the test's process is gone: then there is no one to write for */
            if (!WriteProcessMemory(Process, (PVOID)(ULONG_PTR)(Cpu + 624), &Value, sizeof(Value), NULL) ||
                !WriteProcessMemory(Process, (PVOID)(ULONG_PTR)(Cpu + 624), &Other, sizeof(Other), NULL))
                return 9;
        }
        if (!WriteProcessMemory(Process, (PVOID)(ULONG_PTR)(Cpu + 624), &Other, sizeof(Other), NULL)) return 9;
        CloseHandle(Stop);
    }
    CloseHandle(Thread);
    CloseHandle(Process);
    return 0;
}
#endif

START_TEST(SuspendedSyscallContext)
{
#ifdef _M_AMD64
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);

    if (Argc >= 8 && (!strcmp(Argv[2], "get") || !strcmp(Argv[2], "set") || !strcmp(Argv[2], "flip") ||
                      !strcmp(Argv[2], "copy")))
        ExitProcess(LayerHelper(Argv));
#endif
    skip("The test is for 32-bit x86 threads (built with GCC)\n");
}

#endif
