/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the system handle lists of NtQuerySystemInformation: class 16 SystemHandleInformation
 *              and class 64 SystemExtendedHandleInformation
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The lists hold the handles of objects: the entries of the handle tables of processes (and of the system
 * process). Measured on Windows 10 22H2: classes 16 and 64 report the same number of entries, no entry is owned
 * by a pid that is not a live process, and the number of class 64 entries of every process equals its
 * HandleCount of SystemProcessInformation (44643 entries against a summed HandleCount of 44642 on a machine
 * with 134 processes; the difference of one is the probe's own process, queried a moment later than the count).
 * Class 64 reports the owner and the handle value in full width. Class 16 reports 16 bits of each.
 * Not measured on Windows: the order of the entries and the values of the handles above 0xFFFF in class 16.
 */

#include "precomp.h"

#define ATTEMPTS        3
/* Handles that other processes open or close between the two calls of a pair: measured on Windows 10 as 1
   for 134 processes; the tolerance leaves room for the activity of a busy system but is far below the
   hundreds of entries of the Client ID table and the atom tables */
#define TOTAL_TOLERANCE 16
/* Handles that the query itself may add to or remove from this process between ProcessHandleCount and the
   list: none are opened by the calls, one of each side covers a handle the loader or the heap may open */
#define OWN_TOLERANCE   1
/* Handles of the test for the entry whose value is above 0xFFFF: a handle value is four times the index, so
   0x10000 is reached by the 16385th handle of the process; the number of handles opened is bounded */
#define MAX_HIGH_HANDLES 20000
#define HIGH_VALUE       0x10000

typedef struct _PROC_COUNT
{
    ULONG_PTR Pid;
    ULONG HandleCount;
    ULONG Entries;
} PROC_COUNT;

static
PVOID
QueryInfo(
    _In_ ULONG Class,
    _Out_ PULONG Length)
{
    ULONG Size = 0x10000, Retries;
    PVOID Buffer;
    NTSTATUS Status;

    *Length = 0;
    for (Retries = 0; Retries < 32; Retries++)
    {
        Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
        if (!Buffer)
            return NULL;
        Status = NtQuerySystemInformation(Class, Buffer, Size, Length);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
        {
            ok_ntstatus(Status, STATUS_SUCCESS);
            if (!NT_SUCCESS(Status))
            {
                RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
                return NULL;
            }
            return Buffer;
        }
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
        Size = max(Size * 2, *Length + 0x10000);
    }
    return NULL;
}

/* The processes of SystemProcessInformation with their HandleCount, in a new array */
static
PROC_COUNT *
QueryProcesses(
    _Out_ PULONG Count)
{
    ULONG Length, N = 0, Capacity;
    PUCHAR Buffer, Cursor;
    PROC_COUNT *Procs;

    *Count = 0;
    Buffer = QueryInfo(SystemProcessInformation, &Length);
    if (!Buffer)
        return NULL;

    Capacity = 0;
    for (Cursor = Buffer;;)
    {
        PSYSTEM_PROCESS_INFORMATION Info = (PSYSTEM_PROCESS_INFORMATION)Cursor;

        Capacity++;
        if (!Info->NextEntryOffset)
            break;
        Cursor += Info->NextEntryOffset;
    }

    Procs = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Capacity * sizeof(*Procs));
    if (Procs)
    {
        for (Cursor = Buffer;;)
        {
            PSYSTEM_PROCESS_INFORMATION Info = (PSYSTEM_PROCESS_INFORMATION)Cursor;

            Procs[N].Pid = (ULONG_PTR)Info->UniqueProcessId;
            Procs[N].HandleCount = Info->HandleCount;
            N++;
            if (!Info->NextEntryOffset)
                break;
            Cursor += Info->NextEntryOffset;
        }
        *Count = N;
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    return Procs;
}

static
BOOLEAN
SamePids(
    _In_ const PROC_COUNT *A,
    _In_ ULONG CountA,
    _In_ const PROC_COUNT *B,
    _In_ ULONG CountB)
{
    ULONG i, j;

    if (CountA != CountB)
        return FALSE;
    for (i = 0; i < CountA; i++)
    {
        for (j = 0; j < CountB; j++)
            if (A[i].Pid == B[j].Pid)
                break;
        if (j == CountB)
            return FALSE;
    }
    return TRUE;
}

static
ULONG
CountOwnEntries(
    _In_ const SYSTEM_HANDLE_INFORMATION_EX *Ex,
    _In_ ULONG_PTR Pid)
{
    ULONG_PTR i;
    ULONG Count = 0;

    for (i = 0; i < Ex->NumberOfHandles; i++)
        if (Ex->Handles[i].UniqueProcessId == Pid)
            Count++;
    return Count;
}

static
VOID
Test_OwnHandleCount(VOID)
{
    ULONG Before = 0, After = 0, Length, Entries;
    ULONG_PTR Pid = (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess;
    SYSTEM_HANDLE_INFORMATION_EX *Ex;
    NTSTATUS Status;

    Status = NtQueryInformationProcess(NtCurrentProcess(), ProcessHandleCount, &Before, sizeof(Before), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Ex = QueryInfo(SystemExtendedHandleInformation, &Length);
    Status = NtQueryInformationProcess(NtCurrentProcess(), ProcessHandleCount, &After, sizeof(After), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!Ex)
    {
        skip("class 64 not available\n");
        return;
    }

    Entries = CountOwnEntries(Ex, Pid);
    trace("own pid %Iu: ProcessHandleCount %lu before, %lu after, class 64 entries %lu\n", Pid, Before, After, Entries);
    ok(Entries + OWN_TOLERANCE >= min(Before, After) && Entries <= max(Before, After) + OWN_TOLERANCE,
       "class 64 has %lu entries of this process, ProcessHandleCount is %lu before and %lu after\n",
       Entries, Before, After);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Ex);
}

static
VOID
Test_AllProcesses(VOID)
{
    ULONG Attempt, ProcessCount = 0, ProcessCount2 = 0, Length, i, j;
    ULONG_PTR e;
    PROC_COUNT *Procs = NULL, *Procs2 = NULL;
    SYSTEM_HANDLE_INFORMATION_EX *Ex = NULL;
    ULONG64 Sum = 0, Total = 0;
    LONG64 Diff = 0;
    ULONG Unknown = 0, ZeroOwner = 0, Mismatch = 0;
    BOOLEAN Done = FALSE;

    for (Attempt = 0; Attempt < ATTEMPTS && !Done; Attempt++)
    {
        if (Procs) RtlFreeHeap(RtlGetProcessHeap(), 0, Procs);
        if (Procs2) RtlFreeHeap(RtlGetProcessHeap(), 0, Procs2);
        if (Ex) RtlFreeHeap(RtlGetProcessHeap(), 0, Ex);
        Procs = QueryProcesses(&ProcessCount);
        Ex = QueryInfo(SystemExtendedHandleInformation, &Length);
        Procs2 = QueryProcesses(&ProcessCount2);
        if (!Procs || !Ex || !Procs2)
        {
            skip("process list or class 64 not available\n");
            goto Cleanup;
        }

        Sum = 0;
        Total = Ex->NumberOfHandles;
        Unknown = ZeroOwner = Mismatch = 0;
        for (i = 0; i < ProcessCount; i++)
        {
            Procs[i].Entries = 0;
            Sum += Procs[i].HandleCount;
        }
        for (e = 0, j = 0; e < Ex->NumberOfHandles; e++)
        {
            ULONG_PTR Owner = Ex->Handles[e].UniqueProcessId;

            if (j >= ProcessCount || Procs[j].Pid != Owner)
            {
                for (j = 0; j < ProcessCount; j++)
                    if (Procs[j].Pid == Owner)
                        break;
            }
            if (j == ProcessCount)
            {
                Unknown++;
                j = 0;
                continue;
            }
            if (Owner == 0)
                ZeroOwner++;
            Procs[j].Entries++;
        }
        for (i = 0; i < ProcessCount; i++)
            if (Procs[i].Entries + OWN_TOLERANCE < Procs[i].HandleCount ||
                Procs[i].Entries > Procs[i].HandleCount + OWN_TOLERANCE)
                Mismatch++;
        Diff = (LONG64)Total - (LONG64)Sum;

        /* A process that started or ended between the calls makes the pair worthless: try again */
        if (!SamePids(Procs, ProcessCount, Procs2, ProcessCount2))
        {
            trace("attempt %lu: the process list changed between the calls\n", Attempt);
            continue;
        }
        Done = TRUE;
    }

    if (!Done)
    {
        skip("the process list changed in every attempt\n");
        goto Cleanup;
    }

    trace("%lu processes, summed HandleCount %I64u, class 64 entries %I64u, unknown owners %lu, owner 0 %lu, "
          "processes whose count differs %lu\n", ProcessCount, Sum, Total, Unknown, ZeroOwner, Mismatch);
    ok(Diff >= -TOTAL_TOLERANCE && Diff <= TOTAL_TOLERANCE,
       "class 64 has %I64u entries, the processes report %I64u handles\n", Total, Sum);
    ok(Unknown == 0, "%lu entries are owned by a pid that is not in the process list\n", Unknown);
    ok(ZeroOwner == 0, "%lu entries are owned by pid 0\n", ZeroOwner);
    for (i = 0; i < ProcessCount; i++)
    {
        if (Procs[i].Entries + OWN_TOLERANCE < Procs[i].HandleCount ||
            Procs[i].Entries > Procs[i].HandleCount + OWN_TOLERANCE)
            trace("pid %Iu: %lu entries, HandleCount %lu\n", Procs[i].Pid, Procs[i].Entries, Procs[i].HandleCount);
    }
    ok(Mismatch <= 2, "%lu processes have a number of entries that differs from their HandleCount\n", Mismatch);

Cleanup:
    if (Procs) RtlFreeHeap(RtlGetProcessHeap(), 0, Procs);
    if (Procs2) RtlFreeHeap(RtlGetProcessHeap(), 0, Procs2);
    if (Ex) RtlFreeHeap(RtlGetProcessHeap(), 0, Ex);
}

static
VOID
Test_SameCount(VOID)
{
    ULONG Attempt, Length;
    ULONG_PTR Old = 0, New = 0;

    for (Attempt = 0; Attempt < ATTEMPTS; Attempt++)
    {
        SYSTEM_HANDLE_INFORMATION *List16 = QueryInfo(SystemHandleInformation, &Length);
        SYSTEM_HANDLE_INFORMATION_EX *List64 = QueryInfo(SystemExtendedHandleInformation, &Length);

        if (!List16 || !List64)
        {
            skip("handle lists not available\n");
            if (List16) RtlFreeHeap(RtlGetProcessHeap(), 0, List16);
            if (List64) RtlFreeHeap(RtlGetProcessHeap(), 0, List64);
            return;
        }
        Old = List16->NumberOfHandles;
        New = List64->NumberOfHandles;
        RtlFreeHeap(RtlGetProcessHeap(), 0, List16);
        RtlFreeHeap(RtlGetProcessHeap(), 0, List64);
        if (Old == New)
            break;
        trace("attempt %lu: class 16 has %Iu entries, class 64 has %Iu\n", Attempt, Old, New);
    }
    ok(Old == New, "class 16 has %Iu entries, class 64 has %Iu\n", Old, New);
}

/* The length that a query with a buffer of a header and one entry reports (the way Task Manager counts the
   handles) holds the same number of entries as the list that follows it. Not measured on Windows. */
static
VOID
Test_RequiredSize(
    _In_ ULONG Class,
    _In_ ULONG HeaderSize,
    _In_ ULONG EntrySize)
{
    ULONG Attempt, Length, Required = 0;
    ULONG_PTR Listed = 0, Reported = 0;
    ULONGLONG Small[8];

    for (Attempt = 0; Attempt < ATTEMPTS; Attempt++)
    {
        PVOID List;
        NTSTATUS Status;

        Length = 0;
        Status = NtQuerySystemInformation(Class, Small, HeaderSize + EntrySize, &Length);
        ok_ntstatus(Status, STATUS_INFO_LENGTH_MISMATCH);
        Required = Length;
        List = QueryInfo(Class, &Length);
        if (!List)
        {
            skip("class %lu not available\n", Class);
            return;
        }
        Listed = (Class == SystemHandleInformation) ? *(PULONG)List : *(PULONG_PTR)List;
        RtlFreeHeap(RtlGetProcessHeap(), 0, List);
        Reported = (Required - HeaderSize) / EntrySize;
        if (Reported == Listed && (Required - HeaderSize) % EntrySize == 0)
            break;
        trace("attempt %lu: class %lu requires %lu bytes, %Iu entries follow\n", Attempt, Class, Required, Listed);
    }
    ok(Reported == Listed && (Required - HeaderSize) % EntrySize == 0,
       "class %lu requires %lu bytes, which is %Iu entries; the list has %Iu\n", Class, Required, Reported, Listed);
}

static
VOID
Test_FullWidthValues(VOID)
{
    HANDLE *Handles;
    HANDLE High = NULL;
    ULONG Opened = 0, Length, i;
    ULONG_PTR Pid = (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess, e;
    SYSTEM_HANDLE_INFORMATION_EX *Ex;
    SYSTEM_HANDLE_INFORMATION *Old;
    BOOLEAN Found = FALSE, FoundOld = FALSE;

    Handles = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, MAX_HIGH_HANDLES * sizeof(*Handles));
    if (!Handles)
    {
        skip("no memory\n");
        return;
    }

    /* Open events until one has a value above 0xFFFF; the last one is the one that is looked for */
    while (Opened < MAX_HIGH_HANDLES)
    {
        HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);

        if (!Event)
            break;
        Handles[Opened++] = Event;
        if ((ULONG_PTR)Event >= HIGH_VALUE)
        {
            High = Event;
            break;
        }
    }
    ok(High != NULL, "no handle value above 0xFFFF after %lu handles\n", Opened);

    if (High)
    {
        Ex = QueryInfo(SystemExtendedHandleInformation, &Length);
        if (Ex)
        {
            for (e = 0; e < Ex->NumberOfHandles; e++)
            {
                if (Ex->Handles[e].UniqueProcessId == Pid && Ex->Handles[e].HandleValue == (ULONG_PTR)High)
                {
                    Found = TRUE;
                    break;
                }
            }
            ok(Found, "handle %p of this process is not in class 64 with its full value\n", High);
            if (Found)
                ok(Ex->Handles[e].HandleValue > 0xFFFF, "HandleValue %Ix is not above 0xFFFF\n",
                   Ex->Handles[e].HandleValue);
            RtlFreeHeap(RtlGetProcessHeap(), 0, Ex);
        }

        /* Class 16 keeps its 16-bit fields: the value is cut to them */
        Old = QueryInfo(SystemHandleInformation, &Length);
        if (Old)
        {
            for (i = 0; i < Old->NumberOfHandles; i++)
            {
                if (Old->Handles[i].UniqueProcessId == (USHORT)Pid &&
                    Old->Handles[i].HandleValue == (USHORT)(ULONG_PTR)High)
                {
                    FoundOld = TRUE;
                    break;
                }
            }
            ok(FoundOld, "handle %p of this process is not in class 16 with its 16-bit value\n", High);
            RtlFreeHeap(RtlGetProcessHeap(), 0, Old);
        }
    }

    for (i = 0; i < Opened; i++)
        CloseHandle(Handles[i]);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Handles);
}

