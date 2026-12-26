/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the module list of NtQuerySystemInformation: class 11 SystemModuleInformation,
 *              and EnumDeviceDrivers, which reads it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The list holds the load address of every driver, so it is refused below Medium integrity. Measured on
 * Windows 10 22H2 x64, for a 64-bit caller and for a 32-bit caller under WoW64:
 *  - a caller with a High token (also with every privilege removed) or a Medium token gets the list: 177
 *    modules, the first is the kernel, a call without a buffer gets STATUS_INFO_LENGTH_MISMATCH with the
 *    length of the list;
 *  - a caller with a Low token gets STATUS_ACCESS_DENIED and the returned length is left as the caller set it, for a call without a
 *    buffer, for a buffer of 16 bytes and for a buffer of 1 MiB: the refusal does not wait for the buffer
 *    tests, and the buffer is not written;
 *  - a thread that impersonates a Low token inside a High process is refused the same way: the effective
 *    token decides, not the token of the process;
 *  - EnumDeviceDrivers called by a Low process returns FALSE with error 5 (ERROR_ACCESS_DENIED).
 * Not measured: a standard user at Medium, a process in an AppContainer, a native 32-bit Windows.
 * The rows run for a 64-bit and for a 32-bit caller; the layout checks follow the caller's own structures.
 * A 32-bit caller under WoW64 reads the low 32 bits of each load address, no Section and no MappedBase, and
 * gets no entry in a buffer that is short of the list by 283 bytes or more; one that is a single byte short
 * gets all entries but the last (measured on Windows 10 19045, the sizes between are not).
 */

#include "precomp.h"

#include <psapi.h>

#define SENTINEL        0x5a
#define LOW_WORKER_NAME "NtQuerySystemModuleListLow"
#define LOW_WORKER_WAIT 20000

typedef BOOL (WINAPI *PFN_EnumDeviceDrivers)(LPVOID *, DWORD, LPDWORD);

static
BOOLEAN
IsWow64(VOID)
{
    BOOL Wow64 = FALSE;

    IsWow64Process(GetCurrentProcess(), &Wow64);
    return Wow64;
}

/* The three calls measured on Windows at Low: no buffer, 16 bytes, 1 MiB. Returns the number of failed cells. */
static
ULONG
RefusedCheck(
    _In_ PCSTR Who,
    _In_ SYSTEM_INFORMATION_CLASS Class)
{
    static const ULONG Sizes[] = { 0, 16, 0x100000 };
    ULONG Failures = 0, i, Length;
    PUCHAR Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, 0x100000);
    NTSTATUS Status;

    if (!Buffer)
        return 1;
    for (i = 0; i < RTL_NUMBER_OF(Sizes); i++)
    {
        RtlFillMemory(Buffer, 0x100000, SENTINEL);
        Length = 0xDEADBEEF;
        Status = NtQuerySystemInformation(Class, Sizes[i] ? Buffer : NULL, Sizes[i], &Length);
        if (Status != STATUS_ACCESS_DENIED || Length != 0xDEADBEEF || (Sizes[i] && Buffer[0] != SENTINEL))
        {
            printf("%s class %lu: size %lu: status 0x%lx length %lu first byte 0x%x, expected 0xC0000022, 0xdeadbeef, untouched\n",
                   Who, (ULONG)Class, Sizes[i], (ULONG)Status, Length, Sizes[i] ? Buffer[0] : 0);
            Failures++;
        }
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
    return Failures;
}

/*
 * Buffers too small for the list: none, 1 and 3 bytes, the header alone, one byte less than one entry, one
 * entry, one entry and 16 bytes, half the list, 285, 284, 283 bytes and one byte less than the list. All give
 * the length of the list, except the last one under WoW64, and the count once the header fits. Under WoW64 no
 * entry is written, except in the last one, which gets all but the last entry. What a 64-bit caller gets of an
 * entry in part is not checked.
 */
