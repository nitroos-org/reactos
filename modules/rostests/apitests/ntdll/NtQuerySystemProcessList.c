/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the process lists of NtQuerySystemInformation as seen by a caller of low integrity:
 *              class 5 SystemProcessInformation, class 53 SystemSessionProcessInformation and class 57
 *              SystemExtendedProcessInformation
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 x64: the lists are not refused to a caller of Low integrity, they are filtered.
 * A Low caller sees the idle process (class 5 and 57), its own process, its console host and the other Low
 * processes; it does not see System (pid 4), explorer or any process of Medium or higher integrity. The filter
 * follows the effective token of the calling thread: a thread that impersonates Low inside a High process does
 * not see that process either. The start addresses of the threads that it gets are in user mode, the StackBase and
 * StackLimit of class 57 are 0 for its own threads while Win32StartAddress and TebBase are set. A caller of
 * Medium or High integrity gets all processes (System included).
 * Not measured on Windows: a Low process whose thread impersonates a token of a higher level, a caller in an
 * AppContainer, a standard user at Medium, the stack limits of the threads of another Low process.
 */

#include "precomp.h"

#define LOW_WORKER_NAME "NtQuerySystemProcessListLow"
#define LOW_WORKER_WAIT 20000
#define BUFSIZE         0x100000

typedef struct _LIST_FACTS
{
    BOOLEAN HasPid0;
    BOOLEAN HasPid4;
    BOOLEAN HasOwn;
    BOOLEAN HasParent;
    ULONG   Processes;
    ULONG   KernelStarts;       /* thread start addresses (and Win32StartAddress) in kernel range */
    ULONG   OwnThreads;
    ULONG   OwnBadStack;        /* own threads with StackBase or StackLimit not 0 */
    ULONG   OwnNoWin32Start;
    ULONG   OwnNoTeb;
    ULONG   KernelWords;        /* 64-bit: words of the whole buffer in the kernel range */
} LIST_FACTS;

/* A 32-bit process on a 64-bit system: the WoW64 translation exists for class 5 only */
static
BOOLEAN
ClassMissing(
    _In_ ULONG Class)
{
#ifdef _WIN64
    return FALSE;
#else
    BOOL Wow64 = FALSE;

    if (Class == SystemProcessInformation)
        return FALSE;
    return IsWow64Process(GetCurrentProcess(), &Wow64) && Wow64;
#endif
}

static
BOOLEAN
GetList(
    _In_ ULONG Class,
    _Out_ PVOID *Buffer,
    _Out_ PULONG Length,
    _Out_ PNTSTATUS Status)
{
    SYSTEM_SESSION_PROCESS_INFORMATION Session;
    ULONG Size = BUFSIZE, Attempt;

    *Buffer = NULL;
    for (Attempt = 0; Attempt < 4; Attempt++)
    {
        PVOID Mem = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);

        if (!Mem)
            return FALSE;
        *Length = 0;
        if (Class == SystemSessionProcessInformation)
        {
            Session.SessionId = NtCurrentPeb()->SessionId;
            Session.SizeOfBuf = Size;
            Session.Buffer = Mem;
            *Status = NtQuerySystemInformation(Class, &Session, sizeof(Session), Length);
        }
        else
        {
            *Status = NtQuerySystemInformation(Class, Mem, Size, Length);
        }
        if (*Status == STATUS_INFO_LENGTH_MISMATCH)
        {
            RtlFreeHeap(RtlGetProcessHeap(), 0, Mem);
            Size = *Length + 0x10000;
            continue;
        }
        *Buffer = Mem;
        return TRUE;
    }
    return FALSE;
}

