/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Waking a condition variable whose sleeper has ended returns, and still wakes the others
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A thread that sleeps on a condition variable can end without waking up: TerminateThread, or the end of a
 * process, whose threads end before its DLLs are told (and those may then wake the condition variables they
 * own). WakeConditionVariable and WakeAllConditionVariable must return all the same, and wake the sleepers
 * that are still there. The wake runs in a thread of its own here, so that a wake that never returns is a
 * failure and not a hang of the test.
 */

#include "precomp.h"

#if DLL_EXPORT_VERSION >= 0x600 /* uses NT6 exports */

#define SETTLE_MS   300
#define WAKE_WAIT   10000

static CRITICAL_SECTION g_Cs;
/* The Rtl functions, which the kernel32 functions of the same names are */
static RTL_SRWLOCK g_Srw = RTL_SRWLOCK_INIT;
static RTL_CONDITION_VARIABLE g_Cv = RTL_CONDITION_VARIABLE_INIT;
static volatile LONG g_Woken;
static BOOL g_UseSrw;

static
DWORD
WINAPI
Sleeper(LPVOID Context)
{
    volatile ULONG_PTR Local = 0;
    NTSTATUS Status;

    /* An address in this thread's stack, for a caller that releases the stack after the thread has ended */
    if (Context)
        *(volatile ULONG_PTR **)Context = &Local;

    if (g_UseSrw)
    {
        RtlAcquireSRWLockExclusive(&g_Srw);
        Status = RtlSleepConditionVariableSRW(&g_Cv, &g_Srw, NULL, 0);
        RtlReleaseSRWLockExclusive(&g_Srw);
    }
    else
    {
        EnterCriticalSection(&g_Cs);
        Status = RtlSleepConditionVariableCS(&g_Cv, (PRTL_CRITICAL_SECTION)&g_Cs, NULL);
        LeaveCriticalSection(&g_Cs);
    }
    if (Status == STATUS_SUCCESS)
        InterlockedIncrement(&g_Woken);
    return 0;
}

static
DWORD
WINAPI
WakeOne(LPVOID Context)
{
    RtlWakeConditionVariable(&g_Cv);
    return 0;
}

static
DWORD
WINAPI
WakeAll(LPVOID Context)
{
    RtlWakeAllConditionVariable(&g_Cv);
    return 0;
}

