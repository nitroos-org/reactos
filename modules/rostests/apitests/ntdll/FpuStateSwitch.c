/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Test that every thread keeps its own x87/MMX/SSE state across context switches
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#if defined(_M_IX86) || defined(_M_AMD64)

/*
 * Each check loads a state of its own into the processor (x87 control, status
 * and tag words, ST0-7, MXCSR and the XMM registers), lets other threads run
 * on the same processor, and then compares what it holds with what it loaded.
 * A kernel that does not switch the legacy floating point state (amd64 on a
 * processor without XSAVE did not) hands a thread the x87 registers of the
 * thread that ran before it, in this or in another process.
 */

typedef struct DECLSPEC_ALIGN(16) _FPU_AREAS
{
    XSAVE_FORMAT Load;      /* state the round loads */
    XSAVE_FORMAT Result;    /* state the processor holds after the switches */
    XSAVE_FORMAT Saved;     /* the caller's state, put back at the end */
} FPU_AREAS, *PFPU_AREAS;

C_ASSERT(FIELD_OFFSET(FPU_AREAS, Result) == 512);
C_ASSERT(FIELD_OFFSET(FPU_AREAS, Saved) == 1024);

typedef VOID (NTAPI *PFPU_SWITCH_ROUTINE)(PVOID Context);

VOID __cdecl FpuSwitchRound(PFPU_AREAS Areas, ULONG Count, PFPU_SWITCH_ROUTINE Switch, PVOID Context);
VOID __cdecl FpuSaveState(PXSAVE_FORMAT Area);

#define FPU_ROUNDS          20
#define FPU_SWITCHES        50
#define FPU_WAIT_MS         10000

/* Child exit codes besides the number of rounds that did not keep their state */
#define CHILD_BAD_ARGS      0x100
#define CHILD_SYNC_FAILED   0x101

#ifdef _M_AMD64
#define FPU_FIRST_KEPT_XMM  6   /* XMM6-15 are non-volatile across calls */
#define FPU_XMM_COUNT       16
#else
#define FPU_FIRST_KEPT_XMM  8   /* none: every XMM register is volatile on x86 */
#define FPU_XMM_COUNT       8
#endif

/*
 * Fills a state from a seed. All x87 exceptions stay masked and the status
 * word has no exception summary bit, so no x87 instruction can fault on it.
 */
static
VOID
FillPattern(
    _Out_ PXSAVE_FORMAT Area,
    _In_ UCHAR Seed)
{
    static const USHORT ControlWords[] = { 0x0F7F, 0x077F, 0x0B7F, 0x037F, 0x0E7F };
    static const USHORT StatusWords[] = { 0x5D00, 0x2A20, 0x4508, 0x1210, 0x3B04 };
    static const ULONG MxCsrs[] = { 0x3F80, 0x5F80, 0x7F80, 0x1FA0, 0x9F80 };
    ULONG i, j;

    RtlZeroMemory(Area, sizeof(*Area));
    Area->ControlWord = ControlWords[Seed % ARRAYSIZE(ControlWords)];
    Area->StatusWord = StatusWords[Seed % ARRAYSIZE(StatusWords)];
    Area->TagWord = (UCHAR)(0xA5 ^ (Seed * 0x1F)) | 1;
    Area->MxCsr = MxCsrs[Seed % ARRAYSIZE(MxCsrs)];

    for (i = 0; i < 8; i++)
    {
        PUCHAR Reg = (PUCHAR)&Area->FloatRegisters[i];
        for (j = 0; j < 10; j++)
            Reg[j] = (UCHAR)(Seed * 0x35 + i * 0x11 + j + 1);
    }

    for (i = 0; i < FPU_XMM_COUNT; i++)
    {
        PUCHAR Reg = (PUCHAR)&Area->XmmRegisters[i];
        for (j = 0; j < 16; j++)
            Reg[j] = (UCHAR)(Seed * 0x53 + i * 0x17 + j * 3 + 7);
    }
}

