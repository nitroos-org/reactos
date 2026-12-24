/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The token of a LOGON32_LOGON_NEW_CREDENTIALS logon is one of the session of the calling process, also when
 *              the calling thread impersonates a token of another session.
 *              Measured on Windows 10 (10.0.19045), both ways round: LocalSystem in session 0 with the token of the
 *              user of the console, and LocalSystem in the session of the console with a copy of its own token that is
 *              set to session 0. The test does the same with a service and a process the service starts
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

typedef BOOL (WINAPI *WTS_QUERY_USER_TOKEN)(ULONG, PHANDLE);

/* the service and its child write their results to a file, the test process reports them */
static FILE *g_Out;
static SERVICE_STATUS_HANDLE g_Status;
static CHAR g_Name[64], g_File[MAX_PATH];
static DWORD g_Session;     /* the session of the test process */

static VOID Check(BOOL Ok, PCSTR Format, ...)
{
    CHAR Text[512];
    va_list Args;

    va_start(Args, Format);
    StringCbVPrintfA(Text, sizeof(Text), Format, Args);
    va_end(Args);
    fprintf(g_Out, "CHECK %d %s\n", Ok ? 1 : 0, Text);
}

static DWORD TokenSession(HANDLE Token)
{
    DWORD Session = MAXDWORD, Length;

    return GetTokenInformation(Token, TokenSessionId, &Session, sizeof(Session), &Length) ? Session : MAXDWORD;
}

static VOID TestSession(PCSTR Caller, HANDLE Impersonate, DWORD ThreadSession)
{
    HANDLE Token = NULL;
    DWORD Session = MAXDWORD, Error;
    BOOL Ret;

    Check(ProcessIdToSessionId(GetCurrentProcessId(), &Session), "%s: ProcessIdToSessionId (%lu)", Caller, GetLastError());
    if (Impersonate)
    {
        Check(TokenSession(Impersonate) == ThreadSession && ThreadSession != Session,
              "%s: a token of session %lu in a process of session %lu", Caller, TokenSession(Impersonate), Session);
        Ret = ImpersonateLoggedOnUser(Impersonate);
        Check(Ret, "%s: ImpersonateLoggedOnUser (%lu)", Caller, GetLastError());
        if (!Ret)
            return;
    }
    /* a name and a password that exist nowhere: this logon does not check them */
    Ret = LogonUserW((LPWSTR)L"lusession-no-such-user", (LPWSTR)L".", (LPWSTR)L"No-Such-Password-1!",
                     LOGON32_LOGON_NEW_CREDENTIALS, LOGON32_PROVIDER_WINNT50, &Token);
    Error = GetLastError();
    if (Impersonate)
        RevertToSelf();
    Check(Ret, "%s: NEW_CREDENTIALS (%lu)", Caller, Error);
    if (!Ret)
        return;
    Check(TokenSession(Token) == Session, "%s: the token is of session %lu, the process of %lu", Caller,
          TokenSession(Token), Session);
    CloseHandle(Token);
}

/* A copy of the token of this process, set to a session (needs SeTcbPrivilege, which LocalSystem has enabled) */
static HANDLE OwnTokenOfSession(TOKEN_TYPE Type, DWORD Session)
{
    HANDLE Mine, Copy = NULL;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Mine))
        return NULL;
    if (DuplicateTokenEx(Mine, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, Type, &Copy) &&
        !SetTokenInformation(Copy, TokenSessionId, &Session, sizeof(Session)))
    {
        CloseHandle(Copy);
        Copy = NULL;
    }
    CloseHandle(Mine);
    return Copy;
}

/* LocalSystem in the session of the test process */
static VOID ChildRows(VOID)
{
    HANDLE Token = OwnTokenOfSession(TokenImpersonation, 0);

    TestSession("LocalSystem in the session of the test", NULL, 0);
    Check(Token != NULL, "child: a copy of the own token (%lu)", GetLastError());
    if (Token)
    {
        TestSession("LocalSystem in the session of the test, a thread token of session 0", Token, 0);
        CloseHandle(Token);
    }
    fprintf(g_Out, "CHILD\n");
}

/* LocalSystem in session 0 */
static VOID ServiceRows(VOID)
{
    HMODULE Wtsapi32 = LoadLibraryW(L"wtsapi32.dll");
    WTS_QUERY_USER_TOKEN pWTSQueryUserToken = Wtsapi32 ? (WTS_QUERY_USER_TOKEN)GetProcAddress(Wtsapi32, "WTSQueryUserToken") : NULL;
    CHAR Exe[MAX_PATH], Command[3 * MAX_PATH];
    PROCESS_INFORMATION Child;
    STARTUPINFOA Si;
    HANDLE Token = NULL;
    BOOL Ret;

    TestSession("a service", NULL, 0);
    Ret = pWTSQueryUserToken && pWTSQueryUserToken(g_Session, &Token);
    Check(Ret, "service: the token of the user of session %lu (%lu)", g_Session, GetLastError());
    if (Ret)
    {
        TestSession("a service, a thread token of the session of the test", Token, g_Session);
        CloseHandle(Token);
    }

    Token = OwnTokenOfSession(TokenPrimary, g_Session);
    Check(Token != NULL, "service: a copy of the own token (%lu)", GetLastError());
    if (!Token)
        return;
    fflush(g_Out);
    ZeroMemory(&Si, sizeof(Si));
    Si.cb = sizeof(Si);
    GetModuleFileNameA(NULL, Exe, sizeof(Exe));
    StringCbPrintfA(Command, sizeof(Command), "\"%s\" LogonUserSession child \"%s\"", Exe, g_File);
    Ret = CreateProcessAsUserA(Token, NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Si, &Child);
    Check(Ret, "service: CreateProcessAsUser (%lu)", GetLastError());
    CloseHandle(Token);
    if (Ret)
    {
        /* it appends to the same file: this process writes nothing until it has ended */
        fclose(g_Out);
        if (WaitForSingleObject(Child.hProcess, 30000) != WAIT_OBJECT_0)
        {
            TerminateProcess(Child.hProcess, 1);
            WaitForSingleObject(Child.hProcess, 5000);
        }
        CloseHandle(Child.hThread);
        CloseHandle(Child.hProcess);
        g_Out = fopen(g_File, "a");
    }
}

