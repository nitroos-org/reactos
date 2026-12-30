/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A child created suspended has not started, however long it waits: it takes a primary token
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The rule is measured in ProcessTokenCopy: ProcessAccessToken succeeds for a child created suspended that never ran
 * and fails with STATUS_NOT_SUPPORTED for one that ran. Here many children wait for different times before the token
 * is assigned, so that their first thread reaches its start-up suspension on any processor, also a busy one.
 */

#include "precomp.h"
#include <ndk/psfuncs.h>

#define CHILD_COUNT 400
/* No new child after this time; each wait below is short, so the whole test stays under a minute */
#define TIME_LIMIT 30000
#define CHILD_EXIT_CODE 0x5AFE

static NTSTATUS SetToken(HANDLE Process, HANDLE Token)
{
    PROCESS_ACCESS_TOKEN Access;

    Access.Token = Token;
    Access.Thread = NULL;
    return NtSetInformationProcess(Process, ProcessAccessToken, &Access, sizeof(Access));
}

static HANDLE NewToken(HANDLE Source)
{
    HANDLE New = NULL;

    if (!DuplicateTokenEx(Source, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &New))
        return NULL;
    return New;
}

START_TEST(SuspendedChildToken)
{
    CHAR Exe[MAX_PATH], CommandLine[MAX_PATH + 64];
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    HANDLE Self, Token;
    NTSTATUS Status, FirstStatus = STATUS_SUCCESS;
    DWORD Start, Code;
    ULONG i, Created = 0, Assigned = 0, Refused = 0;
    BOOL Ended = TRUE;
    char **Argv;
    int Argc;

    Argc = winetest_get_mainargs(&Argv);
    if (Argc >= 3 && !strcmp(Argv[2], "child"))
        ExitProcess(CHILD_EXIT_CODE);

    GetModuleFileNameA(NULL, Exe, _countof(Exe));
    StringCbPrintfA(CommandLine, sizeof(CommandLine), "\"%s\" SuspendedChildToken child", Exe);
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Self))
    {
        ok(FALSE, "OpenProcessToken failed: %lu\n", GetLastError());
        return;
    }

    Start = GetTickCount();
    for (i = 0; i < CHILD_COUNT && Ended && GetTickCount() - Start < TIME_LIMIT; i++)
    {
        if (!CreateProcessA(Exe, CommandLine, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &Si, &Pi))
        {
            ok(FALSE, "child %lu: CreateProcess failed: %lu\n", i, GetLastError());
            break;
        }
        Created++;

        /* 0 to 3 ticks */
        if (i % 4) Sleep((i % 4) * 10);

        Token = NewToken(Self);
        Status = SetToken(Pi.hProcess, Token);
        CloseHandle(Token);
        if (Status == STATUS_PRIVILEGE_NOT_HELD && !Assigned && !Refused)
        {
            /* The account may not assign a primary token: nothing to test */
            TerminateProcess(Pi.hProcess, 0);
            CloseHandle(Pi.hThread);
            CloseHandle(Pi.hProcess);
            CloseHandle(Self);
            skip("the caller may not assign a primary token\n");
            return;
        }
        if (NT_SUCCESS(Status))
        {
            Assigned++;
        }
        else
        {
            if (!Refused++) FirstStatus = Status;
        }

        /* Every eighth child runs to its end with the new token */
        if (i % 8 == 7)
        {
            ok(ResumeThread(Pi.hThread) == 1, "child %lu: not suspended once\n", i);
            Ended = (WaitForSingleObject(Pi.hProcess, 10000) == WAIT_OBJECT_0);
            ok(Ended, "child %lu does not end\n", i);
            Code = 0;
            GetExitCodeProcess(Pi.hProcess, &Code);
            ok(Code == CHILD_EXIT_CODE, "child %lu: exit code 0x%lx\n", i, Code);
        }
        TerminateProcess(Pi.hProcess, 0);
        WaitForSingleObject(Pi.hProcess, 5000);
        CloseHandle(Pi.hThread);
        CloseHandle(Pi.hProcess);
    }
    trace("%lu of %u children, %lu took the token, %lu refused, %lu ms\n", Created, CHILD_COUNT, Assigned, Refused, GetTickCount() - Start);
    ok(Created != 0, "no child was created\n");
    ok(Refused == 0, "%lu of %lu suspended children refused the token, the first with 0x%08lx\n",
       Refused, Created, FirstStatus);
    CloseHandle(Self);
}