/* Counts the parts of the state that are not what the round loaded */
static
ULONG
CompareState(
    _In_ const XSAVE_FORMAT *Expected,
    _In_ const XSAVE_FORMAT *Actual,
    _In_ PCSTR What,
    _In_ BOOLEAN Report)
{
    ULONG Mismatches = 0, i;

    if (Actual->ControlWord != Expected->ControlWord)
    {
        Mismatches++;
        if (Report) trace("%s: control word 0x%04x, expected 0x%04x\n", What, Actual->ControlWord, Expected->ControlWord);
    }
    if (Actual->StatusWord != Expected->StatusWord)
    {
        Mismatches++;
        if (Report) trace("%s: status word 0x%04x, expected 0x%04x\n", What, Actual->StatusWord, Expected->StatusWord);
    }
    if (Actual->TagWord != Expected->TagWord)
    {
        Mismatches++;
        if (Report) trace("%s: tag word 0x%02x, expected 0x%02x\n", What, Actual->TagWord, Expected->TagWord);
    }
    if (Actual->MxCsr != Expected->MxCsr)
    {
        Mismatches++;
        if (Report) trace("%s: MXCSR 0x%08lx, expected 0x%08lx\n", What, Actual->MxCsr, Expected->MxCsr);
    }
    for (i = 0; i < 8; i++)
    {
        if (memcmp(&Actual->FloatRegisters[i], &Expected->FloatRegisters[i], 10) != 0)
        {
            Mismatches++;
            if (Report) trace("%s: ST/MM register %lu is not the loaded value\n", What, i);
        }
    }
    for (i = FPU_FIRST_KEPT_XMM; i < FPU_XMM_COUNT; i++)
    {
        if (memcmp(&Actual->XmmRegisters[i], &Expected->XmmRegisters[i], 16) != 0)
        {
            Mismatches++;
            if (Report) trace("%s: XMM%lu is not the loaded value\n", What, i);
        }
    }
    return Mismatches;
}

/* Pins the process to one processor, so its threads and the child take turns there */
static
DWORD_PTR
PinToOneProcessor(VOID)
{
    DWORD_PTR ProcessMask = 0, SystemMask = 0, One;

    if (!GetProcessAffinityMask(GetCurrentProcess(), &ProcessMask, &SystemMask) || ProcessMask == 0)
        return 0;
    One = ProcessMask & (~ProcessMask + 1);
    if (!SetProcessAffinityMask(GetCurrentProcess(), One))
        return 0;
    return ProcessMask;
}

/* Ping-pong between two threads: wake the other one, wait for the turn */
typedef struct _PINGPONG
{
    HANDLE Other;
    HANDLE Mine;
    volatile LONG Failed;
} PINGPONG, *PPINGPONG;

static
VOID
NTAPI
PingPongSwitch(
    _In_ PVOID Context)
{
    PPINGPONG PingPong = Context;

    /* Once a turn was lost, finish quickly instead of waiting out every switch */
    if (PingPong->Failed)
        return;
    if (SignalObjectAndWait(PingPong->Other, PingPong->Mine, FPU_WAIT_MS, FALSE) != WAIT_OBJECT_0)
        InterlockedExchange(&PingPong->Failed, 1);
}

/*
 * One side of the ping-pong. The side that starts (First) wakes the other
 * one in its first switch; the other side waits for that before its rounds,
 * and the starting side gives it a last turn after its own rounds.
 * Returns the number of rounds whose state was not kept.
 */
static
ULONG
RunPingPongSide(
    _Inout_ PFPU_AREAS Areas,
    _Inout_ PPINGPONG PingPong,
    _In_ UCHAR Seed,
    _In_ BOOLEAN First,
    _In_ PCSTR What)
{
    ULONG Round, BadRounds = 0;

    if (!First && WaitForSingleObject(PingPong->Mine, FPU_WAIT_MS) != WAIT_OBJECT_0)
    {
        InterlockedExchange(&PingPong->Failed, 1);
        return 0;
    }

    for (Round = 0; Round < FPU_ROUNDS && !PingPong->Failed; Round++)
    {
        FillPattern(&Areas->Load, (UCHAR)(Seed + Round));
        RtlFillMemory(&Areas->Result, sizeof(Areas->Result), 0xCC);
        FpuSwitchRound(Areas, FPU_SWITCHES, PingPongSwitch, PingPong);
        if (CompareState(&Areas->Load, &Areas->Result, What, BadRounds == 0) != 0)
            BadRounds++;
    }

    if (First)
        SetEvent(PingPong->Other);
    return BadRounds;
}

/* Two threads of this process take turns on one processor */
static FPU_AREAS ThreadAreas[2];
static PINGPONG ThreadPingPong[2];

static
DWORD
WINAPI
SecondThread(
    _In_ LPVOID Parameter)
{
    UNREFERENCED_PARAMETER(Parameter);
    return RunPingPongSide(&ThreadAreas[1], &ThreadPingPong[1], 0x40, FALSE, "second thread");
}