static
VOID
Test_ShortBuffer(
    _In_ ULONG Needed,
    _In_ ULONG Count)
{
    const ULONG Header = FIELD_OFFSET(RTL_PROCESS_MODULES, Modules);
    const ULONG Entry = sizeof(RTL_PROCESS_MODULE_INFORMATION);
    const ULONG Sizes[] = { 0, 1, 3, Header, Header + Entry - 1, Header + Entry, Header + Entry + 16,
                            Needed / 2, Needed - 285, Needed - 284, Needed - 283, Needed - 1 };
    PUCHAR Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, Needed);
    PRTL_PROCESS_MODULES Modules = (PRTL_PROCESS_MODULES)Buffer;
    ULONG i, j, Size, Length, Written;
    NTSTATUS Status;
    BOOLEAN Last;

    if (!Buffer)
    {
        skip("no memory\n");
        return;
    }
    for (i = 0; i < RTL_NUMBER_OF(Sizes); i++)
    {
        Size = Sizes[i];
        Last = (Size == Needed - 1);
        RtlFillMemory(Buffer, Needed, SENTINEL);
        Length = 0xBAADAD;
        Status = NtQuerySystemInformation(SystemModuleInformation, Buffer, Size, &Length);
        ok(Status == STATUS_INFO_LENGTH_MISMATCH, "size %lu: status 0x%lx\n", Size, (ULONG)Status);
        if (IsWow64() && Last)
            ok(Length == 0xBAADAD, "size %lu: length %lu, expected none\n", Size, Length);
        else
            ok(Length == Needed, "size %lu: length %lu, expected %lu\n", Size, Length, Needed);

        if (Size < Header)
        {
            for (j = 0; j < Size; j++)
                ok(Buffer[j] == SENTINEL, "size %lu: byte %lu written\n", Size, j);
            continue;
        }
        ok(Modules->NumberOfModules == Count, "size %lu: count %lu, expected %lu\n",
           Size, Modules->NumberOfModules, Count);
        if (!IsWow64())
            continue;

        /* Where the writing has to stop */
        Written = Last ? Header + (Count - 1) * Entry : Header;
        if (Last)
            ok(Modules->Modules[Count - 2].LoadOrderIndex == Count - 2, "the last entry that fits is not filled\n");
        for (j = Written; j < Needed && Buffer[j] == SENTINEL; j++)
            ;
        ok(j == Needed, "size %lu: byte %lu written\n", Size, j);
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
}

/* The load addresses name the drivers, for a 32-bit caller by their low 32 bits */
static
VOID
Test_EnumDeviceDrivers(
    _In_ PRTL_PROCESS_MODULES Modules)
{
    typedef DWORD (WINAPI *PFN_GetDeviceDriverBaseNameA)(LPVOID, LPSTR, DWORD);
    HMODULE Psapi = LoadLibraryW(L"psapi.dll");
    PFN_EnumDeviceDrivers pEnumDeviceDrivers;
    PFN_GetDeviceDriverBaseNameA pGetDeviceDriverBaseNameA;
    PRTL_PROCESS_MODULE_INFORMATION Second = &Modules->Modules[1];
    LPVOID Bases[2] = { NULL, NULL };
    CHAR Name[256] = "";
    DWORD Needed = 0;
    BOOL Ret;

    pEnumDeviceDrivers = Psapi ? (PFN_EnumDeviceDrivers)GetProcAddress(Psapi, "EnumDeviceDrivers") : NULL;
    pGetDeviceDriverBaseNameA = Psapi ?
        (PFN_GetDeviceDriverBaseNameA)GetProcAddress(Psapi, "GetDeviceDriverBaseNameA") : NULL;
    if (!pEnumDeviceDrivers || !pGetDeviceDriverBaseNameA)
    {
        skip("EnumDeviceDrivers is not available\n");
        return;
    }
    Ret = pEnumDeviceDrivers(Bases, sizeof(Bases), &Needed);
    ok(Ret, "EnumDeviceDrivers failed: %lu\n", GetLastError());
    ok(Needed == Modules->NumberOfModules * sizeof(LPVOID), "needed %lu for %lu modules\n",
       Needed, Modules->NumberOfModules);
    ok(Bases[1] == Second->ImageBase, "base %p, expected %p\n", Bases[1], Second->ImageBase);
    pGetDeviceDriverBaseNameA(Bases[1], Name, sizeof(Name));
    ok(!strcmp(Name, (PCSTR)Second->FullPathName + Second->OffsetToFileName), "name %s, expected %s\n",
       Name, (PCSTR)Second->FullPathName + Second->OffsetToFileName);
}

