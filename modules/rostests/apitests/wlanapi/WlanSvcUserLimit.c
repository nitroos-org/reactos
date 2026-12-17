/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The WLAN service keeps a limited number of client handles per user: a user that reached its own
 *              bound is refused (ERROR_REMOTE_SESSION_LIMIT_EXCEEDED) while another account still gets a handle,
 *              and the handles of a user come back when its process ends.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <lm.h>
#include <stdio.h>
#include <string.h>

#include "WlanSvcRaw.h"

#define USER_BOUND   128
#define HANDLES_ASKED 200
#define ROW_USER     L"WlanRowUser"
#define ROW_PASSWORD L"Wlan-Row-Test-2026!"

#define EXIT_LOGON   0x10000000
#define EXIT_IMPERS  0x20000000

static PVOID Handles[HANDLES_ASKED];

/* the child that runs as the throwaway account: one open, the exit code is its status */
static void OtherUserMain(void)
{
    HANDLE Token;
    PVOID Handle;
    DWORD Err;

    if (!LogonUserW(ROW_USER, L".", ROW_PASSWORD, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Token))
        ExitProcess(EXIT_LOGON | GetLastError());
    if (!ImpersonateLoggedOnUser(Token))
        ExitProcess(EXIT_IMPERS | GetLastError());
    Err = WlsRawOpen(&Handle);
    RevertToSelf();
    ExitProcess(Err);
}

/* the child that runs as the caller's own user: opens until refused, never closes, exit code is the count */
static void FillMain(void)
{
    PVOID Handle;
    DWORD Count = 0;

    while (Count < HANDLES_ASKED && WlsRawOpen(&Handle) == ERROR_SUCCESS)
        Count++;
    ExitProcess(Count);
}

static DWORD RunChild(const char *Self, const char *Arg, const char *Mode)
{
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char Cmd[MAX_PATH + 64];
    DWORD Code = 0xffffffff, Wait;

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    snprintf(Cmd, sizeof(Cmd), "\"%s\" %s %s", Self, Arg, Mode);
    if (!CreateProcessA(NULL, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "cannot start the %s process (%lu)\n", Mode, GetLastError());
        return Code;
    }
    Wait = WaitForSingleObject(pi.hProcess, 60000);
    ok(Wait == WAIT_OBJECT_0, "the %s process did not end: wait returned %lu\n", Mode, Wait);
    if (Wait == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &Code);
    else
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return Code;
}

static NET_API_STATUS AddRowUser(void)
{
    USER_INFO_1 Info;
    DWORD ParmErr;

    memset(&Info, 0, sizeof(Info));
    Info.usri1_name = (PWSTR)ROW_USER;
    Info.usri1_password = (PWSTR)ROW_PASSWORD;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    return NetUserAdd(NULL, 1, (PBYTE)&Info, &ParmErr);
}

START_TEST(WlanSvcUserLimit)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    unsigned int i, Opened = 0;
    DWORD Err = ERROR_SUCCESS, Code;
    NET_API_STATUS Net;
    PVOID Handle;
    int Try;

    if (argc >= 3 && !strcmp(argv[2], "other"))
    {
        OtherUserMain();
        return;
    }
    if (argc >= 3 && !strcmp(argv[2], "fill"))
    {
        FillMain();
        return;
    }

    Err = WlsRawOpen(&Handle);
    if (Err != ERROR_SUCCESS)
    {
        skip("the WLAN service does not answer (0x%lx)\n", Err);
        return;
    }
    WlsRawClose(&Handle);
    if (argc < 2)
    {
        skip("the program name is not known\n");
        return;
    }

    /* an account that a run left behind is removed first */
    NetUserDel(NULL, ROW_USER);
    Net = AddRowUser();
    if (Net == ERROR_ACCESS_DENIED)
    {
        skip("NetUserAdd needs an elevated administrator\n");
        return;
    }
    ok(Net == NERR_Success, "NetUserAdd returned %lu\n", Net);
    if (Net != NERR_Success)
        return;

    /* this user takes handles up to its own bound, then the next open is refused */
    for (i = 0; i < HANDLES_ASKED; i++)
    {
        Err = WlsRawOpen(&Handles[i]);
        if (Err != ERROR_SUCCESS)
            break;
        Opened++;
    }
    ok(Opened == USER_BOUND, "%u handles were given to one user, expected %u\n", Opened, USER_BOUND);
    ok(Err == ERROR_REMOTE_SESSION_LIMIT_EXCEEDED, "the open after %u handles returned %lu\n", Opened, Err);

    /* another account still gets a handle */
    Code = RunChild(argv[0], argv[1], "other");
    if ((Code & 0xf0000000) == EXIT_LOGON || (Code & 0xf0000000) == EXIT_IMPERS)
        skip("the second account cannot be used (0x%lx)\n", Code);
    else
        ok(Code == ERROR_SUCCESS, "the second account's open returned %lu\n", Code);

    for (i = 0; i < Opened; i++)
    {
        Err = WlsRawClose(&Handles[i]);
        ok(Err == ERROR_SUCCESS, "_RpcCloseHandle(%u) returned %lu\n", i, Err);
    }

    /* the handles of a process that ends are given back */
    Code = RunChild(argv[0], argv[1], "fill");
    ok(Code == USER_BOUND, "the client process held %lu handles, expected %u\n", Code, USER_BOUND);
    Err = ERROR_SUCCESS;
    for (Try = 0; Try < 300; Try++)
    {
        Err = WlsRawOpen(&Handle);
        if (Err == ERROR_SUCCESS)
            break;
        Sleep(100);
    }
    ok(Err == ERROR_SUCCESS, "_RpcOpenHandle after the process of the user ended returned %lu\n", Err);
    if (Err == ERROR_SUCCESS)
        WlsRawClose(&Handle);

    /* the account is removed again */
    Net = NetUserDel(NULL, ROW_USER);
    ok(Net == NERR_Success, "NetUserDel returned %lu\n", Net);
}
