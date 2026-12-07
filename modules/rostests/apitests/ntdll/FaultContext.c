/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Hardware faults on many threads at once: the exception record and the context are exact
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* Runtimes that turn hardware faults into language exceptions (the CLR's NullReferenceException and
   DivideByZeroException, the JVM's implicit null checks) decide from the exception record and the context
   whether a fault is one of theirs: the code, the access type and address (ExceptionInformation[0] and [1]), the
   exception address and the registers at the fault. A wrong address makes the CLR raise AccessViolationException
   and the JVM report a crash. Here several threads fault in a loop, near address 0 (no allocation there), on a
   no-access page and by dividing by zero, each with known values in the nonvolatile registers. A vectored
   handler checks every record and context exactly and continues after the faulting instruction, as the runtimes
   do; the registers are checked again after the continue. Meanwhile other threads commit, touch and release
   memory (page faults at other addresses on every processor) and start threads, and one thread suspends the
   faulting threads and reads, and in the last run also writes back, their context, as a garbage collector
   does. The amd64 kernel used to read CR2 again after the page fault handler, which could wait: the access
   violation then named the address of another thread's page fault. */

ULONG_PTR __cdecl FaultContextRun(ULONG_PTR Address, ULONG_PTR Seed, ULONG_PTR Mode);
extern UCHAR FaultContextLiveStart[], FaultContextFaultIp[], FaultContextFaultResume[];
extern UCHAR FaultContextDivideIp[], FaultContextDivideResume[], FaultContextLiveEnd[];

#define RUN_MS          3000
#define MAX_FAULTERS    32
#define MAX_NOISE       16
#define MAX_REPORTS     4

#ifdef _M_AMD64
#define CTX_PC(c)       ((c)->Rip)
#else
#define CTX_PC(c)       ((c)->Eip)
#endif

#ifndef CONTEXT_EXCEPTION_REQUEST
#define CONTEXT_EXCEPTION_REQUEST 0x40000000
#endif

static PUCHAR NoAccessPage;
static volatile LONG Stop, Reports;
static volatile LONG Faults, Divides, BadRecord, BadContext, BadResume, Suspends, BadSuspend;
static HANDLE Faulters[MAX_FAULTERS];
static ULONG FaulterCount;
static CHAR ReportText[MAX_REPORTS][200];

static VOID Report(volatile LONG *Counter, PCSTR Format, ...)
{
    LONG Index;
    va_list Args;

    InterlockedIncrement(Counter);
    Index = InterlockedIncrement(&Reports) - 1;
    if (Index >= MAX_REPORTS)
        return;
    va_start(Args, Format);
    _vsnprintf(ReportText[Index], sizeof(ReportText[Index]) - 1, Format, Args);
    va_end(Args);
}

/* The registers loaded from the seed (in rdx/edx) at the fault; returns a mask of those that differ */
static ULONG CheckRegisters(PCONTEXT Context)
{
    ULONG Mask = 0;
#ifdef _M_AMD64
    ULONG64 Seed = Context->Rdx;

    if (Context->Rbx != (Seed ^ 0x1111111111111111ULL)) Mask |= 1;
    if (Context->Rbp != (Seed ^ 0x2222222222222222ULL)) Mask |= 2;
    if (Context->Rsi != (Seed ^ 0x3333333333333333ULL)) Mask |= 4;
    if (Context->Rdi != (Seed ^ 0x4444444444444444ULL)) Mask |= 8;
    if (Context->R12 != (Seed ^ 0x5555555555555555ULL)) Mask |= 16;
    if (Context->R13 != (Seed ^ 0x6666666666666666ULL)) Mask |= 32;
    if (Context->R15 != (Seed ^ 0x7777777777777777ULL)) Mask |= 64;
    if (Context->R14 != Context->Rsp) Mask |= 128;
    if (((Context->ContextFlags & CONTEXT_FLOATING_POINT) == CONTEXT_FLOATING_POINT) && (Context->Xmm6.Low != Seed))
        Mask |= 256;
#else
    ULONG Seed = Context->Edx;

    if (Context->Ebx != (Seed ^ 0x11111111)) Mask |= 1;
    if (Context->Ebp != (Seed ^ 0x22222222)) Mask |= 2;
    if (Context->Esi != (Seed ^ 0x33333333)) Mask |= 4;
    if (Context->Edi != (Seed ^ 0x44444444)) Mask |= 8;
#endif
    return Mask;
}

static LONG CALLBACK FaultHandler(PEXCEPTION_POINTERS Pointers)
{
    PEXCEPTION_RECORD Record = Pointers->ExceptionRecord;
    PCONTEXT Context = Pointers->ContextRecord;
    ULONG_PTR Pc = CTX_PC(Context), Address, Value;
    ULONG Mask;

    if (Pc == (ULONG_PTR)FaultContextFaultIp)
    {
#ifdef _M_AMD64
        Address = Context->Rcx;
        Value = Context->Rax;
#else
        Address = Context->Ecx;
        Value = Context->Eax;
#endif
        InterlockedIncrement(&Faults);
        if ((Record->ExceptionCode != STATUS_ACCESS_VIOLATION) || (Record->ExceptionFlags != 0) ||
            (Record->ExceptionRecord != NULL) || (Record->ExceptionAddress != (PVOID)Pc) ||
            (Record->NumberParameters != 2) || (Record->ExceptionInformation[0] != 0) ||
            (Record->ExceptionInformation[1] != Address) || (Value != Address))
        {
            Report(&BadRecord, "read fault: code %lx flags %lx params %lu [0] %Ix [1] %p (expected %p) address %p pc %p",
                   Record->ExceptionCode, Record->ExceptionFlags, Record->NumberParameters,
                   Record->ExceptionInformation[0], (PVOID)Record->ExceptionInformation[1], (PVOID)Address,
                   Record->ExceptionAddress, (PVOID)Pc);
        }
        else if ((Mask = CheckRegisters(Context)) != 0)
        {
            Report(&BadContext, "read fault: registers %lx differ in the context", Mask);
        }
        CTX_PC(Context) = (ULONG_PTR)FaultContextFaultResume;
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    if (Pc == (ULONG_PTR)FaultContextDivideIp)
    {
        InterlockedIncrement(&Divides);
        if ((Record->ExceptionCode != STATUS_INTEGER_DIVIDE_BY_ZERO) || (Record->ExceptionFlags != 0) ||
            (Record->ExceptionRecord != NULL) || (Record->ExceptionAddress != (PVOID)Pc))
        {
            Report(&BadRecord, "divide: code %lx flags %lx address %p pc %p",
                   Record->ExceptionCode, Record->ExceptionFlags, Record->ExceptionAddress, (PVOID)Pc);
        }
        else if ((Mask = CheckRegisters(Context)) != 0)
        {
            Report(&BadContext, "divide: registers %lx differ in the context", Mask);
        }
        CTX_PC(Context) = (ULONG_PTR)FaultContextDivideResume;
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI FaultThread(PVOID Parameter)
{
    ULONG_PTR Id = (ULONG_PTR)Parameter, Round = 0, Seed, Mask;

    while (!Stop)
    {
        Seed = (Id << 24) ^ (Round * 0x9E3779B1u) ^ ((ULONG_PTR)GetTickCount() << 4);
        switch (Round % 4)
        {
            case 0:
            case 1:
                /* Like a field of a null object: no allocation in the first 64 KB */
                Mask = FaultContextRun(0x10 + 8 * ((Round >> 2) & 0x1ff), Seed, 0);
                break;
            case 2:
                Mask = FaultContextRun((ULONG_PTR)NoAccessPage + 16 * (Round & 0xff), Seed, 0);
                break;
            default:
                Mask = FaultContextRun(0, Seed, 1);
                break;
        }
        if (Mask)
            Report(&BadResume, "registers %Ix differ after the continue (fault kind %Iu)", Mask, Round % 4);
        Round++;
    }
    return 0;
}

static DWORD WINAPI NoiseThread(PVOID Parameter)
{
    while (!Stop)
    {
        volatile UCHAR *Memory = VirtualAlloc(NULL, 64 * PAGE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        ULONG i;

        if (!Memory)
            continue;
        for (i = 0; i < 64; i++)
            Memory[i * PAGE_SIZE] = 1;
        VirtualFree((PVOID)Memory, 0, MEM_RELEASE);
    }
    return 0;
}

static DWORD WINAPI EmptyThread(PVOID Parameter)
{
    return 0;
}

static DWORD WINAPI ChurnThread(PVOID Parameter)
{
    while (!Stop)
    {
        HANDLE Thread = CreateThread(NULL, 0, EmptyThread, NULL, 0, NULL);
        if (Thread)
        {
            WaitForSingleObject(Thread, INFINITE);
            CloseHandle(Thread);
        }
    }
    return 0;
}

static DWORD WINAPI SuspendThreadProc(PVOID Parameter)
{
    BOOL WriteBack = (Parameter != NULL);
    ULONG Round = 0;
    CONTEXT Context;
    ULONG_PTR Pc = 0;
    ULONG Mask;
    HANDLE Thread;
    BOOL Bad;

    /* The faulting threads stay runnable (they do not wait for anything), so a suspender of their
       priority gets few turns on a slow build (checked i386) and suspends hardly any of them. A higher
       priority makes it run when it wants; it sleeps for a tick now and then so that the faulting
       threads run on a single processor too. */
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    while (!Stop)
    {
        Thread = Faulters[Round++ % FaulterCount];
        if (SuspendThread(Thread) == (DWORD)-1)
            continue;
        Bad = FALSE;
        Mask = 0;
        RtlZeroMemory(&Context, sizeof(Context));
        Context.ContextFlags = CONTEXT_FULL | CONTEXT_EXCEPTION_REQUEST;
        if (GetThreadContext(Thread, &Context))
        {
            InterlockedIncrement(&Suspends);
            Pc = CTX_PC(&Context);
            /* Between loading the values and checking them (the faulting instructions are checked by the handler) */
            if ((Pc > (ULONG_PTR)FaultContextLiveStart) && (Pc < (ULONG_PTR)FaultContextLiveEnd) &&
                (Pc != (ULONG_PTR)FaultContextFaultIp) && (Pc != (ULONG_PTR)FaultContextDivideIp) &&
                (Mask = CheckRegisters(&Context)) != 0)
            {
                /* Reported after the resume: the target may hold a CRT lock */
                Bad = TRUE;
            }
            if (WriteBack)
            {
                Context.ContextFlags = CONTEXT_FULL;
                SetThreadContext(Thread, &Context);
            }
        }
        ResumeThread(Thread);
        if (Bad)
            Report(&BadSuspend, "suspended at %p: registers %lx differ", (PVOID)Pc, Mask);
        if ((Round & 15) == 0)
            Sleep(1);
    }
    return 0;
}

static BOOL RunThreads(PCSTR Name, BOOL Noise, ULONG SuspendMode)
{
    HANDLE Threads[MAX_FAULTERS + MAX_NOISE + 2];
    ULONG Count = 0, NoiseCount, i, Processors;
    SYSTEM_INFO SystemInfo;
    DWORD Wait;
    LONG Shown;
    BOOL Stopped = TRUE;

    GetSystemInfo(&SystemInfo);
    Processors = SystemInfo.dwNumberOfProcessors;
    FaulterCount = min(max(2 * Processors, 4), MAX_FAULTERS);
    NoiseCount = Noise ? min(max(Processors, 2), MAX_NOISE) : 0;
    Stop = Reports = 0;
    Faults = Divides = BadRecord = BadContext = BadResume = Suspends = BadSuspend = 0;

    for (i = 0; i < FaulterCount; i++)
    {
        Faulters[i] = Threads[Count] = CreateThread(NULL, 0, FaultThread, (PVOID)(ULONG_PTR)i, 0, NULL);
        ok(Threads[Count] != NULL, "%s: CreateThread failed: %lu\n", Name, GetLastError());
        if (!Threads[Count])
            break;
        Count++;
    }
    FaulterCount = Count;
    for (i = 0; i < NoiseCount && FaulterCount; i++)
    {
        Threads[Count] = CreateThread(NULL, 0, NoiseThread, NULL, 0, NULL);
        if (Threads[Count])
            Count++;
    }
    if (Noise && FaulterCount)
    {
        Threads[Count] = CreateThread(NULL, 0, ChurnThread, NULL, 0, NULL);
        if (Threads[Count])
            Count++;
    }
    if (SuspendMode && FaulterCount)
    {
        Threads[Count] = CreateThread(NULL, 0, SuspendThreadProc, (PVOID)(ULONG_PTR)(SuspendMode > 1), 0, NULL);
        if (Threads[Count])
            Count++;
    }

    if (Count)
    {
        Sleep(RUN_MS);

        /* The suspender competes for the processors with the faulting threads.
           Where every exception goes to the kernel debugger first (checked
           builds), it may not get a thread in the time above: give it more, up to
           three times as long, to check at least a few suspended threads. */
        for (i = 0; SuspendMode && (Suspends < 10) && (i < 3 * RUN_MS / 100); i++)
            Sleep(100);
        Stop = 1;
        Wait = WaitForMultipleObjects(Count, Threads, TRUE, 60000);
        Stopped = (Wait == WAIT_OBJECT_0);
        ok(Stopped, "%s: the threads did not stop: %lu\n", Name, Wait);
    }
    else
    {
        Stop = 1;
    }
    for (i = 0; i < Count; i++)
        CloseHandle(Threads[i]);

    Shown = min(Reports, MAX_REPORTS);
    for (i = 0; i < (ULONG)Shown; i++)
        trace("%s: %s\n", Name, ReportText[i]);
    trace("%s: %lu faulting threads, %lu noise threads, %ld read faults, %ld divides, %ld suspensions\n",
          Name, FaulterCount, NoiseCount, Faults, Divides, Suspends);
    ok(Faults > 0 && Divides > 0, "%s: no faults (%ld, %ld)\n", Name, Faults, Divides);
    ok(BadRecord == 0, "%s: %ld of %ld exception records were wrong\n", Name, BadRecord, Faults + Divides);
    ok(BadContext == 0, "%s: %ld contexts at the fault were wrong\n", Name, BadContext);
    ok(BadResume == 0, "%s: %ld continues lost registers\n", Name, BadResume);
    if (SuspendMode)
    {
        ok(Suspends > 0, "%s: no thread was suspended\n", Name);
        ok(BadSuspend == 0, "%s: %ld contexts of suspended threads were wrong\n", Name, BadSuspend);
    }
    return Stopped;
}

/* The exception record of the three kinds of access violation (checked on Windows 10 22H2, x64 and 32-bit
   under WOW64): ExceptionInformation[0] is 0 for a read, 1 for a write and 8 for an instruction fetch,
   [1] is the address, there are two parameters and no flags. A process with DEP reports a fetch from a
   page that is not executable (or not accessible, or at address 0) as 8 (the 32-bit process of the test
   opts in with /NXCOMPAT, which is what makes DEP apply to it under the default policy). */
#ifndef PF_NX_ENABLED
#define PF_NX_ENABLED 12
#endif

typedef VOID (__cdecl *ACCESS_FN)(ULONG_PTR);

static volatile LONG AccessArmed;
static volatile DWORD AccessThread;
static struct
{
    LONG Got;
    ULONG Code, Flags, Parameters;
    ULONG_PTR Information[2];
} AccessRecord;

static LONG CALLBACK AccessHandler(PEXCEPTION_POINTERS Pointers)
{
    PEXCEPTION_RECORD Record = Pointers->ExceptionRecord;
    PCONTEXT Context = Pointers->ContextRecord;
    PULONG_PTR Stack;

    if (!AccessArmed || (GetCurrentThreadId() != AccessThread))
        return EXCEPTION_CONTINUE_SEARCH;

    AccessRecord.Got = 1;
    AccessRecord.Code = Record->ExceptionCode;
    AccessRecord.Flags = Record->ExceptionFlags;
    AccessRecord.Parameters = Record->NumberParameters;
    AccessRecord.Information[0] = Record->ExceptionInformation[0];
    AccessRecord.Information[1] = Record->ExceptionInformation[1];

    /* Every case faults at the first instruction after a call that pushes nothing: return to the caller */
#ifdef _M_AMD64
    Stack = (PULONG_PTR)Context->Rsp;
    Context->Rip = Stack[0];
    Context->Rsp += sizeof(ULONG_PTR);
#else
    Stack = (PULONG_PTR)Context->Esp;
    Context->Eip = Stack[0];
    Context->Esp += sizeof(ULONG_PTR);
#endif
    return EXCEPTION_CONTINUE_EXECUTION;
}

static VOID CheckAccess(PCSTR Name, ACCESS_FN Function, ULONG_PTR Argument, ULONG_PTR Address, ULONG_PTR Type)
{
    RtlZeroMemory(&AccessRecord, sizeof(AccessRecord));
    AccessThread = GetCurrentThreadId();
    AccessArmed = 1;
    Function(Argument);
    AccessArmed = 0;

    ok(AccessRecord.Got == 1, "%s: no access violation\n", Name);
    if (!AccessRecord.Got)
        return;
    ok(AccessRecord.Code == STATUS_ACCESS_VIOLATION, "%s: code %lx\n", Name, AccessRecord.Code);
    ok(AccessRecord.Flags == 0, "%s: flags %lx\n", Name, AccessRecord.Flags);
    ok(AccessRecord.Parameters == 2, "%s: %lu parameters\n", Name, AccessRecord.Parameters);
    ok(AccessRecord.Information[0] == Type, "%s: access type %Iu, expected %Iu\n", Name, AccessRecord.Information[0], Type);
    ok(AccessRecord.Information[1] == Address, "%s: address %Ix, expected %Ix\n", Name, AccessRecord.Information[1], Address);
}

static VOID TestAccessTypes(VOID)
{
#ifdef _M_AMD64
    static const UCHAR ReadCode[] = { 0x48, 0x8B, 0x01, 0xC3 };     /* mov rax, [rcx]; ret */
    static const UCHAR WriteCode[] = { 0x48, 0x89, 0x01, 0xC3 };    /* mov [rcx], rax; ret */
#else
    static const UCHAR ReadCode[] = { 0x8B, 0x4C, 0x24, 0x04, 0x8B, 0x01, 0xC3 };   /* mov ecx, [esp+4]; mov eax, [ecx]; ret */
    static const UCHAR WriteCode[] = { 0x8B, 0x4C, 0x24, 0x04, 0x89, 0x01, 0xC3 };  /* mov ecx, [esp+4]; mov [ecx], eax; ret */
#endif
    PUCHAR Code, Data, ReadOnly, NoAccess;
    PIMAGE_NT_HEADERS NtHeaders;
    PVOID Handler;
    BOOL Dep;

    Code = VirtualAlloc(NULL, PAGE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    Data = VirtualAlloc(NULL, PAGE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ReadOnly = VirtualAlloc(NULL, PAGE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READONLY);
    NoAccess = VirtualAlloc(NULL, PAGE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS);
    ok(Code && Data && ReadOnly && NoAccess, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!(Code && Data && ReadOnly && NoAccess))
        return;
    RtlCopyMemory(Code, ReadCode, sizeof(ReadCode));
    RtlCopyMemory(Code + 32, WriteCode, sizeof(WriteCode));
    Data[0] = 0xC3;     /* ret: executable only if the page were */

    Handler = AddVectoredExceptionHandler(TRUE, AccessHandler);
    ok(Handler != NULL, "AddVectoredExceptionHandler failed\n");
    if (!Handler)
        return;

    CheckAccess("read at 0x10", (ACCESS_FN)Code, 0x10, 0x10, 0);
    CheckAccess("read of a no-access page", (ACCESS_FN)Code, (ULONG_PTR)NoAccess + 8, (ULONG_PTR)NoAccess + 8, 0);
    CheckAccess("write at 0x10", (ACCESS_FN)(Code + 32), 0x10, 0x10, 1);
    CheckAccess("write to a no-access page", (ACCESS_FN)(Code + 32), (ULONG_PTR)NoAccess + 8, (ULONG_PTR)NoAccess + 8, 1);
    CheckAccess("write to a read-only page", (ACCESS_FN)(Code + 32), (ULONG_PTR)ReadOnly + 8, (ULONG_PTR)ReadOnly + 8, 1);

    /* DEP applies to a process whose image opts in, with the default policy (the x64 kernel and the
       processors without NX need no check) */
    NtHeaders = RtlImageNtHeader(GetModuleHandleW(NULL));
    Dep = IsProcessorFeaturePresent(PF_NX_ENABLED) &&
          (SharedUserData->NXSupportPolicy != NX_SUPPORT_POLICY_ALWAYSOFF) &&
          ((SharedUserData->NXSupportPolicy != NX_SUPPORT_POLICY_OPTIN) ||
           (NtHeaders && (NtHeaders->OptionalHeader.DllCharacteristics & IMAGE_DLLCHARACTERISTICS_NX_COMPAT)));
    if (Dep)
    {
        CheckAccess("execute a data page", (ACCESS_FN)Data, 0, (ULONG_PTR)Data, 8);
        CheckAccess("execute a no-access page", (ACCESS_FN)NoAccess, 0, (ULONG_PTR)NoAccess, 8);
        CheckAccess("execute at 0", (ACCESS_FN)0, 0, 0, 8);
    }
    else
    {
        skip("DEP does not apply to this process\n");
    }

    RemoveVectoredExceptionHandler(Handler);
    VirtualFree(Code, 0, MEM_RELEASE);
    VirtualFree(Data, 0, MEM_RELEASE);
    VirtualFree(ReadOnly, 0, MEM_RELEASE);
    VirtualFree(NoAccess, 0, MEM_RELEASE);
}

START_TEST(FaultContext)
{
    PVOID Handler;

    TestAccessTypes();

    NoAccessPage = VirtualAlloc(NULL, PAGE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS);
    ok(NoAccessPage != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!NoAccessPage)
        return;

    Handler = AddVectoredExceptionHandler(TRUE, FaultHandler);
    ok(Handler != NULL, "AddVectoredExceptionHandler failed\n");
    if (!Handler)
        return;

    /* After a timeout the threads may still run: keep Stop set, skip the rest and keep the handler and the page */
    if (RunThreads("faults", FALSE, 0) &&
        RunThreads("faults+paging", TRUE, 0) &&
        RunThreads("faults+paging+suspend", TRUE, 2))
    {
        RemoveVectoredExceptionHandler(Handler);
        VirtualFree(NoAccessPage, 0, MEM_RELEASE);
    }
}