/* The list as a Medium or High caller gets it: a non-zero count, the kernel first */
static
VOID
Test_Allowed(VOID)
{
    ULONG Length = 0, Size = 0x10000, Retries;
    PRTL_PROCESS_MODULES Modules = NULL;
    NTSTATUS Status;

    Status = NtQuerySystemInformation(SystemModuleInformation, NULL, 0, &Length);
    ok_ntstatus(Status, STATUS_INFO_LENGTH_MISMATCH);
    ok(Length > FIELD_OFFSET(RTL_PROCESS_MODULES, Modules), "no length for the list: %lu\n", Length);

    for (Retries = 0; Retries < 8; Retries++)
    {
        Size = max(Size, Length + 0x1000);
        Modules = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
        if (!Modules)
            return;
        Status = NtQuerySystemInformation(SystemModuleInformation, Modules, Size, &Length);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            break;
        RtlFreeHeap(RtlGetProcessHeap(), 0, Modules);
        Modules = NULL;
    }
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status) && Modules)
    {
        ULONG Count = Modules->NumberOfModules, i, Bad = 0;

        ok(Count > 1, "%lu modules in the list\n", Count);
        ok(Length == FIELD_OFFSET(RTL_PROCESS_MODULES, Modules) + Count * sizeof(Modules->Modules[0]),
           "length %lu for %lu modules\n", Length, Count);
        ok(strstr((PCSTR)Modules->Modules[0].FullPathName, "ntoskrnl") != NULL ||
           strstr((PCSTR)Modules->Modules[0].FullPathName, "ntkrnl") != NULL,
           "the first module is %s\n", Modules->Modules[0].FullPathName);
        for (i = 0; i < Count; i++)
        {
            PRTL_PROCESS_MODULE_INFORMATION Module = &Modules->Modules[i];

            if (Module->LoadOrderIndex != i || !Module->ImageBase || !Module->ImageSize || !Module->FullPathName[0] ||
                Module->OffsetToFileName >= sizeof(Module->FullPathName) ||
                (IsWow64() && (Module->Section || Module->MappedBase)))
            {
                Bad++;
            }
        }
        ok(Bad == 0, "%lu of %lu entries are wrong\n", Bad, Count);
        Test_ShortBuffer(Length, Count);
        Test_EnumDeviceDrivers(Modules);
    }
    if (Modules)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Modules);
}

static
BOOLEAN
LowerToken(
    _In_ HANDLE Token)
{
    SID_IDENTIFIER_AUTHORITY Authority = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    TOKEN_MANDATORY_LABEL Label;
    PSID LowSid = NULL;
    BOOLEAN Ok;

    if (!AllocateAndInitializeSid(&Authority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &LowSid))
        return FALSE;
    Label.Label.Sid = LowSid;
    Label.Label.Attributes = SE_GROUP_INTEGRITY;
    Ok = SetTokenInformation(Token, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(LowSid));
    FreeSid(LowSid);
    return Ok;
}