static DWORD WINAPI Handler(DWORD Control, DWORD Type, PVOID Data, PVOID Context)
{
    return NO_ERROR;
}

static VOID WINAPI SvcMain(DWORD argc, LPSTR *argv)
{
    SERVICE_STATUS Status = { SERVICE_WIN32_OWN_PROCESS, SERVICE_RUNNING, 0, 0, 0, 0, 0 };

    g_Status = RegisterServiceCtrlHandlerExA(argv[0], Handler, NULL);
    if (!g_Status)
        return;
    SetServiceStatus(g_Status, &Status);
    g_Out = fopen(g_File, "w");
    if (g_Out)
        ServiceRows();
    if (g_Out)
    {
        fprintf(g_Out, "END\n");
        fclose(g_Out);
    }
    Status.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(g_Status, &Status);
}

static VOID RunService(VOID)
{
    CHAR Exe[MAX_PATH], Command[3 * MAX_PATH], Dir[MAX_PATH], File[MAX_PATH], Name[64], Line[600];
    SC_HANDLE hScm, hService;
    SERVICE_STATUS Status;
    DWORD Waited;
    BOOL Ended = FALSE, Child = FALSE;
    FILE *f;

    hScm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!hScm)
    {
        skip("OpenSCManager failed with %lu\n", GetLastError());
        return;
    }
    GetEnvironmentVariableA("SystemRoot", Dir, sizeof(Dir));
    StringCbPrintfA(Name, sizeof(Name), "RosLogonSession_%lu", GetCurrentProcessId());
    StringCbPrintfA(File, sizeof(File), "%s\\Temp\\%s.txt", Dir, Name);
    DeleteFileA(File);
    GetModuleFileNameA(NULL, Exe, sizeof(Exe));
    StringCbPrintfA(Command, sizeof(Command), "\"%s\" LogonUserSession service %s \"%s\" %lu", Exe, Name, File, g_Session);
    hService = CreateServiceA(hScm, Name, Name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                              SERVICE_ERROR_IGNORE, Command, NULL, NULL, NULL, NULL, NULL);
    ok(hService != NULL, "CreateService failed with %lu\n", GetLastError());
    if (hService)
    {
        ok(StartServiceA(hService, 0, NULL), "StartService failed with %lu\n", GetLastError());
        for (Waited = 0; Waited < 60000; Waited += 100)
        {
            if (!QueryServiceStatus(hService, &Status) || Status.dwCurrentState == SERVICE_STOPPED)
                break;
            Sleep(100);
        }
        f = fopen(File, "r");
        ok(f != NULL, "the service wrote no results\n");
        while (f && fgets(Line, sizeof(Line), f))
        {
            Line[strcspn(Line, "\r\n")] = 0;
            if (!strncmp(Line, "CHECK ", 6))
                ok(Line[6] == '1', "%s\n", Line + 8);
            else if (!strcmp(Line, "CHILD"))
                Child = TRUE;
            else if (!strcmp(Line, "END"))
                Ended = TRUE;
        }
        if (f)
            fclose(f);
        ok(Child, "no results of the process in session %lu\n", g_Session);
        ok(Ended, "the service did not come to its end\n");
        DeleteService(hService);
        CloseServiceHandle(hService);
    }
    DeleteFileA(File);
    CloseServiceHandle(hScm);
}

START_TEST(LogonUserSession)
{
    int argc;
    char **argv;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 6 && !strcmp(argv[2], "service"))
    {
        SERVICE_TABLE_ENTRYA Table[2] = { { g_Name, SvcMain }, { NULL, NULL } };

        StringCbCopyA(g_Name, sizeof(g_Name), argv[3]);
        StringCbCopyA(g_File, sizeof(g_File), argv[4]);
        g_Session = strtoul(argv[5], NULL, 10);
        StartServiceCtrlDispatcherA(Table);
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        g_Out = fopen(argv[3], "a");
        if (g_Out)
        {
            ChildRows();
            fclose(g_Out);
        }
        return;
    }

    ok(ProcessIdToSessionId(GetCurrentProcessId(), &g_Session), "ProcessIdToSessionId: %lu\n", GetLastError());
    if (g_Session == 0)
    {
        skip("the test runs in session 0: there is no second session to compare with\n");
        return;
    }
    RunService();
}