/* Measured on Windows 10 x64: both classes refuse a caller below medium integrity (a low integrity process
   and an app container process) with STATUS_ACCESS_DENIED for the list, and answer a buffer smaller than the
   header and one entry with STATUS_INFO_LENGTH_MISMATCH first, with the length of the header and one entry.
   Medium and elevated callers get the list. The order is: the size test first (a buffer smaller than the
   header and one entry), the refusal second. Not measured: a low caller with a buffer between that size and
   the full size, and a 32-bit low caller (only the full buffer is asserted for a 32-bit test). A thread that
   impersonates a low integrity token inside a higher process is refused in the same way (measured on
   Windows 10 x64, 64-bit and 32-bit caller): the effective token decides, see Test_ImpersonatedLow. Not
   measured: a low process whose thread impersonates a higher token. */
#define LOW_WORKER_NAME "NtQuerySystemHandleListLow"
#define LOW_WORKER_WAIT 20000

static
ULONG
LowCheck(
    _In_ ULONG Class,
    _In_ ULONG HeaderSize,
    _In_ ULONG EntrySize)
{
    static const ULONG Small[] = { 0, 4, 8, 16, 24 };
    ULONG Failures = 0, i, Length;
    ULONG BufSize = 0x10000;
    PVOID Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, BufSize);
    NTSTATUS Status;

    if (!Buffer)
        return 1;
    RtlFillMemory(Buffer, BufSize, 0x5a);
    Length = 0xDEADBEEF;
    Status = NtQuerySystemInformation(Class, Buffer, BufSize, &Length);
    if (Status != STATUS_ACCESS_DENIED || ((PUCHAR)Buffer)[0] != 0x5a
#ifdef _WIN64
        /* the length 0 is measured for a 64-bit caller; a 32-bit caller (WoW64) is not asserted */
        || Length != 0
#endif
        )
    {
        printf("LOW: class %lu full buffer: status 0x%lx length %lu first byte 0x%x, expected 0xC0000022, 0, untouched\n",
               Class, (ULONG)Status, Length, ((PUCHAR)Buffer)[0]);
        Failures++;
    }
    for (i = 0; i < RTL_NUMBER_OF(Small); i++)
    {
#ifndef _WIN64
        /* A 32-bit caller of a 64-bit system asks the native call first, with a buffer of its own, so a low
           caller is refused whatever the size it passed (class 16); not measured on Windows */
        break;
#endif
        Length = 0xDEADBEEF;
        Status = NtQuerySystemInformation(Class, Buffer, Small[i], &Length);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
        {
            printf("LOW: class %lu size %lu: status 0x%lx, expected 0xC0000004\n", Class, Small[i], (ULONG)Status);
            Failures++;
        }
#ifdef _WIN64
        else if (Length != HeaderSize + EntrySize)
        {
            printf("LOW: class %lu size %lu: length %lu, expected %lu\n", Class, Small[i], Length, HeaderSize + EntrySize);
            Failures++;
        }
#endif
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    return Failures;
}