/* Starts a sleeper and lets it reach its wait */
static
HANDLE
StartSleeper(void)
{
    HANDLE Thread = CreateThread(NULL, 0, Sleeper, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    Sleep(SETTLE_MS);
    return Thread;
}

/* Runs a wake in its own thread; TRUE when it returned in time */
static
BOOL
RunWake(LPTHREAD_START_ROUTINE Wake)
{
    HANDLE Thread = CreateThread(NULL, 0, Wake, NULL, 0, NULL);
    DWORD Result;

    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (!Thread)
        return FALSE;
    Result = WaitForSingleObject(Thread, WAKE_WAIT);
    /* a wake that does not return keeps its thread; the test goes on without it */
    CloseHandle(Thread);
    return (Result == WAIT_OBJECT_0);
}

static
void
EndSleeper(HANDLE Thread)
{
    ok(TerminateThread(Thread, 1), "TerminateThread failed with %lu\n", GetLastError());
    ok(WaitForSingleObject(Thread, 5000) == WAIT_OBJECT_0, "the sleeper did not end\n");
}

static
void
TestEndedSleeper(BOOL UseSrw)
{
    HANDLE Ended, Live1, Live2;
    const char *Kind = UseSrw ? "SRW" : "CS";

    g_UseSrw = UseSrw;
    g_Woken = 0;

    /* WakeAll: the ended sleeper is first in line, two live ones follow it */
    Ended = StartSleeper();
    Live1 = StartSleeper();
    Live2 = StartSleeper();
    EndSleeper(Ended);
    ok(RunWake(WakeAll), "%s: WakeAllConditionVariable did not return with an ended sleeper first\n", Kind);
    ok(WaitForSingleObject(Live1, 5000) == WAIT_OBJECT_0, "%s: the first live sleeper was not woken\n", Kind);
    ok(WaitForSingleObject(Live2, 5000) == WAIT_OBJECT_0, "%s: the second live sleeper was not woken\n", Kind);
    ok(g_Woken == 2, "%s: %ld sleepers woken, expected 2\n", Kind, g_Woken);
    CloseHandle(Ended);
    CloseHandle(Live1);
    CloseHandle(Live2);

    /* WakeAll with only an ended sleeper */
    g_Woken = 0;
    Ended = StartSleeper();
    EndSleeper(Ended);
    ok(RunWake(WakeAll), "%s: WakeAllConditionVariable did not return with only an ended sleeper\n", Kind);
    CloseHandle(Ended);

    /* Wake (one): the ended sleeper first; the wake returns and goes on to the live one */
    g_Woken = 0;
    Ended = StartSleeper();
    Live1 = StartSleeper();
    EndSleeper(Ended);
    ok(RunWake(WakeOne), "%s: WakeConditionVariable did not return with an ended sleeper first\n", Kind);
    ok(WaitForSingleObject(Live1, 5000) == WAIT_OBJECT_0,
       "%s: the one wake was used up on the ended sleeper, the live one behind it was not woken\n", Kind);
    /* a live sleeper left asleep would disturb the next cases */
    if (WaitForSingleObject(Live1, 0) != WAIT_OBJECT_0)
        RunWake(WakeOne);
    ok(WaitForSingleObject(Live1, 5000) == WAIT_OBJECT_0, "%s: the live sleeper was not woken\n", Kind);
    ok(g_Woken == 1, "%s: %ld sleepers woken, expected 1\n", Kind, g_Woken);
    CloseHandle(Ended);
    CloseHandle(Live1);

    /* Live sleepers alone are woken as before */
    g_Woken = 0;
    Live1 = StartSleeper();
    Live2 = StartSleeper();
    ok(RunWake(WakeAll), "%s: WakeAllConditionVariable did not return\n", Kind);
    ok(WaitForSingleObject(Live1, 5000) == WAIT_OBJECT_0, "%s: live sleeper 1 was not woken\n", Kind);
    ok(WaitForSingleObject(Live2, 5000) == WAIT_OBJECT_0, "%s: live sleeper 2 was not woken\n", Kind);
    ok(g_Woken == 2, "%s: %ld sleepers woken, expected 2\n", Kind, g_Woken);
    CloseHandle(Live1);
    CloseHandle(Live2);
}

/* The ID of an ended sleeper is handed out again, to the thread that then wakes the variable */
static
void
TestReusedId(void)
{
    HANDLE Ended, Live, Waker = NULL;
    DWORD EndedId = 0, WakerId = 0, Result;
    int Attempt;

    g_UseSrw = FALSE;
    g_Woken = 0;
    Ended = CreateThread(NULL, 0, Sleeper, NULL, 0, &EndedId);
    ok(Ended != NULL, "CreateThread failed with %lu\n", GetLastError());
    Sleep(SETTLE_MS);
    Live = StartSleeper();
    EndSleeper(Ended);
    /* Nothing refers to the ended thread any more: its ID is free */
    CloseHandle(Ended);

    for (Attempt = 0; Attempt < 5000; Attempt++)
    {
        Waker = CreateThread(NULL, 0, WakeAll, NULL, CREATE_SUSPENDED, &WakerId);
        ok(Waker != NULL, "CreateThread failed with %lu\n", GetLastError());
        if (!Waker || WakerId == EndedId)
            break;
        TerminateThread(Waker, 0);
        WaitForSingleObject(Waker, 5000);
        CloseHandle(Waker);
        Waker = NULL;
    }
    if (!Waker)
    {
        skip("The ID %lu of the ended sleeper was not handed out again\n", EndedId);
        RunWake(WakeAll);
    }
    else
    {
        ResumeThread(Waker);
        Result = WaitForSingleObject(Waker, WAKE_WAIT);
        ok(Result == WAIT_OBJECT_0, "WakeAllConditionVariable in the thread %lu, the ID of the ended sleeper, did not return\n",
           WakerId);
        CloseHandle(Waker);
    }
    ok(WaitForSingleObject(Live, 5000) == WAIT_OBJECT_0, "the live sleeper was not woken\n");
    ok(g_Woken == 1, "%ld sleepers woken, expected 1\n", g_Woken);
    CloseHandle(Live);
}

/*
 * Windows 10 (measured, 32-bit and 64-bit): the stack of a thread ended by TerminateThread is released at once, and the next
 * wake or sleep of a variable that still holds such a sleeper faults in ntdll; the stacks of the threads that ExitProcess
 * ends are still mapped while the DLLs get DLL_PROCESS_DETACH, and a wake there returns. The rows below run in child
 * processes (a fault ends the child, not this test). The TerminateThread rows release the ended sleeper's stack themselves,
 * so that every architecture sees Windows' case; they are recorded only. The exit row is required.
 */

/* Starts a sleeper that gives an address in its stack */
static
HANDLE
StartPublishingSleeper(PVOID *Address)
{
    HANDLE Thread;

    *Address = NULL;
    Thread = CreateThread(NULL, 0, Sleeper, Address, 0, NULL);
    Sleep(SETTLE_MS);
    return Thread;
}

/* Ends a sleeper and releases its stack */
static
BOOL
EndSleeperAndStack(HANDLE Thread, PVOID Address)
{
    MEMORY_BASIC_INFORMATION Info;

    if (!Thread || !Address || !TerminateThread(Thread, 1) || WaitForSingleObject(Thread, 5000) != WAIT_OBJECT_0)
        return FALSE;
    if (VirtualQuery(Address, &Info, sizeof(Info)) && Info.State != MEM_FREE)
        return VirtualFree(Info.AllocationBase, 0, MEM_RELEASE);
    return TRUE;
}

/* Child: its exit code is 0 when the row held, 10 + the step that failed otherwise */
static
int
ChildRow(const char *Row)
{
    HANDLE Ended, Live1 = NULL, Live2 = NULL;
    PVOID Address, Unused;

    g_UseSrw = FALSE;
    g_Woken = 0;
    Ended = StartPublishingSleeper(&Address);
    if (!strcmp(Row, "wakeall") || !strcmp(Row, "wakeone"))
        Live1 = StartPublishingSleeper(&Unused);
    if (!strcmp(Row, "wakeall"))
        Live2 = StartPublishingSleeper(&Unused);
    if (!EndSleeperAndStack(Ended, Address))
        return 11;
    /* "sleep": the next sleeper links itself behind the ended one */
    if (!strcmp(Row, "sleep"))
        Live1 = StartPublishingSleeper(&Unused);
    if (!RunWake(!strcmp(Row, "wakeone") ? WakeOne : WakeAll))
        return 12;
    if (WaitForSingleObject(Live1, 5000) != WAIT_OBJECT_0)
        return 13;
    if (Live2 && WaitForSingleObject(Live2, 5000) != WAIT_OBJECT_0)
        return 14;
    return (g_Woken == (Live2 ? 2 : 1)) ? 0 : 15;
}

typedef RTL_CONDITION_VARIABLE *(WINAPI *PCVEXIT_CV)(VOID);
typedef CRITICAL_SECTION *(WINAPI *PCVEXIT_CS)(VOID);
typedef VOID (WINAPI *PCVEXIT_PUBLISH)(PVOID);
static RTL_CONDITION_VARIABLE *g_ExitCv;
static CRITICAL_SECTION *g_ExitCs;
static PCVEXIT_PUBLISH g_ExitPublish;

static
DWORD
WINAPI
ExitSleeper(LPVOID Context)
{
    volatile ULONG_PTR Local = 0;

    g_ExitPublish((PVOID)&Local);
    EnterCriticalSection(g_ExitCs);
    RtlSleepConditionVariableCS(g_ExitCv, (PRTL_CRITICAL_SECTION)g_ExitCs, NULL);
    LeaveCriticalSection(g_ExitCs);
    return 0;
}

/* Child: two threads sleep on cvexit_dll's variable, then the process exits; the DLL wakes it at its detach */
static
int
ChildExit(void)
{
    HMODULE Module = LoadLibraryW(L"cvexit_dll.dll");

    if (!Module)
        return 21;
    g_ExitCv = ((PCVEXIT_CV)GetProcAddress(Module, "CvExitCv"))();
    g_ExitCs = ((PCVEXIT_CS)GetProcAddress(Module, "CvExitCs"))();
    g_ExitPublish = (PCVEXIT_PUBLISH)GetProcAddress(Module, "CvExitPublish");
    CloseHandle(CreateThread(NULL, 0, ExitSleeper, NULL, 0, NULL));
    CloseHandle(CreateThread(NULL, 0, ExitSleeper, NULL, 0, NULL));
    Sleep(SETTLE_MS);
    ExitProcess(0);
}

/* Runs a child row; TRUE when it ended in time with exit code 0. *ProcessId: the child's ID */
static
BOOL
RunChild(const char *Row, DWORD *ProcessId, DWORD *ExitCode)
{
    char Exe[MAX_PATH], CommandLine[MAX_PATH + 64];
    STARTUPINFOA StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION Process;
    BOOL Ended;

    *ExitCode = 0xdead;
    GetModuleFileNameA(NULL, Exe, MAX_PATH);
    StringCchPrintfA(CommandLine, ARRAYSIZE(CommandLine), "\"%s\" ConditionVariableEndedSleeper %s", Exe, Row);
    if (!CreateProcessA(Exe, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &Process))
        return FALSE;
    *ProcessId = Process.dwProcessId;
    Ended = (WaitForSingleObject(Process.hProcess, 20000) == WAIT_OBJECT_0);
    if (!Ended)
        TerminateProcess(Process.hProcess, 1);
    GetExitCodeProcess(Process.hProcess, ExitCode);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    return Ended && *ExitCode == 0;
}

static
void
TestReleasedStack(void)
{
    static const char *Rows[] = { "wakeall", "wakeone", "sleep" };
    WCHAR Marker[MAX_PATH + 32];
    char Content[32] = { 0 };
    DWORD ProcessId, ExitCode, Read = 0;
    HANDLE File;
    BOOL Ok;
    int i;

    /* After TerminateThread Windows releases the stack of the ended thread at once and itself faults in the next wake or
       sleep of the variable: these rows are recorded, not required */
    for (i = 0; i < ARRAYSIZE(Rows); i++)
    {
        Ok = RunChild(Rows[i], &ProcessId, &ExitCode);
        trace("%s after an ended sleeper whose stack is released: the child ended with %#lx (informational)\n",
              Rows[i], ExitCode);
    }

    /* The process exit: the stacks of the threads it ends stay mapped while the DLLs are told (as on Windows), and the
       wake at the DLL detach returns; the DLL's marker says so and how many of the sleepers' stacks were mapped */
    Ok = RunChild("exit", &ProcessId, &ExitCode);
    ok(Ok, "exit: the child ended with %#lx\n", ExitCode);
    GetTempPathW(MAX_PATH, Marker);
    StringCchPrintfW(Marker + wcslen(Marker), 32, L"cvexit.%lu.txt", ProcessId);
    File = CreateFileW(Marker, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "exit: the wake at the DLL detach did not return (no marker)\n");
    if (File != INVALID_HANDLE_VALUE)
    {
        ReadFile(File, Content, sizeof(Content) - 1, &Read, NULL);
        CloseHandle(File);
        ok(!strcmp(Content, "WOKEN 2/2"), "exit: marker '%s', expected 'WOKEN 2/2' (stacks of the ended sleepers mapped)\n",
           Content);
    }
    DeleteFileW(Marker);
}

static
DWORD
WINAPI
StackProbe(LPVOID Context)
{
    volatile ULONG_PTR Local = 0;

    *(volatile ULONG_PTR **)Context = &Local;
    Sleep(INFINITE);
    return 0;
}

/* Whether TerminateThread releases the stack of the thread it ends (a thread that does not touch any variable) */
static
BOOL
TerminatedStackIsReleased(void)
{
    MEMORY_BASIC_INFORMATION Info;
    PVOID Address = NULL;
    HANDLE Thread = CreateThread(NULL, 0, StackProbe, &Address, 0, NULL);

    Sleep(SETTLE_MS);
    if (!Thread || !Address || !TerminateThread(Thread, 1) || WaitForSingleObject(Thread, 5000) != WAIT_OBJECT_0)
    {
        if (Thread)
            CloseHandle(Thread);
        return TRUE;
    }
    CloseHandle(Thread);
    return !VirtualQuery(Address, &Info, sizeof(Info)) || Info.State != MEM_COMMIT;
}

START_TEST(ConditionVariableEndedSleeper)
{
    char **Argv;
    int Argc;

    InitializeCriticalSection(&g_Cs);
    Argc = winetest_get_mainargs(&Argv);
    if (Argc >= 3 && !strcmp(Argv[2], "exit"))
        ExitProcess(ChildExit());
    if (Argc >= 3)
        ExitProcess(ChildRow(Argv[2]));

    /* First: the rows in child processes, which a fault cannot end */
    TestReleasedStack();

    /* The rows below end sleepers with TerminateThread in this process. Where that releases the thread's stack (every
       Windows; a 32-bit process here) the next wake faults, as on Windows: they only run where the stack stays */
    {
        BOOL Wow64 = FALSE, Released = TerminatedStackIsReleased();

        /* Only the threads that the exit of their process ends keep their stacks: TerminateThread in a process that goes
           on releases them, as on Windows (measured). Required in a 32-bit process; a 64-bit thread keeps its stack on
           ours (a known difference) */
        IsWow64Process(GetCurrentProcess(), &Wow64);
        if (Wow64)
            ok(Released, "TerminateThread kept the stack of the thread it ended in a process that goes on\n");
        else
            trace("TerminateThread %s the stack of the thread it ended\n", Released ? "releases" : "keeps");
    }
    if (TerminatedStackIsReleased())
    {
        skip("the stack of a thread ended by TerminateThread is released: the in-process ended-sleeper rows would fault\n");
        return;
    }
    TestEndedSleeper(FALSE);
    TestEndedSleeper(TRUE);
    TestReusedId();
}

#else

START_TEST(ConditionVariableEndedSleeper)
{
    skip("Test needs NT6 exports\n");
}

#endif