static
VOID
TestTwoThreads(VOID)
{
    HANDLE Events[2], Thread;
    DWORD BadSecond = 0;
    ULONG BadFirst;

    Events[0] = CreateEventW(NULL, FALSE, FALSE, NULL);
    Events[1] = CreateEventW(NULL, FALSE, FALSE, NULL);
    ok(Events[0] != NULL && Events[1] != NULL, "CreateEventW failed: %lu\n", GetLastError());
    if (!Events[0] || !Events[1])
        return;

    ThreadPingPong[0].Mine = ThreadPingPong[1].Other = Events[0];
    ThreadPingPong[0].Other = ThreadPingPong[1].Mine = Events[1];
    ThreadPingPong[0].Failed = ThreadPingPong[1].Failed = 0;

    Thread = CreateThread(NULL, 0, SecondThread, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (Thread)
    {
        BadFirst = RunPingPongSide(&ThreadAreas[0], &ThreadPingPong[0], 0x10, TRUE, "first thread");
        ok(WaitForSingleObject(Thread, FPU_WAIT_MS * 3) == WAIT_OBJECT_0, "The second thread did not finish\n");
        GetExitCodeThread(Thread, &BadSecond);
        CloseHandle(Thread);

        ok(!ThreadPingPong[0].Failed && !ThreadPingPong[1].Failed, "The threads lost their turns\n");
        ok(BadFirst == 0, "First thread: %lu of %u rounds did not keep their own state\n", BadFirst, FPU_ROUNDS);
        ok(BadSecond == 0, "Second thread: %lu of %u rounds did not keep their own state\n", BadSecond, FPU_ROUNDS);
    }

    CloseHandle(Events[0]);
    CloseHandle(Events[1]);
}

/* A thread of this process and a thread of a child process take turns on one processor */
static FPU_AREAS ProcessAreas;
static PINGPONG ProcessPingPong;

static
VOID
RunChild(
    _In_ HANDLE ParentEvent,
    _In_ HANDLE ChildEvent)
{
    ULONG BadRounds;

    if (!PinToOneProcessor())
        ExitProcess(CHILD_BAD_ARGS);

    ProcessPingPong.Other = ParentEvent;
    ProcessPingPong.Mine = ChildEvent;
    ProcessPingPong.Failed = 0;
    BadRounds = RunPingPongSide(&ProcessAreas, &ProcessPingPong, 0x80, FALSE, "child process");
    ExitProcess(ProcessPingPong.Failed ? CHILD_SYNC_FAILED : BadRounds);
}

static
VOID
TestTwoProcesses(
    _In_ DWORD_PTR OneProcessor)
{
    SECURITY_ATTRIBUTES Inherit = { sizeof(Inherit), NULL, TRUE };
    STARTUPINFOA StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    CHAR Path[MAX_PATH], CommandLine[MAX_PATH + 64];
    HANDLE ParentEvent, ChildEvent;
    DWORD ExitCode = 0, Wait;
    ULONG BadParent;

    ParentEvent = CreateEventW(&Inherit, FALSE, FALSE, NULL);
    ChildEvent = CreateEventW(&Inherit, FALSE, FALSE, NULL);
    ok(ParentEvent != NULL && ChildEvent != NULL, "CreateEventW failed: %lu\n", GetLastError());
    if (!ParentEvent || !ChildEvent)
        return;

    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    /* Handle values fit into 32 bits, also for a 64-bit process */
    StringCbPrintfA(CommandLine, sizeof(CommandLine), "\"%s\" FpuStateSwitch child %lu %lu",
                    Path, (ULONG)(ULONG_PTR)ParentEvent, (ULONG)(ULONG_PTR)ChildEvent);

    /* The child pins itself to the same processor: CREATE_SUSPENDED lets us place it first */
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        ok(FALSE, "CreateProcessA failed: %lu\n", GetLastError());
        CloseHandle(ParentEvent);
        CloseHandle(ChildEvent);
        return;
    }
    ok(SetProcessAffinityMask(ProcessInfo.hProcess, OneProcessor), "SetProcessAffinityMask failed: %lu\n", GetLastError());
    ResumeThread(ProcessInfo.hThread);

    ProcessPingPong.Other = ChildEvent;
    ProcessPingPong.Mine = ParentEvent;
    ProcessPingPong.Failed = 0;
    BadParent = RunPingPongSide(&ProcessAreas, &ProcessPingPong, 0x20, TRUE, "parent process");

    Wait = WaitForSingleObject(ProcessInfo.hProcess, FPU_WAIT_MS * 3);
    ok(Wait == WAIT_OBJECT_0, "The child did not finish: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
    {
        TerminateProcess(ProcessInfo.hProcess, 1);
        WaitForSingleObject(ProcessInfo.hProcess, INFINITE);
    }
    GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);

    ok(!ProcessPingPong.Failed, "The parent lost its turns\n");
    ok(ExitCode != CHILD_BAD_ARGS && ExitCode != CHILD_SYNC_FAILED, "The child could not take turns: 0x%lx\n", ExitCode);
    ok(BadParent == 0, "Parent: %lu of %u rounds did not keep their own state\n", BadParent, FPU_ROUNDS);
    ok(ExitCode == 0, "Child: %lu of %u rounds did not keep their own state\n", ExitCode, FPU_ROUNDS);

    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
    CloseHandle(ParentEvent);
    CloseHandle(ChildEvent);
}