static
BOOLEAN
IsLowIntegrity(VOID)
{
    HANDLE Token;
    UCHAR Buffer[256];
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)Buffer;
    DWORD Length;
    BOOLEAN Low = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;
    if (GetTokenInformation(Token, TokenIntegrityLevel, Label, sizeof(Buffer), &Length))
    {
        Low = *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1) <=
              SECURITY_MANDATORY_LOW_RID;
    }
    CloseHandle(Token);
    return Low;
}

/* The worker: runs with a low integrity primary token; the exit code is the number of failed cells. The
   parent starts it; when the whole list of tests is run it has nothing to check at medium integrity. */
START_TEST(NtQuerySystemHandleListLow)
{
    ULONG Failures = 0;

    if (!IsLowIntegrity())
    {
        char **argv;
        int argc = winetest_get_mainargs(&argv);

        /* started by the parent but still not low: that is a failure of the parent's token, not a skip */
        if (argc > 2 && !strcmp(argv[2], "child"))
            ExitProcess(0x7FFF);
        skip("not started with a low integrity token by NtQuerySystemHandleList\n");
        return;
    }

    Failures += LowCheck(SystemHandleInformation,
                         FIELD_OFFSET(SYSTEM_HANDLE_INFORMATION, Handles),
                         sizeof(SYSTEM_HANDLE_TABLE_ENTRY_INFO));
    Failures += LowCheck(SystemExtendedHandleInformation,
                         FIELD_OFFSET(SYSTEM_HANDLE_INFORMATION_EX, Handles),
                         sizeof(SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX));
    ExitProcess(Failures);
}

