/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The WLAN service keeps a limited number of client handles (the next one answers
 *              ERROR_REMOTE_SESSION_LIMIT_EXCEEDED), and the handles of a client that ends without closing them
 *              are released with its connection.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <stdio.h>
#include <string.h>

#include "WlanSvcRaw.h"

#define HANDLES_ASKED 1100
#define CHILD_HANDLES 1024

static PVOID Handles[HANDLES_ASKED];

static void CloseAll(unsigned int Count)
{
    unsigned int i;

    for (i = 0; i < Count; i++)
    {
        DWORD Err = WlsRawClose(&Handles[i]);
        ok(Err == ERROR_SUCCESS, "_RpcCloseHandle(%u) returned %lu\n", i, Err);
    }
}

/* the handles of a client that is gone: opened here and never closed */
static void ChildMain(void)
{
    unsigned int i;
    PVOID Handle;

    for (i = 0; i < CHILD_HANDLES; i++)
    {
        if (WlsRawOpen(&Handle) != ERROR_SUCCESS)
            break;
    }
}

START_TEST(WlanSvcHandleLimit)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    unsigned int i, Opened = 0;
    DWORD Err = ERROR_SUCCESS;
    PVOID Handle;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char Cmd[MAX_PATH + 64];
    int Try;
    DWORD Wait;

    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        ChildMain();
        return;
    }

    Err = WlsRawOpen(&Handle);
    if (Err != ERROR_SUCCESS)
    {
        skip("the WLAN service does not answer (0x%lx)\n", Err);
        return;
    }
    WlsRawClose(&Handle);

    /* more handles than the service keeps: the first ones are given, then the limit is the answer */
    for (i = 0; i < HANDLES_ASKED; i++)
    {
        Err = WlsRawOpen(&Handles[i]);
        if (Err != ERROR_SUCCESS)
            break;
        Opened++;
    }
    ok(Opened >= 100, "only %u handles were given\n", Opened);
    ok(Opened < HANDLES_ASKED && Err == ERROR_REMOTE_SESSION_LIMIT_EXCEEDED,
       "%u handles were given, the next answer is %lu\n", Opened, Err);
    CloseAll(Opened);

    /* after the close the service gives handles again */
    Err = WlsRawOpen(&Handle);
    ok(Err == ERROR_SUCCESS, "_RpcOpenHandle after the close returned %lu\n", Err);
    if (Err == ERROR_SUCCESS)
        WlsRawClose(&Handle);

    /* a client that ends without closing its handles gives them back */
    if (argc < 2)
    {
        skip("the program name is not known\n");
        return;
    }
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    snprintf(Cmd, sizeof(Cmd), "\"%s\" %s child", argv[0], argv[1]);
    if (!CreateProcessA(NULL, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("cannot start the client process (%lu)\n", GetLastError());
        return;
    }
    Wait = WaitForSingleObject(pi.hProcess, 60000);
    ok(Wait == WAIT_OBJECT_0, "the client process did not end: wait returned %lu (error %lu)\n", Wait,
       Wait == WAIT_FAILED ? GetLastError() : 0);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    /* the service releases the handles when it sees the connection end: allow a loaded one 30 s */
    for (Try = 0; Try < 300; Try++)
    {
        Err = WlsRawOpen(&Handle);
        if (Err == ERROR_SUCCESS)
            break;
        Sleep(100);
    }
    ok(Err == ERROR_SUCCESS, "_RpcOpenHandle after a client ended without closing its handles returned %lu\n", Err);
    if (Err == ERROR_SUCCESS)
        WlsRawClose(&Handle);
}