/*
 * A new thread starts with the initial state (FNINIT control word with
 * double precision, empty x87 stack, default MXCSR), never with the
 * registers of the thread that ran before it on the processor.
 */
static XSAVE_FORMAT NewThreadState;
static FPU_AREAS CreatorAreas;

static
DWORD
WINAPI
NewThreadProc(
    _In_ LPVOID Parameter)
{
    UNREFERENCED_PARAMETER(Parameter);
    FpuSaveState(&NewThreadState);
    return 0;
}

static
VOID
NTAPI
CreateAndWaitSwitch(
    _In_ PVOID Context)
{
    HANDLE Thread;
    PBOOLEAN Created = Context;

    Thread = CreateThread(NULL, 0, NewThreadProc, NULL, 0, NULL);
    if (!Thread)
        return;
    *Created = WaitForSingleObject(Thread, FPU_WAIT_MS) == WAIT_OBJECT_0;
    CloseHandle(Thread);
}

static
VOID
TestNewThread(VOID)
{
    BOOLEAN Created = FALSE;
    ULONG i, SameRegisters = 0;

    FillPattern(&CreatorAreas.Load, 0x33);
    RtlFillMemory(&NewThreadState, sizeof(NewThreadState), 0xCC);
    FpuSwitchRound(&CreatorAreas, 1, CreateAndWaitSwitch, &Created);
    ok(Created, "The new thread did not run: %lu\n", GetLastError());
    if (!Created)
        return;

    ok_eq_hex(NewThreadState.ControlWord, 0x027F);
    ok_eq_hex(NewThreadState.StatusWord, 0x0000);
    ok_eq_hex(NewThreadState.TagWord, 0x00);
    ok_eq_hex(NewThreadState.MxCsr, 0x1F80);
    for (i = 0; i < 8; i++)
    {
        if (memcmp(&NewThreadState.FloatRegisters[i], &CreatorAreas.Load.FloatRegisters[i], 10) == 0)
            SameRegisters++;
    }
    ok(SameRegisters == 0, "The new thread started with %lu x87 registers of its creator\n", SameRegisters);

    /* The creator's own state stayed its own while the new thread ran */
    ok(CompareState(&CreatorAreas.Load, &CreatorAreas.Result, "creator", TRUE) == 0,
       "The creator did not keep its own state\n");
}

START_TEST(FpuStateSwitch)
{
    DWORD_PTR OriginalMask, OneProcessor = 0, SystemMask;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 5 && !strcmp(argv[2], "child"))
    {
        RunChild((HANDLE)(ULONG_PTR)strtoul(argv[3], NULL, 10),
                 (HANDLE)(ULONG_PTR)strtoul(argv[4], NULL, 10));
        return;
    }

    OriginalMask = PinToOneProcessor();
    ok(OriginalMask != 0, "Could not pin the process to one processor: %lu\n", GetLastError());
    if (!OriginalMask)
        return;
    GetProcessAffinityMask(GetCurrentProcess(), &OneProcessor, &SystemMask);

    TestNewThread();
    TestTwoThreads();
    TestTwoProcesses(OneProcessor);

    /* Back to all the processors the process had */
    SetProcessAffinityMask(GetCurrentProcess(), OriginalMask);
}

#else

START_TEST(FpuStateSwitch)
{
    skip("x86 and x64 only\n");
}

#endif