static
void
Test_LowIntegrity(void)
{
    HANDLE Token = NULL, LowToken = NULL;
    SID_IDENTIFIER_AUTHORITY Authority = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    PSID LowSid = NULL;
    TOKEN_MANDATORY_LABEL Label;
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 64];
    DWORD Wait, ExitCode = 0xDEAD;
    ULONG Length;
    PVOID Buffer;
    NTSTATUS Status;

    /* the medium parent still gets the list */
    Buffer = QueryInfo(SystemHandleInformation, &Length);
    ok(Buffer != NULL, "class 16 as the parent failed\n");
    if (Buffer)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    Buffer = QueryInfo(SystemExtendedHandleInformation, &Length);
    ok(Buffer != NULL, "class 64 as the parent failed\n");
    if (Buffer)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    (void)Status;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &Token) ||
        !DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &LowToken) ||
        !AllocateAndInitializeSid(&Authority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &LowSid))
    {
        skip("cannot build a low integrity token, error %lu\n", GetLastError());
        goto Done;
    }
    Label.Label.Sid = LowSid;
    Label.Label.Attributes = SE_GROUP_INTEGRITY;
    if (!SetTokenInformation(LowToken, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(LowSid)))
    {
        skip("cannot lower the integrity level, error %lu\n", GetLastError());
        goto Done;
    }
    if (!GetModuleFileNameW(NULL, Path, RTL_NUMBER_OF(Path)))
    {
        skip("no module file name\n");
        goto Done;
    }
    StringCbPrintfW(Command, sizeof(Command), L"\"%ls\" " L"" LOW_WORKER_NAME L" child", Path);
    if (!CreateProcessAsUserW(LowToken, NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        skip("cannot start the low integrity worker, error %lu\n", GetLastError());
        goto Done;
    }
    Wait = WaitForSingleObject(Pi.hProcess, LOW_WORKER_WAIT);
    ok(Wait == WAIT_OBJECT_0, "the low integrity worker did not finish: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(Pi.hProcess, 1);
    else if (GetExitCodeProcess(Pi.hProcess, &ExitCode))
        ok(ExitCode == 0, "the low integrity worker reported %lu failed cells\n", ExitCode);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);

Done:
    if (LowSid)
        FreeSid(LowSid);
    if (LowToken)
        CloseHandle(LowToken);
    if (Token)
        CloseHandle(Token);
}