static
void
Analyze(
    _In_ ULONG Class,
    _In_ PVOID Buffer,
    _In_ ULONG Length,
    _In_ ULONG_PTR ParentPid,
    _Out_ LIST_FACTS *Facts)
{
    PSYSTEM_PROCESS_INFORMATION Spi = Buffer;
    const ULONG ThreadSize = (Class == SystemExtendedProcessInformation) ?
        sizeof(SYSTEM_EXTENDED_THREAD_INFORMATION) : sizeof(SYSTEM_THREAD_INFORMATION);
    ULONG_PTR MaxUser = 0x7FFFFFFF;
    SYSTEM_BASIC_INFORMATION Basic;
    ULONG_PTR OwnPid = (ULONG_PTR)NtCurrentTeb()->ClientId.UniqueProcess;
    ULONG Offset = 0, i;

    RtlZeroMemory(Facts, sizeof(*Facts));
    if (NT_SUCCESS(NtQuerySystemInformation(SystemBasicInformation, &Basic, sizeof(Basic), NULL)))
        MaxUser = Basic.MaximumUserModeAddress;

    for (;;)
    {
        PUCHAR Thread = (PUCHAR)(Spi + 1);

        Facts->Processes++;
        if ((ULONG_PTR)Spi->UniqueProcessId == 0)
            Facts->HasPid0 = TRUE;
        if ((ULONG_PTR)Spi->UniqueProcessId == 4)
            Facts->HasPid4 = TRUE;
        if ((ULONG_PTR)Spi->UniqueProcessId == ParentPid)
            Facts->HasParent = TRUE;
        if ((ULONG_PTR)Spi->UniqueProcessId == OwnPid)
            Facts->HasOwn = TRUE;
        for (i = 0; i < Spi->NumberOfThreads; i++, Thread += ThreadSize)
        {
            PSYSTEM_THREAD_INFORMATION Info = (PSYSTEM_THREAD_INFORMATION)Thread;
            PSYSTEM_EXTENDED_THREAD_INFORMATION Ex = (PSYSTEM_EXTENDED_THREAD_INFORMATION)Thread;
            BOOLEAN Own = (ULONG_PTR)Spi->UniqueProcessId == OwnPid;

            if ((ULONG_PTR)Info->StartAddress > MaxUser)
                Facts->KernelStarts++;
            if (Class == SystemExtendedProcessInformation && (ULONG_PTR)Ex->Win32StartAddress > MaxUser)
                Facts->KernelStarts++;
            if (Own)
            {
                Facts->OwnThreads++;
                if (Class == SystemExtendedProcessInformation)
                {
                    if (Ex->StackBase || Ex->StackLimit)
                        Facts->OwnBadStack++;
                    if (!Ex->Win32StartAddress)
                        Facts->OwnNoWin32Start++;
                    if (!Ex->TebBase)
                        Facts->OwnNoTeb++;
                }
            }
        }
        if (!Spi->NextEntryOffset)
            break;
        Offset += Spi->NextEntryOffset;
        if (Offset >= Length)
            break;
        Spi = (PSYSTEM_PROCESS_INFORMATION)((PUCHAR)Buffer + Offset);
    }

#ifdef _WIN64
    for (i = 0; i + sizeof(ULONG_PTR) <= Length; i += sizeof(ULONG_PTR))
        if (*(PULONG_PTR)((PUCHAR)Buffer + i) >= 0xFFFF800000000000ULL)
            Facts->KernelWords++;
#endif
}

/* The cells a caller below Medium gets, by the class; Failures counts the cells that differ */
static
ULONG
LowCheck(
    _In_ ULONG Class,
    _In_ ULONG_PTR ParentPid,
    _In_ BOOLEAN OwnProcessVisible)
{
    PVOID Buffer;
    ULONG Length, Failures = 0;
    NTSTATUS Status;
    LIST_FACTS F;

    if (ClassMissing(Class))
        return 0;
    if (!GetList(Class, &Buffer, &Length, &Status))
    {
        printf("LOW: class %lu: no buffer\n", Class);
        return 1;
    }
    if (Status != STATUS_SUCCESS)
    {
        printf("LOW: class %lu: status 0x%lx, expected a list\n", Class, (ULONG)Status);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
        return 1;
    }
    Analyze(Class, Buffer, Length, ParentPid, &F);
    if (F.HasPid4 || F.HasParent)
    {
        printf("LOW: class %lu: lists pid 4 (%d) or the parent (%d)\n", Class, F.HasPid4, F.HasParent);
        Failures++;
    }
    if (F.HasOwn != OwnProcessVisible)
    {
        printf("LOW: class %lu: own process listed %d, expected %d\n", Class, F.HasOwn, OwnProcessVisible);
        Failures++;
    }
    if (Class != SystemSessionProcessInformation && !F.HasPid0)
    {
        printf("LOW: class %lu: the idle process is not listed\n", Class);
        Failures++;
    }
    if (F.KernelStarts)
    {
        printf("LOW: class %lu: %lu start addresses in kernel mode\n", Class, F.KernelStarts);
        Failures++;
    }
    if (F.KernelWords)
    {
        printf("LOW: class %lu: %lu words of the buffer in the kernel range\n", Class, F.KernelWords);
        Failures++;
    }
    if (OwnProcessVisible && Class == SystemExtendedProcessInformation &&
        (F.OwnBadStack || F.OwnNoWin32Start || F.OwnNoTeb || !F.OwnThreads))
    {
        printf("LOW: class 57: own threads %lu, with a stack limit %lu, without Win32StartAddress %lu, without TebBase %lu\n",
               F.OwnThreads, F.OwnBadStack, F.OwnNoWin32Start, F.OwnNoTeb);
        Failures++;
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

/* The worker: runs with a low integrity primary token; the exit code is the number of failed cells.
   argv[3] is the pid of the parent, which must not be visible. */
START_TEST(NtQuerySystemProcessListLow)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    ULONG Failures = 0;
    ULONG_PTR ParentPid;

    if (argc < 4 || strcmp(argv[2], "child"))
    {
        skip("not started by NtQuerySystemProcessList\n");
        return;
    }
    if (!IsLowIntegrity())
        ExitProcess(0x7FFF);
    ParentPid = (ULONG_PTR)strtoul(argv[3], NULL, 10);

    Failures += LowCheck(SystemProcessInformation, ParentPid, TRUE);
    Failures += LowCheck(SystemSessionProcessInformation, ParentPid, TRUE);
    Failures += LowCheck(SystemExtendedProcessInformation, ParentPid, TRUE);
    ExitProcess(Failures);
}

static
void
Test_Medium(void)
{
    static const ULONG Classes[] = { SystemProcessInformation, SystemSessionProcessInformation,
                                     SystemExtendedProcessInformation };
    ULONG i, Length;
    PVOID Buffer;
    NTSTATUS Status;
    LIST_FACTS F;

    for (i = 0; i < RTL_NUMBER_OF(Classes); i++)
    {
        if (ClassMissing(Classes[i]))
            continue;
        ok(GetList(Classes[i], &Buffer, &Length, &Status), "class %lu: no buffer\n", Classes[i]);
        if (!Buffer)
            continue;
        ok_ntstatus(Status, STATUS_SUCCESS);
        Analyze(Classes[i], Buffer, Length, (ULONG_PTR)-1, &F);
        ok(F.HasOwn, "class %lu: own process not listed\n", Classes[i]);
        if (Classes[i] != SystemSessionProcessInformation)
        {
            ok(F.HasPid0, "class %lu: the idle process is not listed\n", Classes[i]);
            ok(F.HasPid4, "class %lu: System is not listed\n", Classes[i]);
        }
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    }
}

static
BOOL
MakeLowToken(
    _In_ TOKEN_TYPE Type,
    _Out_ PHANDLE LowToken,
    _Out_ PSID *LowSid)
{
    HANDLE Token = NULL;
    SID_IDENTIFIER_AUTHORITY Authority = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    TOKEN_MANDATORY_LABEL Label;
    BOOL Ok;

    *LowToken = NULL;
    *LowSid = NULL;
    Ok = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_IMPERSONATE, &Token) &&
         DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, Type, LowToken) &&
         AllocateAndInitializeSid(&Authority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, LowSid);
    if (Ok)
    {
        Label.Label.Sid = *LowSid;
        Label.Label.Attributes = SE_GROUP_INTEGRITY;
        Ok = SetTokenInformation(*LowToken, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(*LowSid));
    }
    if (Token)
        CloseHandle(Token);
    return Ok;
}

