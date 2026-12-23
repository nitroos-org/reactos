/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The keyboard indicator hook DLL stays loadable in a process that cannot open its shared state
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * indicdll.dll is loaded into the processes that a global hook of the keyboard indicator reaches, among them the
 * Low and Untrusted processes of a browser. Such a process cannot open the section and the mutex that the indicator
 * made (Medium level), but the load must go on: a failed load is tried again with every hook call. The test makes
 * the shared state at its own level, then loads the DLL in a Low copy of its token (an Untrusted process does not get
 * a connection to the desktop here, so it cannot run this test's child). Not measured on Windows (the DLL is ours).
 */

#include "precomp.h"

#include <strsafe.h>

static HANDLE
LoweredToken(DWORD Rid)
{
    SID_IDENTIFIER_AUTHORITY MandatoryAuthority = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    TOKEN_MANDATORY_LABEL Label = {{0}};
    HANDLE Token, Lowered = NULL;
    PSID Sid;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_ASSIGN_PRIMARY,
                          &Token))
        return NULL;
    if (DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Lowered))
    {
        AllocateAndInitializeSid(&MandatoryAuthority, 1, Rid, 0, 0, 0, 0, 0, 0, 0, &Sid);
        Label.Label.Attributes = SE_GROUP_INTEGRITY;
        Label.Label.Sid = Sid;
        if (!SetTokenInformation(Lowered, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(Sid)))
        {
            CloseHandle(Lowered);
            Lowered = NULL;
        }
        FreeSid(Sid);
    }
    CloseHandle(Token);
    return Lowered;
}

/* The child: exit code 0 when the DLL loaded and its exports answer, 1 when it did not load, 2 when a call failed */
static int
RunChild(VOID)
{
    typedef BOOL (APIENTRY *PFN_KbSwitchSetHooks)(BOOL);
    PFN_KbSwitchSetHooks pSetHooks;
    HMODULE Module = LoadLibraryW(L"indicdll.dll");

    if (!Module)
        return 1;
    pSetHooks = (PVOID)GetProcAddress(Module, MAKEINTRESOURCEA(1));
    if (!pSetHooks || !pSetHooks(FALSE))
        return 2;
    FreeLibrary(Module);
    return 0;
}

static BOOL
StartChild(DWORD Rid, PDWORD ExitCode)
{
    WCHAR FileName[MAX_PATH], CommandLine[2 * MAX_PATH + 100];
    STARTUPINFOW Si = {sizeof(Si)};
    PROCESS_INFORMATION Pi;
    HANDLE Token = LoweredToken(Rid);
    BOOL Ret = FALSE;

    if (!Token)
        return FALSE;
    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" IndicatorHookLoad child", FileName);
    if (CreateProcessAsUserW(Token, NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        ok(WaitForSingleObject(Pi.hProcess, 30000) == WAIT_OBJECT_0, "the child did not finish\n");
        *ExitCode = 0xdeadbeef;
        GetExitCodeProcess(Pi.hProcess, ExitCode);
        CloseHandle(Pi.hThread);
        CloseHandle(Pi.hProcess);
        Ret = TRUE;
    }
    else
    {
        skip("CreateProcessAsUserW failed: %lu\n", GetLastError());
    }
    CloseHandle(Token);
    return Ret;
}

START_TEST(IndicatorHookLoad)
{
    HMODULE Module;
    DWORD ExitCode;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
        ExitProcess(RunChild());

    /* Loaded here, the DLL makes its shared section and mutex at this process's level */
    Module = LoadLibraryW(L"indicdll.dll");
    if (!Module)
    {
        skip("indicdll.dll is not available (%lu)\n", GetLastError());
        return;
    }

    if (StartChild(SECURITY_MANDATORY_LOW_RID, &ExitCode))
        ok(ExitCode == 0, "Low: the child returned %lu (1: the DLL did not load, 2: a call failed)\n", ExitCode);

    FreeLibrary(Module);
}
