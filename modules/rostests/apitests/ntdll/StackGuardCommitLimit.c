/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A stack that cannot commit its next guard page ends the thread with a stack overflow, not an assertion
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * A thread whose stack grows into the guard page needs one more page of commit for the next guard page. At the
 * commit limit that fails; the thread gets the stack overflow exception (checked kernels used to stop in an assertion
 * of the memory manager). Where the stack has no room left for the exception dispatch itself, the process ends
 * instead, so the test runs the thread in a child process and accepts either end: the exception caught, the
 * process terminated by STATUS_STACK_OVERFLOW or by the access violation of the dispatch. What it checks is that the
 * system goes on (a checked kernel stops) and that the process ends.
 *
 * The child uses up the commit with unmapped sections, so the test needs a paging file that cannot grow (a fixed size
 * in the registry: a system managed one is grown to make room for the request instead) and skips otherwise. The commit
 * is held for a few seconds only.
 * Windows 10 (build 10.0.19045.2006, measured with a job object commit limit of 64 MB): when a few pages of commit are
 * left (8 KB up to 3 MB) a vectored exception handler of the thread always runs and sees STATUS_STACK_OVERFLOW (12 of 12
 * runs, 64-bit and 32-bit); the second child here does the same with the last two pages of the commit released again
 * and requires that.
 */

#include "precomp.h"

#define SECTION_COUNT 8192
#define CHILD_VARIABLE L"STACKGUARDCOMMITLIMIT_CHILD"
#define CHILD_CAUGHT 0x5a5a0001
#define CHILD_NOT_EXHAUSTED 0x5a5a0002

static HANDLE Started, Go;
static ULONG FrameSize = 3000;
static BOOLEAN UseVectoredHandler;

static
ULONG
NTAPI
Dive(ULONG Depth)
{
    volatile UCHAR *Buffer;

    if (Depth > 1000000)
        return 0;
    Buffer = (volatile UCHAR *)_alloca(FrameSize);
    RtlFillMemory((PVOID)Buffer, FrameSize, (UCHAR)Depth);
    return Dive(Depth + 1) + Buffer[Depth % FrameSize];
}

static
LONG
CALLBACK
StackOverflowHandler(PEXCEPTION_POINTERS ExceptionInfo)
{
    if (ExceptionInfo->ExceptionRecord->ExceptionCode == STATUS_STACK_OVERFLOW)
        ExitProcess(CHILD_CAUGHT);
    return EXCEPTION_CONTINUE_SEARCH;
}

static
DWORD
WINAPI
DiveThread(PVOID Context)
{
    SetEvent(Started);
    WaitForSingleObject(Go, INFINITE);

    if (UseVectoredHandler)
    {
        AddVectoredExceptionHandler(1, StackOverflowHandler);
        Dive(0);
        return 0;
    }

    _SEH2_TRY
    {
        Dive(0);
    }
    _SEH2_EXCEPT(_SEH2_GetExceptionCode() == STATUS_STACK_OVERFLOW ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        ExitProcess(CHILD_CAUGHT);
    }
    _SEH2_END;
    return 0;
}

/* One paging file with equal initial and maximum sizes: "C:\pagefile.sys 128 128" */
static
BOOLEAN
HasFixedPagingFile(VOID)
{
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management");
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"PagingFiles");
    OBJECT_ATTRIBUTES ObjectAttributes;
    static UCHAR Buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 1024];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    PWSTR Value, End;
    HANDLE Key;
    ULONG Length, Initial, Maximum;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, &KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&Key, KEY_QUERY_VALUE, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        return FALSE;

    RtlZeroMemory(Buffer, sizeof(Buffer));
    Status = NtQueryValueKey(Key, &ValueName, KeyValuePartialInformation, Info, sizeof(Buffer) - 2 * sizeof(WCHAR), &Length);
    NtClose(Key);
    if (!NT_SUCCESS(Status) || (Info->Type != 7 /* REG_MULTI_SZ */))
        return FALSE;

    Value = (PWSTR)Info->Data;
    if ((Value[0] == UNICODE_NULL) || (Value[wcslen(Value) + 1] != UNICODE_NULL))
        return FALSE;

    Value = wcschr(Value, L' ');
    if (!Value)
        return FALSE;
    Initial = wcstoul(Value, &End, 10);
    Maximum = wcstoul(End, NULL, 10);
    return (Initial != 0) && (Initial == Maximum);
}

