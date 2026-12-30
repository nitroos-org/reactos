/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Every hard error of many short processes is answered, and the subsystem server keeps nothing of them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The boxes are service notification boxes with a timeout of a tenth of a second.
 */

#define WIN32_NO_STATUS
#include <apitest.h>
#include <ndk/ntndk.h>
#include <winuser.h>
#include <stdio.h>
#include <string.h>

#define AT_ONCE     8
#define ROUNDS      6
#define CALLS       4
#define TIMEOUT     100

/* The exit code is the number of calls that came back with an answer, and above it the number of boxes that ran out
   their time: the box was shown, so the server has handled the call */
static UINT RunClient(void)
{
    UNICODE_STRING Text, Caption;
    ULONG_PTR Parameters[4];
    ULONG Response;
    DWORD Start;
    UINT i, Answered = 0, Shown = 0;

    /* in the mode of the test program the kernel answers without the server */
    SetErrorMode(0);

    RtlInitUnicodeString(&Text, L"HardErrorAnswers test: a box that goes away by itself");
    RtlInitUnicodeString(&Caption, L"HardErrorAnswers");
    Parameters[0] = (ULONG_PTR)&Text;
    Parameters[1] = (ULONG_PTR)&Caption;
    Parameters[2] = MB_OK;
    Parameters[3] = TIMEOUT;
    for (i = 0; i < CALLS; i++)
    {
        Start = GetTickCount();
        if (NT_SUCCESS(NtRaiseHardError(STATUS_SERVICE_NOTIFICATION, 4, 3, Parameters, OptionOk, &Response)))
            Answered++;
        if (GetTickCount() - Start >= TIMEOUT / 2)
            Shown++;
    }
    return Answered | Shown << 8;
}

/* The handles the servers of all sessions have open: one of them gets the hard errors. 0 when they cannot be read */
static ULONG ServerHandles(void)
{
    static BYTE Buffer[0x80000];
    PSYSTEM_PROCESS_INFORMATION Info = (PSYSTEM_PROCESS_INFORMATION)Buffer;
    static const UNICODE_STRING Name = RTL_CONSTANT_STRING(L"csrss.exe");
    ULONG Handles = 0;

    if (!NT_SUCCESS(NtQuerySystemInformation(SystemProcessInformation, Buffer, sizeof(Buffer), NULL)))
        return 0;
    for (;;)
    {
        if (RtlEqualUnicodeString(&Info->ImageName, &Name, TRUE))
            Handles += Info->HandleCount;
        if (!Info->NextEntryOffset)
            return Handles;
        Info = (PSYSTEM_PROCESS_INFORMATION)((PBYTE)Info + Info->NextEntryOffset);
    }
}

/* Returns the number of boxes that were shown */
static UINT RunRound(void)
{
    CHAR Path[MAX_PATH], Command[MAX_PATH + 64];
    PROCESS_INFORMATION Clients[AT_ONCE];
    DWORD Code, Wait;
    UINT Shown = 0;
    int i;

    GetModuleFileNameA(NULL, Path, _countof(Path));
    for (i = 0; i < AT_ONCE; i++)
    {
        STARTUPINFOA si = { sizeof(si) };

        sprintf(Command, "\"%s\" HardErrorAnswers client", Path);
        if (!CreateProcessA(NULL, Command, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &si, &Clients[i]))
        {
            ok(0, "Cannot start a client: %lu\n", GetLastError());
            Clients[i].hProcess = NULL;
        }
    }
    for (i = 0; i < AT_ONCE; i++)
    {
        if (!Clients[i].hProcess)
            continue;
        Code = 0xdead;
        Wait = WaitForSingleObject(Clients[i].hProcess, 20000);
        ok(Wait == WAIT_OBJECT_0, "Client %d waits for an answer: %lu\n", i, Wait);
        if (Wait != WAIT_OBJECT_0)
            TerminateProcess(Clients[i].hProcess, 1);
        else
            GetExitCodeProcess(Clients[i].hProcess, &Code);
        ok((Code & 0xff) == CALLS, "%lx calls of client %d were answered, expected %d\n", Code & 0xff, i, CALLS);
        if (Code != 0xdead)
            Shown += Code >> 8;
        CloseHandle(Clients[i].hThread);
        CloseHandle(Clients[i].hProcess);
    }
    return Shown;
}

START_TEST(HardErrorAnswers)
{
    USEROBJECTFLAGS Flags;
    PCHAR *Argv;
    ULONG Before, After = 0;
    UINT Shown = 0;
    int i;

    if (winetest_get_mainargs(&Argv) >= 3)
        ExitProcess(RunClient());

    if (!GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &Flags, sizeof(Flags), NULL) ||
        !(Flags.dwFlags & WSF_VISIBLE))
    {
        skip("No interactive window station\n");
        return;
    }

    /* the first round brings the threads of the server that the others use again */
    RunRound();
    Sleep(1000);
    Before = ServerHandles();
    ok(Before != 0, "Cannot read the number of handles of the server\n");

    for (i = 0; i < ROUNDS; i++)
        Shown += RunRound();
    ok(Shown != 0, "No box was shown\n");

    /* The server may start a few threads more. A record that is kept holds the handles of a process and a thread, two
       for every client */
    for (i = 0; i < 50; i++)
    {
        After = ServerHandles();
        if (After < Before + AT_ONCE * ROUNDS)
            break;
        Sleep(100);
    }
    trace("%u boxes of %d calls shown, handles of the server: %lu, then %lu\n", Shown, AT_ONCE * ROUNDS * CALLS, Before, After);
    ok(After < Before + AT_ONCE * ROUNDS, "The server has %lu handles more after %d clients\n",
       After - Before, AT_ONCE * ROUNDS);
}