/* A thread of this (not low) process that impersonates a low token is refused; after it reverts it is not */
static
VOID
Test_ImpersonatedLow(VOID)
{
    HANDLE Token = NULL, LowToken = NULL;
    ULONG Failures, Length = 0;
    NTSTATUS Status;
    UCHAR Small[16];

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_IMPERSONATE, &Token) ||
        !DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &LowToken) ||
        !LowerToken(LowToken))
    {
        skip("cannot build a low impersonation token, error %lu\n", GetLastError());
        goto Done;
    }
    if (!SetThreadToken(NULL, LowToken))
    {
        skip("cannot impersonate, error %lu\n", GetLastError());
        goto Done;
    }
    Failures = RefusedCheck("IMPERSONATING LOW", SystemModuleInformation);
    if (is_reactos())
        Failures += RefusedCheck("IMPERSONATING LOW", SystemModuleInformationEx);
    ok(RevertToSelf(), "RevertToSelf failed: %lu\n", GetLastError());
    ok(Failures == 0, "%lu cells of the impersonating thread failed\n", Failures);

    /* back to the process token: the list is available again */
    Status = NtQuerySystemInformation(SystemModuleInformation, Small, sizeof(Small), &Length);
    ok(Status == STATUS_INFO_LENGTH_MISMATCH && Length > sizeof(Small), "after the revert: status 0x%lx, length %lu\n",
       (ULONG)Status, Length);

Done:
    if (LowToken)
        CloseHandle(LowToken);
    if (Token)
        CloseHandle(Token);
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

/* The worker: runs with a low integrity primary token; the exit code is the number of failed cells */
START_TEST(NtQuerySystemModuleListLow)
{
    ULONG Failures = 0;
    HMODULE Psapi;
    PFN_EnumDeviceDrivers pEnumDeviceDrivers;
    LPVOID Bases[8];
    DWORD Needed = 0;
    BOOL Ret;

    if (!IsLowIntegrity())
    {
        char **argv;
        int argc = winetest_get_mainargs(&argv);

        /* started by the parent but still not low: that is a failure of the parent's token, not a skip */
        if (argc > 2 && !strcmp(argv[2], "child"))
            ExitProcess(0x7FFF);
        skip("not started with a low integrity token by NtQuerySystemModuleList\n");
        return;
    }

    Failures += RefusedCheck("LOW", SystemModuleInformation);
    /* The extended list is refused the same way (not measured on Windows: ReactOS only) */
    if (is_reactos())
        Failures += RefusedCheck("LOW", SystemModuleInformationEx);

    Psapi = LoadLibraryW(L"psapi.dll");
    pEnumDeviceDrivers = Psapi ? (PFN_EnumDeviceDrivers)GetProcAddress(Psapi, "EnumDeviceDrivers") : NULL;
    if (!pEnumDeviceDrivers)
    {
        printf("LOW: EnumDeviceDrivers is not available\n");
        Failures++;
    }
    else
    {
        SetLastError(0xDEADBEEF);
        Ret = pEnumDeviceDrivers(Bases, sizeof(Bases), &Needed);
        if (Ret || GetLastError() != ERROR_ACCESS_DENIED)
        {
            printf("LOW: EnumDeviceDrivers: ret %d error %lu, expected 0, 5\n", Ret, GetLastError());
            Failures++;
        }
    }
    ExitProcess(Failures);
}

static
VOID
Test_LowProcess(VOID)
{
    HANDLE Token = NULL, LowToken = NULL;
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 64];
    DWORD Wait, ExitCode = 0xDEAD;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &Token) ||
        !DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &LowToken) ||
        !LowerToken(LowToken))
    {
        skip("cannot build a low integrity token, error %lu\n", GetLastError());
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
    if (LowToken)
        CloseHandle(LowToken);
    if (Token)
        CloseHandle(Token);
}

START_TEST(NtQuerySystemModuleList)
{
    if (IsLowIntegrity())
    {
        skip("the parent of the rows must not be a low integrity process\n");
        return;
    }

    Test_Allowed();
    Test_ImpersonatedLow();
    Test_LowProcess();
}