/* The child: uses up the commit, lets the thread dive. Ends the process with a code; does not return */
static
VOID
RunChild(ULONG SlackPages)
{
    static HANDLE Sections[SECTION_COUNT];
    ULONG Count = 0, i, Chunk;
    LARGE_INTEGER MaximumSize;
    HANDLE Thread;
    PVOID Base = NULL;
    SIZE_T RegionSize;
    NTSTATUS Status;

    UseVectoredHandler = (SlackPages != 0);
    Started = CreateEventW(NULL, TRUE, FALSE, NULL);
    Go = CreateEventW(NULL, TRUE, FALSE, NULL);
    Thread = CreateThread(NULL, 4 * 1024 * 1024, DiveThread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!Started || !Go || !Thread)
        ExitProcess(CHILD_NOT_EXHAUSTED);
    WaitForSingleObject(Started, 10000);

    /* A region of ours to commit single pages in (section charges stop short of the limit, the pages go on); the sections take the rest, from large to small */
    RegionSize = 256 * 1024 * 1024;
    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Base, 0, &RegionSize, MEM_RESERVE, PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
        ExitProcess(CHILD_NOT_EXHAUSTED);

    for (Chunk = 64 * 1024 * 1024; Chunk >= 64 * 1024; Chunk /= 2)
    {
        while (Count < SECTION_COUNT)
        {
            MaximumSize.QuadPart = Chunk;
            Status = NtCreateSection(&Sections[Count], SECTION_ALL_ACCESS, NULL, &MaximumSize, PAGE_READWRITE,
                                     SEC_COMMIT, NULL);
            if (!NT_SUCCESS(Status))
                break;
            Count++;
        }
    }

    /* The last pages one by one, up to the first that does not fit */
    for (i = 0; i < RegionSize / PAGE_SIZE; i++)
    {
        PVOID Page = (PUCHAR)Base + i * PAGE_SIZE;
        SIZE_T Size = PAGE_SIZE;

        Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Page, 0, &Size, MEM_COMMIT, PAGE_READWRITE);
        if (!NT_SUCCESS(Status))
            break;
    }
    if (Status != STATUS_COMMITMENT_LIMIT)
        ExitProcess(CHILD_NOT_EXHAUSTED);

    /* Give back a little commit: the pages the exception dispatch of the thread can use */
    if (SlackPages > i)
        ExitProcess(CHILD_NOT_EXHAUSTED);
    for (Chunk = 0; Chunk < SlackPages; Chunk++)
    {
        PVOID Page = (PUCHAR)Base + (i - 1 - Chunk) * PAGE_SIZE;
        SIZE_T Size = PAGE_SIZE;

        Status = NtFreeVirtualMemory(NtCurrentProcess(), &Page, &Size, MEM_DECOMMIT);
        if (!NT_SUCCESS(Status))
            ExitProcess(CHILD_NOT_EXHAUSTED);
    }

    /* Everything is committed: the thread dives into its stack and ends the process, one way or the other */
    SetEvent(Go);
    WaitForSingleObject(Thread, 60000);
    ExitProcess(CHILD_NOT_EXHAUSTED);
}

/* Runs the child with SlackPages of commit given back; returns its exit code */
static
DWORD
RunChildProcess(ULONG SlackPages, ULONG Frame)
{
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    WCHAR Value[16];
    PWSTR CommandLine;
    DWORD Wait, ExitCode = 0;

    /* The child is this program with this test, marked by the variable (its value is the pages to give back, plus 1) */
    CommandLine = _wcsdup(GetCommandLineW());
    ok(CommandLine != NULL, "no memory\n");
    if (!CommandLine)
        return CHILD_NOT_EXHAUSTED;
    /* low byte: the pages to give back, plus 1; above it: the size of the stack frame of the dive (0: the default) */
    _snwprintf(Value, ARRAYSIZE(Value), L"%lu", (Frame << 8) | (SlackPages + 1));
    SetEnvironmentVariableW(CHILD_VARIABLE, Value);
    if (!CreateProcessW(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        ok(0, "CreateProcessW failed with %lu\n", GetLastError());
        SetEnvironmentVariableW(CHILD_VARIABLE, NULL);
        free(CommandLine);
        return CHILD_NOT_EXHAUSTED;
    }
    SetEnvironmentVariableW(CHILD_VARIABLE, NULL);
    free(CommandLine);

    Wait = WaitForSingleObject(ProcessInfo.hProcess, 180000);
    ok(Wait == WAIT_OBJECT_0, "the child did not end: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(ProcessInfo.hProcess, 1);
    GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
    return ExitCode;
}

START_TEST(StackGuardCommitLimit)
{
    WCHAR Value[16];
    DWORD ExitCode;

    if (GetEnvironmentVariableW(CHILD_VARIABLE, Value, ARRAYSIZE(Value)) != 0)
    {
        ULONG Param = wcstoul(Value, NULL, 10);

        if (Param >> 8)
            FrameSize = Param >> 8;
        RunChild((Param & 0xff) - 1);
    }

    if (!HasFixedPagingFile())
    {
        skip("the paging file can grow (set one with equal initial and maximum size)\n");
        return;
    }

    /* Nothing left: the exception cannot always be delivered, any end of the process will do, the system goes on */
    ExitCode = RunChildProcess(0, 0);
    trace("the child (no commit left) ended with 0x%08lx\n", ExitCode);
    if (ExitCode == CHILD_NOT_EXHAUSTED)
    {
        skip("the commit could not be used up\n");
        return;
    }
    ok(ExitCode == CHILD_CAUGHT || ExitCode == STATUS_STACK_OVERFLOW || ExitCode == STATUS_ACCESS_VIOLATION,
       "the child ended with 0x%08lx\n", ExitCode);

    /* Two pages left: the handler of the thread runs, as on Windows */
    ExitCode = RunChildProcess(2, 0);
    trace("the child (two pages left) ended with 0x%08lx\n", ExitCode);
    if (ExitCode == CHILD_NOT_EXHAUSTED)
    {
        skip("the commit could not be used up\n");
        return;
    }
    ok(ExitCode == CHILD_CAUGHT, "the child ended with 0x%08lx, expected the handler to run (0x%08lx)\n",
       ExitCode, CHILD_CAUGHT);

    /* Where in its page the stack ends depends on the size of the frames: the handler must run for each */
    {
        static const ULONG Frames[] = { 2100, 1500, 700, 3900 };
        ULONG k;

        for (k = 0; k < ARRAYSIZE(Frames); k++)
        {
            ExitCode = RunChildProcess(2, Frames[k]);
            ok(ExitCode == CHILD_CAUGHT, "frames of %lu bytes: the child ended with 0x%08lx, expected the handler to run\n",
               Frames[k], ExitCode);
        }
    }
}
