/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A service of a user account starts with the password given to CreateServiceW, and again after
 *              ChangeServiceConfigW gives it the password; changed to LocalSystem with an empty password it
 *              starts too. The service control manager keeps the password as an LSA secret and reads it back
 *              for the logon.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Run as an elevated administrator. The user, its right and the service are made up and removed by the test;
 * the password is fixed test text. Not run on the Windows 10 oracle: it adds a user and a service there.
 */

#include "precomp.h"
#include <lm.h>
#include <ntsecapi.h>

static WCHAR AccountPassword[] = L"Svc-Acct-Pwd-2026!";
static SERVICE_STATUS_HANDLE StatusHandle;
static HANDLE StopEvent;

/*** The service ***/

static VOID ReportStatus(DWORD State)
{
    SERVICE_STATUS Status = {0};

    Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    Status.dwCurrentState = State;
    Status.dwControlsAccepted = (State == SERVICE_RUNNING) ? SERVICE_ACCEPT_STOP : 0;
    SetServiceStatus(StatusHandle, &Status);
}

static DWORD WINAPI Handler(DWORD Control, DWORD EventType, PVOID EventData, PVOID Context)
{
    if (Control == SERVICE_CONTROL_STOP)
    {
        ReportStatus(SERVICE_STOP_PENDING);
        SetEvent(StopEvent);
    }
    return NO_ERROR;
}

static VOID WINAPI ServiceMain(DWORD Argc, PWSTR *Argv)
{
    StatusHandle = RegisterServiceCtrlHandlerExW(Argv[0], Handler, NULL);
    if (StatusHandle == NULL)
        return;
    StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    ReportStatus(SERVICE_RUNNING);
    if (StopEvent != NULL)
        WaitForSingleObject(StopEvent, 60000);
    ReportStatus(SERVICE_STOPPED);
}

static VOID RunService(PCSTR NameA)
{
    WCHAR Name[64];
    SERVICE_TABLE_ENTRYW Table[2] = {{Name, ServiceMain}, {NULL, NULL}};

    MultiByteToWideChar(CP_ACP, 0, NameA, -1, Name, ARRAYSIZE(Name));
    StartServiceCtrlDispatcherW(Table);
}

/*** The tester ***/

static BOOL WaitState(SC_HANDLE Service, DWORD State)
{
    SERVICE_STATUS Status;
    DWORD Try;

    for (Try = 0; Try < 300; Try++)
    {
        if (!QueryServiceStatus(Service, &Status))
            return FALSE;
        if (Status.dwCurrentState == State)
            return TRUE;
        Sleep(100);
    }
    return FALSE;
}

static VOID StartAndStop(PCSTR Case, SC_HANDLE Service)
{
    SERVICE_STATUS Status;
    BOOL Ok;

    SetLastError(0xdeadbeef);
    Ok = StartServiceW(Service, 0, NULL);
    ok(Ok, "%s: StartServiceW failed: %lu\n", Case, GetLastError());
    if (!Ok)
        return;
    ok(WaitState(Service, SERVICE_RUNNING), "%s: the service did not run\n", Case);
    ok(ControlService(Service, SERVICE_CONTROL_STOP, &Status), "%s: ControlService failed: %lu\n", Case, GetLastError());
    ok(WaitState(Service, SERVICE_STOPPED), "%s: the service did not stop\n", Case);
}

static BOOL AddUser(PWSTR Name, SIZE_T NameLength)
{
    USER_INFO_1 Info;
    NET_API_STATUS Status = NERR_UserExists;
    DWORD Err, Try;

    for (Try = 0; Try < 5 && Status == NERR_UserExists; Try++)
    {
        StringCchPrintfW(Name, NameLength, L"svcpwd%lx", (GetTickCount() + Try * 7919) & 0xffffff);
        ZeroMemory(&Info, sizeof(Info));
        Info.usri1_name = Name;
        Info.usri1_password = AccountPassword;
        Info.usri1_priv = USER_PRIV_USER;
        Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
        Status = NetUserAdd(NULL, 1, (PBYTE)&Info, &Err);
    }
    if (Status == ERROR_ACCESS_DENIED)
    {
        skip("NetUserAdd needs an elevated administrator\n");
        return FALSE;
    }
    ok(Status == NERR_Success, "NetUserAdd(%ls) failed: %lu\n", Name, Status);
    return Status == NERR_Success;
}

