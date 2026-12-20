/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A process whose win32k setup fails ends, with a failure status
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The win32k setup of a child (the first call of its first thread into win32k) is made to fail, before the
 * process info is made and after it exists. The child must not stay alive: it ends by itself with a failure
 * status, and the next child works. Debug builds of win32k only, see GDI_DBG_ESCAPE_FAIL_PROCESS_SETUP in
 * win32ss/user/ntuser/win32.h.
 *
 * The children run with SEM_FAILCRITICALERRORS (the error mode of the test is inherited): a process that
 * fails to initialize and does not have it raises a hard error, which the system shows as the message box
 * "The application failed to initialize properly (0xc0000142)" and waits for it to be closed.
 */

#include "precomp.h"
#include <dbgescape.h>

#define ESCAPE_FAIL_PROCESS_SETUP 0x7FFE5053

typedef struct _PROCESS_SETUP_FAILURE
{
    LONG Allowed;
    ULONG Stage;
} PROCESS_SETUP_FAILURE;

/* The exit code RunChild returns for a child that did not end by itself */
#define DID_NOT_END 0x7ffffff0UL
#define CHILD_WAIT_MS 20000
#define ROUNDS 3

static INT
ArmSetupFailure(LONG Allowed, ULONG Stage)
{
    PROCESS_SETUP_FAILURE Input = { Allowed, Stage };

    return ExtEscape(NULL, ESCAPE_FAIL_PROCESS_SETUP, sizeof(Input), (LPCSTR)&Input, 0, NULL);
}

/* Disarms; TRUE if the armed failure was injected */
static BOOL
Disarm(void)
{
    return ArmSetupFailure(-1, 0) == 2;
}

/* Starts a child of this program with the setup failure armed (or not), returns its exit code, or
   DID_NOT_END if it did not end by itself (it is terminated then) */
static DWORD
RunChild(PCSTR Self, BOOL Armed, ULONG Stage, BOOL InheritDesktop, PBOOL pFired)
{
    CHAR CommandLine[MAX_PATH + 64];
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    SECURITY_ATTRIBUTES Attr = { sizeof(Attr), NULL, TRUE };
    HDESK Desktop = NULL;
    DWORD Code = DID_NOT_END, Result;

    wsprintfA(CommandLine, "\"%s\" ProcessSetupFailure child", Self);
    if (InheritDesktop)
    {
        WCHAR Name[64];

        wsprintfW(Name, L"SetupFail%lu", GetTickCount());
        Desktop = CreateDesktopW(Name, NULL, NULL, 0, 0x01FF /* DESKTOP_ALL_ACCESS */, &Attr);
        ok(Desktop != NULL, "CreateDesktop failed, error %lu\n", GetLastError());
    }
    if (Armed)
        ArmSetupFailure(0, Stage);
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, InheritDesktop, 0, NULL, NULL, &Startup, &Info))
    {
        ok(0, "CreateProcess failed, error %lu\n", GetLastError());
        if (Armed)
            *pFired = Disarm();
        if (Desktop)
            CloseDesktop(Desktop);
        return 0xdeadbeef;
    }

    Result = WaitForSingleObject(Info.hProcess, CHILD_WAIT_MS);
    if (Result == WAIT_OBJECT_0)
    {
        GetExitCodeProcess(Info.hProcess, &Code);
    }
    else
    {
        TerminateProcess(Info.hProcess, 0xbad);
        WaitForSingleObject(Info.hProcess, 30000);
    }
    if (Armed)
        *pFired = Disarm();

    CloseHandle(Info.hThread);
    CloseHandle(Info.hProcess);
    if (Desktop)
        CloseDesktop(Desktop);
    return Code;
}

START_TEST(ProcessSetupFailure)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    CHAR Self[MAX_PATH];
    ULONG Stage, Inherit, i;
    DWORD Code;
    BOOL Fired;
    INT Ret;

    if (!EnableDebugEscapePrivilege())
    {
        skip("SeDebugPrivilege is not held\n");
        return;
    }

    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        /* Whatever this does, it was a GUI process from the loader on */
        GetSystemMetrics(SM_CXSCREEN);
        ExitProcess(0);
    }

    Ret = ArmSetupFailure(-1, 0);
    if (Ret != 1 && Ret != 2)
    {
        skip("The process setup failure injection is not there (not a Debug build of win32k)\n");
        return;
    }

    GetModuleFileNameA(NULL, Self, sizeof(Self));

    /* The children inherit it: no message box for the failed initialization */
    SetErrorMode(SetErrorMode(0) | SEM_FAILCRITICALERRORS);

    /* Without the injection the child ends with 0 */
    Fired = FALSE;
    Code = RunChild(Self, FALSE, 0, FALSE, &Fired);
    ok(Code == 0, "child without injection: exit code 0x%lx\n", Code);

    for (Inherit = 0; Inherit < 2; Inherit++)
    {
        for (Stage = 0; Stage < 2; Stage++)
        {
            for (i = 0; i < ROUNDS; i++)
            {
                Fired = FALSE;
                Code = RunChild(Self, TRUE, Stage, Inherit, &Fired);
                ok(Fired, "stage %lu, desktop %lu, round %lu: the failure was not injected\n", Stage, Inherit, i);
                ok(Code != DID_NOT_END, "stage %lu, desktop %lu, round %lu: the child did not end by itself\n",
                   Stage, Inherit, i);
                if (Code != DID_NOT_END)
                    ok(Code != 0, "stage %lu, desktop %lu, round %lu: exit code 0x%lx\n", Stage, Inherit, i, Code);
            }

            /* The next child, not armed, works */
            Code = RunChild(Self, FALSE, 0, Inherit, &Fired);
            ok(Code == 0, "stage %lu, desktop %lu: child after the failure: exit code 0x%lx\n", Stage, Inherit, Code);
        }
    }

    /* This process is still fine */
    ok(GetSystemMetrics(SM_CXSCREEN) > 0, "no screen metrics\n");
}