static
void
Test_LowProcess(void)
{
    HANDLE LowToken;
    PSID LowSid;
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 64];
    DWORD Wait, ExitCode = 0xDEAD;

    if (!MakeLowToken(TokenPrimary, &LowToken, &LowSid) || !GetModuleFileNameW(NULL, Path, RTL_NUMBER_OF(Path)))
    {
        skip("cannot build a low integrity token, error %lu\n", GetLastError());
        goto Done;
    }
    StringCbPrintfW(Command, sizeof(Command), L"\"%ls\" " L"" LOW_WORKER_NAME L" child %lu", Path, GetCurrentProcessId());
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
}

static
void
Test_ImpersonatedLow(void)
{
    HANDLE LowToken;
    PSID LowSid;
    ULONG Failures = 0, Length;
    PVOID Buffer;
    NTSTATUS Status;
    LIST_FACTS F;

    if (IsLowIntegrity())
    {
        skip("the test process itself is low\n");
        return;
    }
    if (!MakeLowToken(TokenImpersonation, &LowToken, &LowSid) || !SetThreadToken(NULL, LowToken))
    {
        skip("cannot impersonate a low integrity token, error %lu\n", GetLastError());
        goto Done;
    }

    /* the thread impersonates Low inside a process that is not low: the process is not in the list */
    Failures += LowCheck(SystemProcessInformation, (ULONG_PTR)-1, FALSE);
    Failures += LowCheck(SystemSessionProcessInformation, (ULONG_PTR)-1, FALSE);
    Failures += LowCheck(SystemExtendedProcessInformation, (ULONG_PTR)-1, FALSE);
    ok(RevertToSelf(), "RevertToSelf failed: %lu\n", GetLastError());
    ok(Failures == 0, "%lu cells of the impersonating thread failed\n", Failures);

    /* back on the process token: everything is listed again */
    ok(GetList(SystemProcessInformation, &Buffer, &Length, &Status), "class 5 after the revert\n");
    if (Buffer)
    {
        Analyze(SystemProcessInformation, Buffer, Length, (ULONG_PTR)-1, &F);
        ok(F.HasOwn && F.HasPid4, "after the revert: own process %d, System %d\n", F.HasOwn, F.HasPid4);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    }

Done:
    if (LowSid)
        FreeSid(LowSid);
    if (LowToken)
        CloseHandle(LowToken);
}

START_TEST(NtQuerySystemProcessList)
{
    Test_Medium();
    Test_LowProcess();
    Test_ImpersonatedLow();
}