START_TEST(ServiceAccountPassword)
{
    static WCHAR RightName[] = L"SeServiceLogonRight";
    LSA_OBJECT_ATTRIBUTES Attributes = {0};
    LSA_HANDLE Policy = NULL;
    LSA_UNICODE_STRING Right;
    BYTE Sid[SECURITY_MAX_SID_SIZE];
    WCHAR User[32], Account[40], Domain[256], Name[32], Command[MAX_PATH + 100], Path[MAX_PATH];
    DWORD SidLength = sizeof(Sid), DomainLength = ARRAYSIZE(Domain);
    SID_NAME_USE Use;
    SC_HANDLE Scm = NULL, Service = NULL;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3)
    {
        RunService(argv[2]);
        return;
    }

    if (!AddUser(User, ARRAYSIZE(User)))
        return;

    Right.Buffer = RightName;
    Right.Length = (USHORT)(wcslen(RightName) * sizeof(WCHAR));
    Right.MaximumLength = Right.Length + sizeof(WCHAR);
    if (!LookupAccountNameW(NULL, User, Sid, &SidLength, Domain, &DomainLength, &Use) ||
        !NT_SUCCESS(LsaOpenPolicy(NULL, &Attributes, POLICY_ALL_ACCESS, &Policy)))
    {
        ok(0, "LookupAccountNameW or LsaOpenPolicy failed: %lu\n", GetLastError());
        NetUserDel(NULL, User);
        return;
    }
    ok(NT_SUCCESS(LsaAddAccountRights(Policy, Sid, &Right, 1)), "LsaAddAccountRights failed\n");

    Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    ok(Scm != NULL, "OpenSCManagerW failed: %lu\n", GetLastError());
    if (Scm == NULL)
        goto cleanup;

    StringCchPrintfW(Name, ARRAYSIZE(Name), L"svcpwdtest%lu", GetCurrentProcessId());
    StringCchPrintfW(Account, ARRAYSIZE(Account), L".\\%ls", User);
    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    StringCchPrintfW(Command, ARRAYSIZE(Command), L"\"%ls\" ServiceAccountPassword %ls", Path, Name);

    /* Created with the account and its password */
    Service = CreateServiceW(Scm, Name, Name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                             SERVICE_ERROR_IGNORE, Command, NULL, NULL, NULL, Account, AccountPassword);
    ok(Service != NULL, "CreateServiceW (account and password) failed: %lu\n", GetLastError());
    if (Service == NULL)
        goto cleanup;
    StartAndStop("created with the password", Service);

    /* The password given again by ChangeServiceConfigW */
    ok(ChangeServiceConfigW(Service, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL,
                            Account, AccountPassword, NULL),
       "ChangeServiceConfigW (account and password) failed: %lu\n", GetLastError());
    StartAndStop("password changed", Service);

    /* LocalSystem with an empty password */
    ok(ChangeServiceConfigW(Service, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL,
                            L"LocalSystem", L"", NULL),
       "ChangeServiceConfigW (LocalSystem) failed: %lu\n", GetLastError());
    StartAndStop("LocalSystem", Service);

    /* Back to the account through a change that gives no password: the stored one is used */
    ok(ChangeServiceConfigW(Service, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL,
                            Account, AccountPassword, NULL),
       "ChangeServiceConfigW (back to the account) failed: %lu\n", GetLastError());
    ok(ChangeServiceConfigW(Service, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL,
                            NULL, NULL, NULL),
       "ChangeServiceConfigW (no password) failed: %lu\n", GetLastError());
    StartAndStop("no password given", Service);

    ok(DeleteService(Service), "DeleteService failed: %lu\n", GetLastError());

cleanup:
    if (Service != NULL)
        CloseServiceHandle(Service);
    if (Scm != NULL)
        CloseServiceHandle(Scm);
    LsaRemoveAccountRights(Policy, Sid, TRUE, NULL, 0);
    LsaClose(Policy);
    NetUserDel(NULL, User);
}