static
void
Test_ImpersonatedLow(void)
{
    HANDLE Token = NULL, LowToken = NULL;
    SID_IDENTIFIER_AUTHORITY Authority = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    PSID LowSid = NULL;
    TOKEN_MANDATORY_LABEL Label;
    ULONG Failures, Length;
    PVOID Buffer;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_IMPERSONATE, &Token) ||
        !DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &LowToken) ||
        !AllocateAndInitializeSid(&Authority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &LowSid))
    {
        skip("cannot build a low impersonation token, error %lu\n", GetLastError());
        goto Done;
    }
    Label.Label.Sid = LowSid;
    Label.Label.Attributes = SE_GROUP_INTEGRITY;
    if (!SetTokenInformation(LowToken, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(LowSid)) ||
        !SetThreadToken(NULL, LowToken))
    {
        skip("cannot impersonate a low integrity token, error %lu\n", GetLastError());
        goto Done;
    }

    /* this thread impersonates Low inside the (not low) process: refused like a low process */
    Failures = LowCheck(SystemHandleInformation,
                        FIELD_OFFSET(SYSTEM_HANDLE_INFORMATION, Handles),
                        sizeof(SYSTEM_HANDLE_TABLE_ENTRY_INFO));
    Failures += LowCheck(SystemExtendedHandleInformation,
                         FIELD_OFFSET(SYSTEM_HANDLE_INFORMATION_EX, Handles),
                         sizeof(SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX));
    ok(RevertToSelf(), "RevertToSelf failed: %lu\n", GetLastError());
    ok(Failures == 0, "%lu cells of the impersonating thread failed\n", Failures);

    /* back on the process token the lists are available again */
    Buffer = QueryInfo(SystemHandleInformation, &Length);
    ok(Buffer != NULL, "class 16 after the revert failed\n");
    if (Buffer)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    Buffer = QueryInfo(SystemExtendedHandleInformation, &Length);
    ok(Buffer != NULL, "class 64 after the revert failed\n");
    if (Buffer)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);

Done:
    if (LowSid)
        FreeSid(LowSid);
    if (LowToken)
        CloseHandle(LowToken);
    if (Token)
        CloseHandle(Token);
}

START_TEST(NtQuerySystemHandleList)
{
    ULONG Start = GetTickCount();

    Test_OwnHandleCount();
    Test_AllProcesses();
    Test_SameCount();
    Test_RequiredSize(SystemHandleInformation,
                      FIELD_OFFSET(SYSTEM_HANDLE_INFORMATION, Handles),
                      sizeof(SYSTEM_HANDLE_TABLE_ENTRY_INFO));
    Test_RequiredSize(SystemExtendedHandleInformation,
                      FIELD_OFFSET(SYSTEM_HANDLE_INFORMATION_EX, Handles),
                      sizeof(SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX));
    Test_FullWidthValues();
    Test_LowIntegrity();
    Test_ImpersonatedLow();
    trace("the test took %lu ms\n", GetTickCount() - Start);
}
