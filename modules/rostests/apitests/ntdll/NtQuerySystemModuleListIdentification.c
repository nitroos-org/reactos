/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A low integrity process that impersonates a token of a higher integrity level gets no more from
 *              SystemModuleInformation than a low integrity process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A process can only impersonate a token of a higher level than its own at Identification level (a server
 * reading the identity of a client). The level of the impersonation token must not raise the level of the
 * calling thread above that of the process: the module list is refused with STATUS_ACCESS_DENIED and a
 * returned length of 0, the buffer is not written. Functional test: it checks the refusal and prints no
 * content of the list.
 * Not measured on Windows: what a Low process impersonating a Medium token at Identification level gets.
 * The expected values are those of the Low cells measured on Windows 10 22H2 x64 (RESULTS-W6, row W6-10:
 * STATUS_ACCESS_DENIED, length 0, for no buffer, 16 bytes and 1 MiB); the claim that this cell behaves like
 * them is the safe choice of this tree, not a measurement.
 */

#include "precomp.h"

#define SENTINEL        0x5a
#define WORKER_NAME     "NtQuerySystemModuleListIdentificationWorker"
#define WORKER_WAIT     20000
#define EXIT_NOT_LOW    0x7FFF
#define EXIT_NO_TOKEN   0x7FFE
#define EXIT_NOT_IDENT  0x7FFD

static
BOOLEAN
SetLevel(
    _In_ HANDLE Token,
    _In_ ULONG Rid)
{
    SID_IDENTIFIER_AUTHORITY Authority = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    TOKEN_MANDATORY_LABEL Label;
    PSID Sid = NULL;
    BOOLEAN Ok;

    if (!AllocateAndInitializeSid(&Authority, 1, Rid, 0, 0, 0, 0, 0, 0, 0, &Sid))
        return FALSE;
    Label.Label.Sid = Sid;
    Label.Label.Attributes = SE_GROUP_INTEGRITY;
    Ok = SetTokenInformation(Token, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(Sid));
    FreeSid(Sid);
    return Ok;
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

/* The worker: a low integrity process; argv[3] is the value of an inherited handle of a Medium impersonation
   token. The exit code is the number of failed cells, or one of the EXIT_* codes when the setup is not met. */
START_TEST(NtQuerySystemModuleListIdentificationWorker)
{
    static const ULONG Sizes[] = { 0, 16, 0x100000 };
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    HANDLE Medium, ThreadToken;
    ULONG Failures = 0, i, Length, Level = 0xFFFF, Size;
    PUCHAR Buffer;
    NTSTATUS Status;

    if (argc < 4 || strcmp(argv[2], "child"))
    {
        skip("not started by NtQuerySystemModuleListIdentification\n");
        return;
    }
    if (!IsLowIntegrity())
        ExitProcess(EXIT_NOT_LOW);

    Medium = (HANDLE)(ULONG_PTR)strtoul(argv[3], NULL, 16);
    if (!SetThreadToken(NULL, Medium))
    {
        printf("WORKER: SetThreadToken failed: %lu\n", GetLastError());
        ExitProcess(EXIT_NO_TOKEN);
    }
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &ThreadToken) ||
        !GetTokenInformation(ThreadToken, TokenImpersonationLevel, &Level, sizeof(Level), &Size))
    {
        printf("WORKER: cannot read the impersonation level: %lu\n", GetLastError());
        ExitProcess(EXIT_NO_TOKEN);
    }
    CloseHandle(ThreadToken);
    if (Level != SecurityIdentification)
    {
        printf("WORKER: the token is impersonated at level %lu, not at Identification (1): setup not met\n", Level);
        ExitProcess(EXIT_NOT_IDENT);
    }

    Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, 0x100000);
    if (!Buffer)
        ExitProcess(1);
    for (i = 0; i < RTL_NUMBER_OF(Sizes); i++)
    {
        RtlFillMemory(Buffer, 0x100000, SENTINEL);
        Length = 0xDEADBEEF;
        Status = NtQuerySystemInformation(SystemModuleInformation, Sizes[i] ? Buffer : NULL, Sizes[i], &Length);
        if (Status != STATUS_ACCESS_DENIED || Length != 0 || (Sizes[i] && Buffer[0] != SENTINEL))
        {
            printf("WORKER: size %lu: status 0x%lx length %lu, expected 0xC0000022, 0, untouched\n",
                   Sizes[i], (ULONG)Status, Length);
            Failures++;
        }
    }
    RevertToSelf();
    ExitProcess(Failures);
}

START_TEST(NtQuerySystemModuleListIdentification)
{
    HANDLE Token = NULL, LowToken = NULL, MediumToken = NULL;
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 96];
    DWORD Wait, ExitCode = 0xDEAD;
    BOOL Wow64 = FALSE;

    IsWow64Process(GetCurrentProcess(), &Wow64);
    if (Wow64)
    {
        skip("a 32-bit process has no translation of SystemModuleInformation yet\n");
        return;
    }
    if (IsLowIntegrity())
    {
        skip("the parent of the row must not be a low integrity process\n");
        return;
    }

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &Token) ||
        !DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &LowToken) ||
        !SetLevel(LowToken, SECURITY_MANDATORY_LOW_RID) ||
        !DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &MediumToken) ||
        !SetLevel(MediumToken, SECURITY_MANDATORY_MEDIUM_RID))
    {
        skip("cannot build the tokens, error %lu\n", GetLastError());
        goto Done;
    }
    /* the child inherits the handle of the Medium impersonation token, with the same value */
    if (!SetHandleInformation(MediumToken, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) ||
        !GetModuleFileNameW(NULL, Path, RTL_NUMBER_OF(Path)))
    {
        skip("cannot prepare the worker, error %lu\n", GetLastError());
        goto Done;
    }
    StringCbPrintfW(Command, sizeof(Command), L"\"%ls\" " L"" WORKER_NAME L" child %Ix", Path, (ULONG_PTR)MediumToken);
    if (!CreateProcessAsUserW(LowToken, NULL, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Si, &Pi))
    {
        skip("cannot start the low integrity worker, error %lu\n", GetLastError());
        goto Done;
    }
    Wait = WaitForSingleObject(Pi.hProcess, WORKER_WAIT);
    ok(Wait == WAIT_OBJECT_0, "the low integrity worker did not finish: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(Pi.hProcess, 1);
    else if (GetExitCodeProcess(Pi.hProcess, &ExitCode))
        ok(ExitCode == 0, "the worker reported 0x%lx (0x7FFF not low, 0x7FFE no token, 0x7FFD not at Identification level)\n",
           ExitCode);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);

Done:
    if (MediumToken)
        CloseHandle(MediumToken);
    if (LowToken)
        CloseHandle(LowToken);
    if (Token)
        CloseHandle(Token);
}
