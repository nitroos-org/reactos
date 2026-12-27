/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CreateProcessWithLogonW: the access of the new logon to the window station and the desktop it starts on
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * In the session of the test: a program is started without a named desktop (NULL, an empty string) and with the
 * caller's own desktop named. Measured on Windows 10 (19045), administrator and standard user, two runs each: not
 * named, the token of the program has the logon SID of the caller and the program opens a window; named, it has a new
 * one (and does not get as far as its first line: here it is ended without having run). The DACLs of the window
 * station and the desktop stay the same byte for byte before, while and after the program exists.
 *
 * For another named desktop, a service of the test (LocalSystem, session 0) makes a window station and a desktop
 * whose DACLs it knows, and starts this program as a second test account, the caller of CreateProcessWithLogonW, which
 * may change both. The DACLs do not change either (measured on Windows in a user session; a caller in session 0 was
 * not measured, what is expected of it is only traced there).
 *
 * The test makes its accounts with random passwords and deletes them again.
 */

#include "precomp.h"
#include <wingdi.h>
#include <winuser.h>
#include <lm.h>
#include <ntsecapi.h>
#include <sddl.h>
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/setypes.h>

#include <testprofile.h>

#include "svchlp.h"

#define TEST_NAME       L"SecondaryLogonDesktop"
#define PASSWORD_LENGTH 28
#define STATION_USE     (WINSTA_ENUMDESKTOPS | WINSTA_READATTRIBUTES | WINSTA_ACCESSCLIPBOARD | \
                         WINSTA_CREATEDESKTOP | WINSTA_WRITEATTRIBUTES | WINSTA_ACCESSGLOBALATOMS | \
                         WINSTA_ENUMERATE | READ_CONTROL)
#define DESKTOP_USE     (DESKTOP_READOBJECTS | DESKTOP_CREATEWINDOW | DESKTOP_CREATEMENU | DESKTOP_ENUMERATE | \
                         DESKTOP_WRITEOBJECTS | READ_CONTROL)
#define ALL_RIGHTS      0x000F0000
#define DESKTOP_ALL     (DESKTOP_USE | DESKTOP_HOOKCONTROL | DESKTOP_JOURNALRECORD | DESKTOP_JOURNALPLAYBACK | \
                         DESKTOP_SWITCHDESKTOP | ALL_RIGHTS)

/* The exit code of a program that was ended before it ran */
#define EXIT_NOT_RUN    0x4E52

/* Not measured on Windows */
#define ros_ok(Condition, ...) \
    do { if (is_reactos()) ok(Condition, __VA_ARGS__); \
         else if (!(Condition)) trace("not measured: " __VA_ARGS__); } while (0)
#define ros_service_ok(Condition, ...) \
    do { if (is_reactos()) service_ok(Condition, __VA_ARGS__); \
         else if (!(Condition)) service_trace("not measured: " __VA_ARGS__); } while (0)

typedef struct _ACCOUNT
{
    WCHAR Name[24];
    WCHAR Password[PASSWORD_LENGTH + 1];
    BOOL Created;
} ACCOUNT;

typedef struct _DACL_COPY
{
    DWORD Length;
    UCHAR Buffer[2048];
} DACL_COPY;

/*** The accounts ***/

static DWORD
CreateAccount(ACCOUNT *Account, PCWSTR Prefix)
{
    static const WCHAR Characters[] = L"ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789-_+.";
    UCHAR Random[PASSWORD_LENGTH];
    USER_INFO_1 Info;
    NET_API_STATUS Status;
    DWORD i, Parameter;

    ZeroMemory(Account, sizeof(*Account));
    if (!RtlGenRandom(Random, sizeof(Random)))
        return ERROR_GEN_FAILURE;
    for (i = 0; i < PASSWORD_LENGTH; i++)
        Account->Password[i] = Characters[Random[i] % (RTL_NUMBER_OF(Characters) - 1)];
    /* One character of each class, whatever the password policy asks for */
    CopyMemory(Account->Password, L"Qz7-", 4 * sizeof(WCHAR));
    SecureZeroMemory(Random, sizeof(Random));

    StringCchPrintfW(Account->Name, RTL_NUMBER_OF(Account->Name), L"%ls%lx", Prefix,
                     (GetTickCount() ^ GetCurrentProcessId()) & 0xffffff);
    ZeroMemory(&Info, sizeof(Info));
    Info.usri1_name = Account->Name;
    Info.usri1_password = Account->Password;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    Status = NetUserAdd(NULL, 1, (PBYTE)&Info, &Parameter);
    Account->Created = (Status == NERR_Success);
    return Status;
}

/* *ProfileLeft: a program of the account loaded its profile, and it could not be deleted */
static DWORD
DeleteAccount(ACCOUNT *Account, BOOL *ProfileLeft)
{
    DWORD Status = NERR_Success;

    *ProfileLeft = FALSE;
    if (Account->Created)
    {
        *ProfileLeft = !DeleteTestProfile(Account->Name);
        Status = NetUserDel(NULL, Account->Name);
    }
    SecureZeroMemory(Account, sizeof(*Account));
    return Status;
}

/*** The program that is started: opens a window on the desktop it runs on ***/

static DWORD
ChildWindow(VOID)
{
    HWND Window;

    Window = CreateWindowExW(0, L"STATIC", TEST_NAME, WS_POPUP | WS_VISIBLE, 0, 0, 40, 40, NULL, NULL, NULL, NULL);
    if (Window == NULL || !IsWindow(Window))
        return GetLastError() ? GetLastError() : ERROR_GEN_FAILURE;
    DestroyWindow(Window);
    return ERROR_SUCCESS;
}

static BOOL
StartAsEx(const ACCOUNT *Account, PCWSTR Desktop, DWORD LogonFlags, DWORD Flags, PCWSTR Arguments, PWSTR Environment,
          PPROCESS_INFORMATION Process)
{
    WCHAR Program[MAX_PATH], Command[MAX_PATH + 64];
    STARTUPINFOW Startup;

    GetModuleFileNameW(NULL, Program, RTL_NUMBER_OF(Program));
    StringCchPrintfW(Command, RTL_NUMBER_OF(Command), L"\"%ls\" " TEST_NAME L" %ls", Program, Arguments);
    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    Startup.lpDesktop = (PWSTR)Desktop;
    ZeroMemory(Process, sizeof(*Process));
    return CreateProcessWithLogonW(Account->Name, L".", Account->Password, LogonFlags, NULL, Command,
                                   Flags | CREATE_UNICODE_ENVIRONMENT, Environment, NULL, &Startup, Process);
}

static BOOL
StartAs(const ACCOUNT *Account, PCWSTR Desktop, DWORD Flags, PPROCESS_INFORMATION Process)
{
    return StartAsEx(Account, Desktop, 0, Flags, L"child", NULL, Process);
}

/* The exit code of the program, or MAXDWORD if it had to be ended */
static DWORD
FinishProcess(PPROCESS_INFORMATION Process)
{
    DWORD Exit = MAXDWORD;

    if (WaitForSingleObject(Process->hProcess, 20000) != WAIT_OBJECT_0)
        TerminateProcess(Process->hProcess, ERROR_TIMEOUT);
    else
        GetExitCodeProcess(Process->hProcess, &Exit);
    CloseHandle(Process->hThread);
    CloseHandle(Process->hProcess);
    return Exit;
}

static BOOL
ReadDacl(HANDLE Object, DACL_COPY *Copy)
{
    SECURITY_INFORMATION Info = DACL_SECURITY_INFORMATION;

    ZeroMemory(Copy, sizeof(*Copy));
    return GetUserObjectSecurity(Object, &Info, (PSECURITY_DESCRIPTOR)Copy->Buffer, sizeof(Copy->Buffer), &Copy->Length);
}

static BOOL
SameDacl(const DACL_COPY *A, const DACL_COPY *B)
{
    return A->Length == B->Length && !memcmp(A->Buffer, B->Buffer, A->Length);
}

/*** The desktop of the caller, in the session of the test ***/

static BOOL
GetLogonSid(HANDLE Process, PSID Sid)
{
    UCHAR Buffer[4096];
    PTOKEN_GROUPS Groups = (PTOKEN_GROUPS)Buffer;
    HANDLE Token;
    DWORD Length, i;
    BOOL Found = FALSE;

    if (!OpenProcessToken(Process, TOKEN_QUERY, &Token))
        return FALSE;
    if (GetTokenInformation(Token, TokenGroups, Groups, sizeof(Buffer), &Length))
    {
        for (i = 0; i < Groups->GroupCount && !Found; i++)
        {
            if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
                Found = CopySid(SECURITY_MAX_SID_SIZE, Sid, Groups->Groups[i].Sid);
        }
    }
    CloseHandle(Token);
    return Found;
}

static VOID
CheckDacls(PCSTR Text, PCSTR When, const DACL_COPY *Station, const DACL_COPY *Desktop)
{
    DACL_COPY Now;

    ok(ReadDacl(GetProcessWindowStation(), &Now) && SameDacl(Station, &Now),
       "%s: the DACL of the window station changed %s\n", Text, When);
    ok(ReadDacl(GetThreadDesktop(GetCurrentThreadId()), &Now) && SameDacl(Desktop, &Now),
       "%s: the DACL of the desktop changed %s\n", Text, When);
}

/* Named: Desktop names the desktop of the caller */
static VOID
CheckOwnDesktop(PCSTR Text, const ACCOUNT *Target, PCWSTR Desktop, BOOL Named)
{
    UCHAR OwnSid[SECURITY_MAX_SID_SIZE], Sid[SECURITY_MAX_SID_SIZE];
    DACL_COPY StationBefore, DesktopBefore;
    PROCESS_INFORMATION Process;
    DWORD Exit;
    BOOL Ok;

    Ok = GetLogonSid(GetCurrentProcess(), OwnSid);
    ok(Ok, "%s: the caller has no logon SID: %lu\n", Text, GetLastError());
    if (!Ok)
        return;
    Ok = ReadDacl(GetProcessWindowStation(), &StationBefore) &&
         ReadDacl(GetThreadDesktop(GetCurrentThreadId()), &DesktopBefore);
    ok(Ok, "%s: the DACLs cannot be read: %lu\n", Text, GetLastError());

    Ok = StartAs(Target, Desktop, CREATE_SUSPENDED, &Process);
    ok(Ok, "%s: CreateProcessWithLogonW failed: %lu\n", Text, GetLastError());
    if (!Ok)
        return;

    Ok = GetLogonSid(Process.hProcess, Sid);
    ok(Ok, "%s: the logon SID of the program cannot be read: %lu\n", Text, GetLastError());
    if (Ok)
        ok(EqualSid(OwnSid, Sid) == !Named, "%s: the program has %s logon SID\n", Text,
           Named ? "the caller's" : "another");
    CheckDacls(Text, "while the program exists", &StationBefore, &DesktopBefore);

    if (Named)
        TerminateProcess(Process.hProcess, EXIT_NOT_RUN);
    ResumeThread(Process.hThread);
    Exit = FinishProcess(&Process);
    if (!Named)
        ok(Exit == ERROR_SUCCESS, "%s: the program opened no window: %lu (0x%lx)\n", Text, Exit, Exit);
    /* An entry taken out again would come a moment after the end of the program */
    Sleep(500);
    CheckDacls(Text, "after the end of the program", &StationBefore, &DesktopBefore);
}

/*** The caller of CreateProcessWithLogonW for a named desktop: a process of the second account ***/

/*
 * caller <desktop> <account> <ready event> <go event>, the password in the environment. The program is started
 * suspended; when the service has read the DACLs it is ended without having run. The exit code is that of the program.
 */
static DWORD
CallerMain(char **argv)
{
    ACCOUNT Account;
    WCHAR Desktop[128];
    PROCESS_INFORMATION Process;
    HANDLE Ready = (HANDLE)(ULONG_PTR)strtoul(argv[5], NULL, 16);
    HANDLE Go = (HANDLE)(ULONG_PTR)strtoul(argv[6], NULL, 16);
    DWORD Error;
    BOOL Ok;

    ZeroMemory(&Account, sizeof(Account));
    MultiByteToWideChar(CP_ACP, 0, argv[3], -1, Desktop, RTL_NUMBER_OF(Desktop));
    MultiByteToWideChar(CP_ACP, 0, argv[4], -1, Account.Name, RTL_NUMBER_OF(Account.Name));
    GetEnvironmentVariableW(L"SLD_SECRET", Account.Password, RTL_NUMBER_OF(Account.Password));
    SetEnvironmentVariableW(L"SLD_SECRET", NULL);

    Ok = StartAs(&Account, Desktop, CREATE_SUSPENDED, &Process);
    Error = GetLastError();
    SecureZeroMemory(&Account, sizeof(Account));
    if (!Ok)
        return Error ? Error : ERROR_GEN_FAILURE;

    SetEvent(Ready);
    WaitForSingleObject(Go, 20000);
    TerminateProcess(Process.hProcess, EXIT_NOT_RUN);
    ResumeThread(Process.hThread);
    return FinishProcess(&Process);
}

/*** Service part of the test: LocalSystem in session 0 ***/

static SERVICE_STATUS_HANDLE status_handle;

static void
report_service_status(DWORD State)
{
    SERVICE_STATUS Status;

    ZeroMemory(&Status, sizeof(Status));
    Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    Status.dwCurrentState = State;
    SetServiceStatus(status_handle, &Status);
}

static VOID WINAPI
service_handler(DWORD Control)
{
    UNREFERENCED_PARAMETER(Control);
}

/* The number of entries for a logon SID (S-1-5-5-x-y) */
static DWORD
LogonEntries(DACL_COPY *Copy)
{
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    PACL Dacl;
    BOOL Present, Defaulted;
    PACCESS_ALLOWED_ACE Ace;
    PSID Sid;
    DWORD i, Count = 0;

    if (!GetSecurityDescriptorDacl((PSECURITY_DESCRIPTOR)Copy->Buffer, &Present, &Dacl, &Defaulted) || !Present || !Dacl)
        return MAXDWORD;
    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (!GetAce(Dacl, i, (PVOID *)&Ace) || Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE)
            continue;
        Sid = (PSID)&Ace->SidStart;
        if (!memcmp(GetSidIdentifierAuthority(Sid), &NtAuthority, sizeof(NtAuthority)) &&
            *GetSidSubAuthorityCount(Sid) == SECURITY_LOGON_IDS_RID_COUNT &&
            *GetSidSubAuthority(Sid, 0) == SECURITY_LOGON_IDS_RID)
        {
            Count++;
        }
    }
    return Count;
}

/* A descriptor whose DACL gives SYSTEM SystemMask and User UserMask; no DACL check at all if User is NULL */
static BOOL
MakeDescriptor(PSECURITY_DESCRIPTOR Sd, PACL Dacl, DWORD Size, ACCESS_MASK SystemMask, PSID User, ACCESS_MASK UserMask)
{
    UCHAR System[SECURITY_MAX_SID_SIZE];
    DWORD Length = sizeof(System);

    if (!InitializeSecurityDescriptor(Sd, SECURITY_DESCRIPTOR_REVISION))
        return FALSE;
    if (User == NULL)
        return SetSecurityDescriptorDacl(Sd, TRUE, NULL, FALSE);
    return CreateWellKnownSid(WinLocalSystemSid, NULL, System, &Length) &&
           InitializeAcl(Dacl, Size, ACL_REVISION) &&
           AddAccessAllowedAce(Dacl, ACL_REVISION, SystemMask, System) &&
           AddAccessAllowedAce(Dacl, ACL_REVISION, UserMask, User) &&
           SetSecurityDescriptorDacl(Sd, TRUE, Dacl, FALSE);
}

/* The window station Name and its desktop Default. User NULL: open to everyone */
static BOOL
MakeDesktop(PCWSTR Name, PSID User, ACCESS_MASK StationMask, ACCESS_MASK DesktopMask, HWINSTA *Station, HDESK *Desktop)
{
    UCHAR Acl[256];
    SECURITY_DESCRIPTOR Sd;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), &Sd, FALSE };
    HWINSTA Old = GetProcessWindowStation();

    *Desktop = NULL;
    MakeDescriptor(&Sd, (PACL)Acl, sizeof(Acl), WINSTA_ALL_ACCESS | ALL_RIGHTS, User, StationMask);
    *Station = CreateWindowStationW(Name, 0, WINSTA_ALL_ACCESS | READ_CONTROL | WRITE_DAC, &Sa);
    if (*Station == NULL)
        return FALSE;

    if (SetProcessWindowStation(*Station))
    {
        MakeDescriptor(&Sd, (PACL)Acl, sizeof(Acl), DESKTOP_ALL, User, DesktopMask);
        *Desktop = CreateDesktopW(L"Default", NULL, NULL, 0, DESKTOP_ALL, &Sa);
        SetProcessWindowStation(Old);
    }
    return *Desktop != NULL;
}

static VOID
CloseDesktops(HWINSTA Station, HDESK Desktop)
{
    if (Desktop)
        CloseDesktop(Desktop);
    if (Station)
        CloseWindowStation(Station);
}

/* The environment of this process and the password for the caller, a block to free with HeapFree */
static PWSTR
CallerEnvironment(PCWSTR Password)
{
    PWSTR Own = GetEnvironmentStringsW(), End, Block;
    SIZE_T Length;

    if (Own == NULL)
        return NULL;
    for (End = Own; *End; End += wcslen(End) + 1)
        ;
    Length = End - Own;
    Block = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (Length + PASSWORD_LENGTH + 32) * sizeof(WCHAR));
    if (Block)
    {
        CopyMemory(Block, Own, Length * sizeof(WCHAR));
        StringCchPrintfW(Block + Length, PASSWORD_LENGTH + 32, L"SLD_SECRET=%ls", Password);
    }
    FreeEnvironmentStringsW(Own);
    return Block;
}

/*
 * The caller (account Caller, on the desktop RunDesktop, which is open to it) starts a program as Target on a desktop
 * of its own, whose DACLs give the caller StationMask and DesktopMask
 */
static void
CheckNamedDesktop(PCSTR Text, PCWSTR RunDesktop, HANDLE CallerToken, PSID CallerSid, const ACCOUNT *Target,
                  ACCESS_MASK StationMask, ACCESS_MASK DesktopMask)
{
    static DWORD Number;
    SECURITY_ATTRIBUTES Inherit = { sizeof(Inherit), NULL, TRUE };
    WCHAR Name[40], Program[MAX_PATH], Command[MAX_PATH + 200];
    DACL_COPY StationBefore, DesktopBefore, StationNow, DesktopNow;
    PROCESS_INFORMATION Process;
    STARTUPINFOW Startup;
    HANDLE Ready, Go, Wait[2];
    HWINSTA Station;
    HDESK Desktop;
    PWSTR Environment;
    DWORD Exit, i;
    BOOL Ok;

    StringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"SldNamed%lx-%lu", GetCurrentProcessId(), ++Number);
    Ready = CreateEventW(&Inherit, TRUE, FALSE, NULL);
    Go = CreateEventW(&Inherit, TRUE, FALSE, NULL);
    Environment = CallerEnvironment(Target->Password);
    Ok = MakeDesktop(Name, CallerSid, StationMask, DesktopMask, &Station, &Desktop);
    service_ok(Ok, "%s: no window station or desktop: %lu\n", Text, GetLastError());
    service_ok(Ready && Go && Environment, "%s: no events or environment\n", Text);
    if (!Ok || !Ready || !Go || !Environment)
        goto Cleanup;

    Ok = ReadDacl(Station, &StationBefore) && ReadDacl(Desktop, &DesktopBefore);
    service_ok(Ok, "%s: the DACLs cannot be read: %lu\n", Text, GetLastError());

    GetModuleFileNameW(NULL, Program, RTL_NUMBER_OF(Program));
    StringCchPrintfW(Command, RTL_NUMBER_OF(Command), L"\"%ls\" " TEST_NAME L" caller %ls\\Default %ls %lx %lx",
                     Program, Name, Target->Name, (ULONG)(ULONG_PTR)Ready, (ULONG)(ULONG_PTR)Go);
    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    Startup.lpDesktop = (PWSTR)RunDesktop;
    Ok = CreateProcessAsUserW(CallerToken, NULL, Command, NULL, NULL, TRUE, CREATE_UNICODE_ENVIRONMENT, Environment,
                              NULL, &Startup, &Process);
    service_ok(Ok, "%s: CreateProcessAsUser failed: %lu\n", Text, GetLastError());
    if (!Ok)
        goto Cleanup;

    Wait[0] = Ready;
    Wait[1] = Process.hProcess;
    i = WaitForMultipleObjects(2, Wait, FALSE, 30000);
    ros_service_ok(i == WAIT_OBJECT_0, "%s: the caller started no program (wait %lu)\n", Text, i);
    if (i == WAIT_OBJECT_0)
    {
        Ok = ReadDacl(Station, &StationNow) && ReadDacl(Desktop, &DesktopNow);
        service_ok(Ok, "%s: the DACLs cannot be read: %lu\n", Text, GetLastError());
        ros_service_ok(LogonEntries(&StationNow) == 0, "%s: %lu logon entries on the window station\n",
                       Text, LogonEntries(&StationNow));
        ros_service_ok(LogonEntries(&DesktopNow) == 0, "%s: %lu logon entries on the desktop\n",
                       Text, LogonEntries(&DesktopNow));
        ros_service_ok(SameDacl(&StationBefore, &StationNow), "%s: the DACL of the window station changed\n", Text);
        ros_service_ok(SameDacl(&DesktopBefore, &DesktopNow), "%s: the DACL of the desktop changed\n", Text);
    }
    SetEvent(Go);
    Exit = FinishProcess(&Process);
    ros_service_ok(Exit == EXIT_NOT_RUN, "%s: the program was not started or it ran: %lu (0x%lx)\n", Text, Exit, Exit);

    Sleep(500);
    Ok = ReadDacl(Station, &StationNow) && ReadDacl(Desktop, &DesktopNow) &&
         SameDacl(&StationBefore, &StationNow) && SameDacl(&DesktopBefore, &DesktopNow);
    ros_service_ok(Ok, "%s: the DACLs differ after the end of the program\n", Text);

Cleanup:
    if (Environment)
    {
        SecureZeroMemory(Environment, HeapSize(GetProcessHeap(), 0, Environment));
        HeapFree(GetProcessHeap(), 0, Environment);
    }
    CloseDesktops(Station, Desktop);
    if (Ready) CloseHandle(Ready);
    if (Go) CloseHandle(Go);
}

/*
 * LocalSystem calls CreateProcessWithLogonW. Without a named desktop Windows 10 (19045) fails the call, with
 * WinSta0\Default named it starts the program.
 */
static void
CheckSystemCaller(const ACCOUNT *Target)
{
    PROCESS_INFORMATION Process;
    DWORD Error;
    BOOL Ok;
    int i;

    for (i = 0; i < 2; i++)
    {
        /* The program is ended before it runs */
        SetLastError(0xdeadbeef);
        Ok = StartAs(Target, i ? L"WinSta0\\Default" : NULL, CREATE_SUSPENDED, &Process);
        Error = GetLastError();
        if (i)
        {
            service_ok(Ok, "LocalSystem, desktop named: the call failed: %lu\n", Error);
        }
        else
        {
            service_ok(!Ok, "LocalSystem, no desktop named: the call succeeded\n");
            if (!Ok)
                service_ok(Error == ERROR_ACCESS_DENIED, "LocalSystem, no desktop named: error %lu\n", Error);
        }
        if (Ok)
        {
            TerminateProcess(Process.hProcess, 0);
            FinishProcess(&Process);
        }
    }
}

static void
ServiceChecks(void)
{
    ACCOUNT Caller, Target;
    UCHAR CallerSid[SECURITY_MAX_SID_SIZE];
    WCHAR Domain[64], RunName[40], RunDesktop[64];
    DWORD SidLength = sizeof(CallerSid), DomainLength = RTL_NUMBER_OF(Domain), Session = MAXDWORD, Status;
    HWINSTA RunStation = NULL;
    HDESK RunDesk = NULL;
    HANDLE CallerToken = NULL;
    SID_NAME_USE Use;
    BOOL Ok, ProfileLeft;

    ProcessIdToSessionId(GetCurrentProcessId(), &Session);
    service_ok(Session == 0, "the service runs in session %lu\n", Session);

    Status = CreateAccount(&Caller, L"sldc");
    service_ok(Status == NERR_Success, "NetUserAdd failed: %lu\n", Status);
    Status = CreateAccount(&Target, L"sldt");
    service_ok(Status == NERR_Success, "NetUserAdd failed: %lu\n", Status);
    if (!Caller.Created || !Target.Created)
        goto Cleanup;

    CheckSystemCaller(&Target);

    StringCchPrintfW(RunName, RTL_NUMBER_OF(RunName), L"SldRun%lx", GetCurrentProcessId());
    StringCchPrintfW(RunDesktop, RTL_NUMBER_OF(RunDesktop), L"%ls\\Default", RunName);
    Ok = LogonUserW(Caller.Name, L".", Caller.Password, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &CallerToken);
    service_ok(Ok, "LogonUser failed: %lu\n", GetLastError());
    if (Ok)
    {
        Ok = LookupAccountNameW(NULL, Caller.Name, CallerSid, &SidLength, Domain, &DomainLength, &Use);
        service_ok(Ok, "LookupAccountName failed: %lu\n", GetLastError());
    }
    if (Ok)
    {
        Ok = MakeDesktop(RunName, NULL, 0, 0, &RunStation, &RunDesk);
        service_ok(Ok, "no window station or desktop: %lu\n", GetLastError());
    }
    if (Ok)
    {
        /* The caller may change both DACLs */
        CheckNamedDesktop("both", RunDesktop, CallerToken, CallerSid, &Target,
                          STATION_USE | WRITE_DAC, DESKTOP_USE | WRITE_DAC);
    }

Cleanup:
    CloseDesktops(RunStation, RunDesk);
    if (CallerToken)
        CloseHandle(CallerToken);
    Status = DeleteAccount(&Caller, &ProfileLeft);
    service_ok(Status == NERR_Success, "NetUserDel failed: %lu\n", Status);
    ros_service_ok(!ProfileLeft, "the profile of the caller is left\n");
    Status = DeleteAccount(&Target, &ProfileLeft);
    service_ok(Status == NERR_Success, "NetUserDel failed: %lu\n", Status);
    ros_service_ok(!ProfileLeft, "the profile of the other account is left\n");
}

static void WINAPI
service_main(DWORD dwArgc, LPWSTR *lpszArgv)
{
    UNREFERENCED_PARAMETER(dwArgc);

    status_handle = RegisterServiceCtrlHandlerW(lpszArgv[0], service_handler);
    service_ok(status_handle != NULL, "RegisterServiceCtrlHandler failed: %lu\n", GetLastError());
    if (!status_handle)
        return;
    report_service_status(SERVICE_RUNNING);
    ServiceChecks();
    report_service_status(SERVICE_STOPPED);
}

static BOOL
start_service(PCSTR service_nameA, PCWSTR service_nameW)
{
    SERVICE_TABLE_ENTRYW Table[] = { { (PWSTR)service_nameW, service_main }, { NULL, NULL } };
    BOOL Ok;

    UNREFERENCED_PARAMETER(service_nameA);
    Ok = StartServiceCtrlDispatcherW(Table);
    service_ok(Ok, "StartServiceCtrlDispatcher failed: %lu\n", GetLastError());
    return Ok;
}

/*** Tester part of the test ***/

static void
my_test_server(PCSTR service_nameA, PCWSTR service_nameW, void *param)
{
    SC_HANDLE Manager, Service;
    SERVICE_STATUS Status;
    BOOL Ok;
    int i;

    UNREFERENCED_PARAMETER(service_nameA);
    UNREFERENCED_PARAMETER(param);

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!Manager)
    {
        skip("OpenSCManager failed: %lu\n", GetLastError());
        return;
    }
    Service = register_service_exW(Manager, TEST_NAME, service_nameW, NULL, SERVICE_ALL_ACCESS,
                                   SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE,
                                   NULL, NULL, NULL, NULL, NULL);
    if (!Service)
    {
        skip("CreateService failed: %lu\n", GetLastError());
        CloseServiceHandle(Manager);
        return;
    }

    Ok = StartServiceW(Service, 0, NULL);
    ok(Ok, "StartService failed: %lu\n", GetLastError());
    if (Ok)
    {
        /* The service stops by itself when its checks are done */
        ZeroMemory(&Status, sizeof(Status));
        for (i = 0; i < 1200; i++)
        {
            Ok = QueryServiceStatus(Service, &Status);
            if (!Ok || Status.dwCurrentState == SERVICE_STOPPED)
                break;
            Sleep(100);
        }
        ok(Ok && Status.dwCurrentState == SERVICE_STOPPED, "the service did not finish: state %lu\n",
           Status.dwCurrentState);
    }
    Ok = DeleteService(Service);
    ok(Ok, "DeleteService failed: %lu\n", GetLastError());
    CloseServiceHandle(Service);
    CloseServiceHandle(Manager);
}

/*** Who the caller is: programs of a standard user, confined ones, and one that is a secondary logon itself ***/

#define CALL_FAILED     0x80000000

/*
 * call <account>, the password in the environment: starts a program without a named desktop, suspended, and leaves it
 * to the test. The exit code is the id of the program, or CALL_FAILED and the error.
 */
static DWORD
CallMain(char **argv)
{
    ACCOUNT Account;
    PROCESS_INFORMATION Process;
    DWORD Error;
    BOOL Ok;

    ZeroMemory(&Account, sizeof(Account));
    MultiByteToWideChar(CP_ACP, 0, argv[3], -1, Account.Name, RTL_NUMBER_OF(Account.Name));
    GetEnvironmentVariableW(L"SLD_SECRET", Account.Password, RTL_NUMBER_OF(Account.Password));
    Ok = StartAs(&Account, NULL, CREATE_SUSPENDED, &Process);
    Error = GetLastError();
    SecureZeroMemory(&Account, sizeof(Account));
    if (!Ok)
        return CALL_FAILED | Error;
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    return Process.dwProcessId;
}

/* Runs the program a caller left behind (Run) or ends it */
static VOID
FinishLeftProgram(PCSTR Text, HANDLE Program, BOOL Run)
{
    DWORD Exit = MAXDWORD;

    if (Run)
        NtResumeProcess(Program);
    if (!Run || WaitForSingleObject(Program, 20000) != WAIT_OBJECT_0)
        TerminateProcess(Program, EXIT_NOT_RUN);
    WaitForSingleObject(Program, 10000);
    GetExitCodeProcess(Program, &Exit);
    if (Run)
        ros_ok(Exit == ERROR_SUCCESS, "%s: the program opened no window: %lu (0x%lx)\n", Text, Exit, Exit);
    CloseHandle(Program);
}

/* The program that the caller Process (which ends here) left behind, NULL if it could not start one */
static HANDLE
GetLeftProgram(PCSTR Text, PPROCESS_INFORMATION Process, DWORD *Error)
{
    DWORD Exit;
    HANDLE Program;

    Exit = FinishProcess(Process);
    *Error = Exit & ~CALL_FAILED;
    if (Exit & CALL_FAILED)
        return NULL;
    Program = OpenProcess(PROCESS_ALL_ACCESS, FALSE, Exit);
    ok(Program != NULL, "%s: OpenProcess(%lu) failed: %lu\n", Text, Exit, GetLastError());
    return Program;
}

/* A copy of the token of this process: with restricting SIDs that still let it run, or of low integrity */
static HANDLE
ConfinedToken(PSID OwnLogonSid, BOOL Low)
{
    static const WELL_KNOWN_SID_TYPE Types[] =
        { WinWorldSid, WinBuiltinUsersSid, WinBuiltinAdministratorsSid, WinRestrictedCodeSid, WinAuthenticatedUserSid };
    UCHAR Sids[RTL_NUMBER_OF(Types)][SECURITY_MAX_SID_SIZE], UserBuffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    SID_AND_ATTRIBUTES Restrict[RTL_NUMBER_OF(Types) + 2];
    TOKEN_MANDATORY_LABEL Label;
    HANDLE Token, New = NULL;
    DWORD Length, i;

    ZeroMemory(Restrict, sizeof(Restrict));
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Token))
        return NULL;
    if (Low)
    {
        Length = sizeof(Sids[0]);
        if (DuplicateTokenEx(Token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &New) &&
            CreateWellKnownSid(WinLowLabelSid, NULL, Sids[0], &Length))
        {
            Label.Label.Sid = Sids[0];
            Label.Label.Attributes = SE_GROUP_INTEGRITY;
            if (!SetTokenInformation(New, TokenIntegrityLevel, &Label, sizeof(Label) + Length))
            {
                CloseHandle(New);
                New = NULL;
            }
        }
    }
    else
    {
        for (i = 0; i < RTL_NUMBER_OF(Types); i++)
        {
            Length = sizeof(Sids[i]);
            CreateWellKnownSid(Types[i], NULL, Sids[i], &Length);
            Restrict[i].Sid = Sids[i];
        }
        GetTokenInformation(Token, TokenUser, UserBuffer, sizeof(UserBuffer), &Length);
        Restrict[i++].Sid = ((PTOKEN_USER)UserBuffer)->User.Sid;
        Restrict[i++].Sid = OwnLogonSid;
        if (!CreateRestrictedToken(Token, 0, 0, NULL, 0, NULL, i, Restrict, &New))
            New = NULL;
    }
    CloseHandle(Token);
    return New;
}

/* A caller that is confined: the logon SID of the session is not passed on */
static VOID
CheckConfinedCaller(PCSTR Text, const ACCOUNT *Target, PSID OwnSid, BOOL Low)
{
    UCHAR Sid[SECURITY_MAX_SID_SIZE];
    WCHAR Program[MAX_PATH], Command[MAX_PATH + 80];
    PROCESS_INFORMATION Process;
    STARTUPINFOW Startup;
    HANDLE Token, Left;
    PWSTR Environment = CallerEnvironment(Target->Password);
    DWORD Error;
    BOOL Ok;

    Token = ConfinedToken(OwnSid, Low);
    ok(Token != NULL && Environment != NULL, "%s: no token or environment: %lu\n", Text, GetLastError());
    if (Token != NULL && Environment != NULL)
    {
        GetModuleFileNameW(NULL, Program, RTL_NUMBER_OF(Program));
        StringCchPrintfW(Command, RTL_NUMBER_OF(Command), L"\"%ls\" " TEST_NAME L" call %ls", Program, Target->Name);
        ZeroMemory(&Startup, sizeof(Startup));
        Startup.cb = sizeof(Startup);
        Ok = CreateProcessAsUserW(Token, NULL, Command, NULL, NULL, FALSE, CREATE_UNICODE_ENVIRONMENT, Environment, NULL,
                                  &Startup, &Process);
        ok(Ok, "%s: CreateProcessAsUser failed: %lu\n", Text, GetLastError());
        if (Ok)
        {
            Left = GetLeftProgram(Text, &Process, &Error);
            if (Left == NULL)
            {
                /* It may also be kept from the service altogether */
                ros_ok(Error == ERROR_ACCESS_DENIED, "%s: CreateProcessWithLogonW failed: %lu\n", Text, Error);
            }
            else
            {
                Ok = GetLogonSid(Left, Sid);
                ros_ok(Ok, "%s: the logon SID of the program cannot be read: %lu\n", Text, GetLastError());
                if (Ok)
                    ros_ok(!EqualSid(OwnSid, Sid), "%s: the program has the logon SID of the session\n", Text);
                FinishLeftProgram(Text, Left, FALSE);
            }
        }
    }
    if (Token)
        CloseHandle(Token);
    if (Environment)
    {
        SecureZeroMemory(Environment, HeapSize(GetProcessHeap(), 0, Environment));
        HeapFree(GetProcessHeap(), 0, Environment);
    }
}

/* Whether the DACL of the session's directory of named objects has an entry for Sid; MAXDWORD if it cannot be read */
static DWORD
NamedObjectEntries(PSID Sid)
{
    WCHAR Path[64];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    UCHAR Buffer[4096];
    HANDLE Directory;
    PACL Dacl = NULL;
    BOOL Present = FALSE, Defaulted;
    PACCESS_ALLOWED_ACE Ace;
    DWORD Session = 0, Count = 0, i;
    ULONG Length;
    NTSTATUS Status;

    ProcessIdToSessionId(GetCurrentProcessId(), &Session);
    StringCchPrintfW(Path, RTL_NUMBER_OF(Path), L"\\Sessions\\%lu\\BaseNamedObjects", Session);
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(NtOpenDirectoryObject(&Directory, READ_CONTROL, &Attributes)))
        return MAXDWORD;
    Status = NtQuerySecurityObject(Directory, DACL_SECURITY_INFORMATION, Buffer, sizeof(Buffer), &Length);
    NtClose(Directory);
    if (!NT_SUCCESS(Status) || !GetSecurityDescriptorDacl(Buffer, &Present, &Dacl, &Defaulted) || !Present || !Dacl)
        return MAXDWORD;
    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (GetAce(Dacl, i, (PVOID *)&Ace) && Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
            EqualSid(Sid, (PSID)&Ace->SidStart))
        {
            Count++;
        }
    }
    return Count;
}

/* A program of a standard user that was itself started with CreateProcessWithLogonW starts one of a third account.
   Such a caller was not measured on Windows, nor one on a window station of its own */
static VOID
CheckNestedCaller(PCSTR Text, const ACCOUNT *Caller, const ACCOUNT *Target, PCWSTR Desktop, PSID OwnSid)
{
    UCHAR CallerSid[SECURITY_MAX_SID_SIZE], Sid[SECURITY_MAX_SID_SIZE];
    WCHAR Arguments[64];
    PROCESS_INFORMATION Process;
    PWSTR Environment = CallerEnvironment(Target->Password);
    HANDLE Left = NULL;
    DWORD Error, i;
    BOOL Ok = FALSE;

    StringCchPrintfW(Arguments, RTL_NUMBER_OF(Arguments), L"call %ls", Target->Name);
    if (Environment != NULL)
        Ok = StartAsEx(Caller, Desktop, 0, CREATE_SUSPENDED, Arguments, Environment, &Process);
    ok(Ok, "%s: CreateProcessWithLogonW failed: %lu\n", Text, GetLastError());
    if (Ok)
    {
        Ok = GetLogonSid(Process.hProcess, CallerSid);
        ok(Ok, "%s: the logon SID of the caller cannot be read: %lu\n", Text, GetLastError());
        ok(!Ok || EqualSid(OwnSid, CallerSid) == (Desktop == NULL), "%s: logon SID of the caller\n", Text);
        ResumeThread(Process.hThread);
        Left = GetLeftProgram(Text, &Process, &Error);
        ros_ok(Left != NULL, "%s: the caller started no program: %lu\n", Text, Error);
    }
    if (Left != NULL)
    {
        Ok = GetLogonSid(Left, Sid);
        ros_ok(Ok, "%s: the logon SID of the program cannot be read: %lu\n", Text, GetLastError());
        ros_ok(!Ok || EqualSid(CallerSid, Sid), "%s: the program does not have the logon SID of its caller\n", Text);
        if (Desktop != NULL)
        {
            /* The caller has ended. ReactOS lets its logon SID into the directory of named objects by an entry, which
               stays as long as a process has that SID */
            Sleep(1500);
            ros_ok(NamedObjectEntries(CallerSid) == 1, "%s: %lu entries for the named objects while the program exists\n",
                   Text, NamedObjectEntries(CallerSid));
        }
        FinishLeftProgram(Text, Left, TRUE);
        for (i = 0; Desktop != NULL && i < 100 && NamedObjectEntries(CallerSid) != 0; i++)
            Sleep(100);
        ros_ok(Desktop == NULL || NamedObjectEntries(CallerSid) == 0, "%s: %lu entries for the named objects are left\n",
           Text, NamedObjectEntries(CallerSid));
    }
    if (Environment)
    {
        SecureZeroMemory(Environment, HeapSize(GetProcessHeap(), 0, Environment));
        HeapFree(GetProcessHeap(), 0, Environment);
    }
}

static BOOL
IsHiveLoaded(PCWSTR SidString)
{
    HKEY Key;

    if (RegOpenKeyExW(HKEY_USERS, SidString, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(Key);
    return TRUE;
}

/* Two programs of one account with their profile. It stays loaded for the second one, and is unloaded after it
   although other processes (this one) have the same logon SID. When Windows unloads it was not measured */
static VOID
CheckProfile(const ACCOUNT *Target)
{
    UCHAR Sid[SECURITY_MAX_SID_SIZE];
    WCHAR Domain[64];
    DWORD SidLength = sizeof(Sid), DomainLength = RTL_NUMBER_OF(Domain), i;
    PROCESS_INFORMATION First, Second;
    SID_NAME_USE Use;
    PWSTR SidString = NULL;
    BOOL Ok;

    Ok = LookupAccountNameW(NULL, Target->Name, Sid, &SidLength, Domain, &DomainLength, &Use) &&
         ConvertSidToStringSidW(Sid, &SidString);
    ok(Ok, "profile: no SID for the account: %lu\n", GetLastError());
    if (!Ok)
        return;
    Ok = StartAsEx(Target, NULL, LOGON_WITH_PROFILE, CREATE_SUSPENDED, L"child", NULL, &First);
    ok(Ok, "profile: CreateProcessWithLogonW failed: %lu\n", GetLastError());
    if (Ok)
    {
        Ok = StartAsEx(Target, NULL, LOGON_WITH_PROFILE, CREATE_SUSPENDED, L"child", NULL, &Second);
        ok(Ok, "profile: the second CreateProcessWithLogonW failed: %lu\n", GetLastError());
        TerminateProcess(First.hProcess, EXIT_NOT_RUN);
        FinishProcess(&First);
        if (Ok)
        {
            Sleep(1500);
            ros_ok(IsHiveLoaded(SidString), "profile: unloaded while the second program exists\n");
            TerminateProcess(Second.hProcess, EXIT_NOT_RUN);
            FinishProcess(&Second);
        }
        for (i = 0; i < 100 && IsHiveLoaded(SidString); i++)
            Sleep(100);
        ros_ok(!IsHiveLoaded(SidString), "profile: still loaded after both programs\n");
    }
    LocalFree(SidString);
}

/*** What the shared logon SID opens between the caller and the program ***/

/* The rights MAXIMUM_ALLOWED gives on the process, or on its token; CALL_FAILED and the error if there are none */
static DWORD
MaximumRights(DWORD ProcessId, HANDLE Process, BOOL Token)
{
    OBJECT_BASIC_INFORMATION Info;
    HANDLE Opened = NULL, Object = NULL;
    DWORD Rights = CALL_FAILED | ERROR_GEN_FAILURE;

    if (Process == NULL)
        Process = Opened = OpenProcess(Token ? PROCESS_QUERY_LIMITED_INFORMATION : MAXIMUM_ALLOWED, FALSE, ProcessId);
    if (Process == NULL)
        return CALL_FAILED | GetLastError();
    if (Token && !OpenProcessToken(Process, MAXIMUM_ALLOWED, &Object))
        Rights = CALL_FAILED | GetLastError();
    else if (NT_SUCCESS(NtQueryObject(Token ? Object : Process, ObjectBasicInformation, &Info, sizeof(Info), NULL)))
        Rights = Info.GrantedAccess;
    if (Object)
        CloseHandle(Object);
    if (Opened)
        CloseHandle(Opened);
    return Rights;
}

/* What the DACL of a process or a thread allows a SID, 0 if it does not name it */
static DWORD
AllowedRights(HANDLE Object, PSID Sid)
{
    UCHAR Buffer[1024];
    PACCESS_ALLOWED_ACE Ace;
    PACL Dacl = NULL;
    BOOL Present, Defaulted;
    DWORD Length, Rights = 0, i;

    if (!GetKernelObjectSecurity(Object, DACL_SECURITY_INFORMATION, Buffer, sizeof(Buffer), &Length) ||
        !GetSecurityDescriptorDacl(Buffer, &Present, &Dacl, &Defaulted) || !Present || !Dacl)
        return CALL_FAILED | GetLastError();
    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (GetAce(Dacl, i, (PVOID *)&Ace) && Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && EqualSid(&Ace->SidStart, Sid))
            Rights |= Ace->Mask;
    }
    return Rights;
}

/*
 * Measured on Windows 10 (19045), two runs, an elevated caller and a standard user as the target. No desktop named:
 * the caller gets 0x121411 on the process and 0x2001f on the token of the program, the program 0x101001 (its integrity
 * is lower) and 0x2001f on those of the caller. The thread of the program allows the shared logon SID 0x121848. A
 * program with a logon SID of its own cannot be opened.
 */
static VOID
CheckRights(const ACCOUNT *Target)
{
    PROCESS_INFORMATION Process;
    UCHAR Sid[SECURITY_MAX_SID_SIZE];
    WCHAR Arguments[64];
    DWORD Rights, i;
    BOOLEAN Debug = FALSE;
    BOOL Ok;

    /* The debug privilege opens every process */
    RtlAdjustPrivilege(SE_DEBUG_PRIVILEGE, FALSE, FALSE, &Debug);

    Ok = StartAs(Target, NULL, CREATE_SUSPENDED, &Process);
    ok(Ok, "rights: CreateProcessWithLogonW failed: %lu\n", GetLastError());
    if (Ok)
    {
        Rights = MaximumRights(Process.dwProcessId, NULL, FALSE);
        ok(Rights == 0x121411, "rights: caller to program, process: 0x%lx\n", Rights);
        ok(GetLogonSid(GetCurrentProcess(), Sid), "rights: the caller has no logon SID\n");
        Rights = AllowedRights(Process.hThread, Sid);
        ok(Rights == 0x121848, "rights: caller to program, thread: 0x%lx\n", Rights);
        Rights = MaximumRights(0, Process.hProcess, TRUE);
        ok(Rights == 0x2001f, "rights: caller to program, token: 0x%lx\n", Rights);
        TerminateProcess(Process.hProcess, EXIT_NOT_RUN);
        FinishProcess(&Process);
    }

    for (i = 0; i < 2; i++)
    {
        StringCchPrintfW(Arguments, RTL_NUMBER_OF(Arguments), L"rights %lu %lu", GetCurrentProcessId(), i);
        Ok = StartAsEx(Target, NULL, 0, 0, Arguments, NULL, &Process);
        ok(Ok, "rights: CreateProcessWithLogonW failed: %lu\n", GetLastError());
        if (Ok)
        {
            Rights = FinishProcess(&Process);
            ok(Rights == (i ? 0x2001f : 0x101001), "rights: program to caller, %s: 0x%lx\n", i ? "token" : "process", Rights);
        }
    }

    Ok = StartAs(Target, L"WinSta0\\Default", CREATE_SUSPENDED, &Process);
    ok(Ok, "rights: CreateProcessWithLogonW with a desktop failed: %lu\n", GetLastError());
    if (Ok)
    {
        Rights = MaximumRights(Process.dwProcessId, NULL, FALSE);
        ok(Rights == (CALL_FAILED | ERROR_ACCESS_DENIED), "rights: caller to program with a named desktop, process: 0x%lx\n",
           Rights);
        TerminateProcess(Process.hProcess, EXIT_NOT_RUN);
        FinishProcess(&Process);
    }

    if (Debug)
        RtlAdjustPrivilege(SE_DEBUG_PRIVILEGE, TRUE, FALSE, &Debug);
}

START_TEST(SecondaryLogonCaller)
{
    ACCOUNT Caller, Target;
    UCHAR OwnSid[SECURITY_MAX_SID_SIZE], Sid[SECURITY_MAX_SID_SIZE];
    WCHAR RunName[40], RunDesktop[64];
    PROCESS_INFORMATION Process;
    HWINSTA Station = NULL;
    HDESK Desktop = NULL;
    HANDLE Token = NULL;
    BOOLEAN Old;
    DWORD Status;
    BOOL Ok, ProfileLeft;

    Status = CreateAccount(&Caller, L"slcc");
    if (Status == ERROR_ACCESS_DENIED)
    {
        skip("NetUserAdd needs an elevated administrator\n");
        return;
    }
    ok(Status == NERR_Success, "NetUserAdd failed: %lu\n", Status);
    Status = CreateAccount(&Target, L"slct");
    ok(Status == NERR_Success, "NetUserAdd failed: %lu\n", Status);
    Ok = GetLogonSid(GetCurrentProcess(), OwnSid);
    ok(Ok, "the caller has no logon SID: %lu\n", GetLastError());
    if (!Ok || !Caller.Created || !Target.Created)
        goto Cleanup;
    /* To open the programs that callers of other accounts leave behind */
    RtlAdjustPrivilege(SE_DEBUG_PRIVILEGE, TRUE, FALSE, &Old);

    /* The thread impersonates somebody: the program still belongs to the process */
    Ok = LogonUserW(Caller.Name, L".", Caller.Password, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Token);
    ok(Ok, "LogonUser failed: %lu\n", GetLastError());
    if (Ok)
    {
        ok(ImpersonateLoggedOnUser(Token), "ImpersonateLoggedOnUser failed: %lu\n", GetLastError());
        Ok = StartAs(&Target, NULL, CREATE_SUSPENDED, &Process);
        Status = GetLastError();
        RevertToSelf();
        CloseHandle(Token);
        ok(Ok, "impersonating: CreateProcessWithLogonW failed: %lu\n", Status);
        if (Ok)
        {
            Ok = GetLogonSid(Process.hProcess, Sid);
            ok(Ok, "impersonating: the logon SID of the program cannot be read: %lu\n", GetLastError());
            ros_ok(Ok && EqualSid(OwnSid, Sid), "impersonating: the program has another logon SID\n");
            ResumeThread(Process.hThread);
            Status = FinishProcess(&Process);
            ros_ok(Status == ERROR_SUCCESS, "impersonating: the program opened no window: %lu (0x%lx)\n", Status, Status);
        }
    }

    CheckConfinedCaller("restricted", &Target, OwnSid, FALSE);
    CheckConfinedCaller("low", &Target, OwnSid, TRUE);

    CheckNestedCaller("standard user", &Caller, &Target, NULL, OwnSid);
    StringCchPrintfW(RunName, RTL_NUMBER_OF(RunName), L"SlcRun%lx", GetCurrentProcessId());
    StringCchPrintfW(RunDesktop, RTL_NUMBER_OF(RunDesktop), L"%ls\\Default", RunName);
    Ok = MakeDesktop(RunName, NULL, 0, 0, &Station, &Desktop);
    ok(Ok, "no window station or desktop: %lu\n", GetLastError());
    if (Ok)
        CheckNestedCaller("on a named desktop", &Caller, &Target, RunDesktop, OwnSid);
    CloseDesktops(Station, Desktop);

    CheckProfile(&Target);
    CheckRights(&Target);

Cleanup:
    Status = DeleteAccount(&Caller, &ProfileLeft);
    ok(Status == NERR_Success, "NetUserDel failed: %lu\n", Status);
    ros_ok(!ProfileLeft, "the profile of the caller is left\n");
    Status = DeleteAccount(&Target, &ProfileLeft);
    ok(Status == NERR_Success, "NetUserDel failed: %lu\n", Status);
    ros_ok(!ProfileLeft, "the profile of the other account is left\n");
}

START_TEST(SecondaryLogonDesktop)
{
    ACCOUNT Target;
    BOOL ProfileLeft;
    DWORD Status;
    int argc;
    char **argv;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
        ExitProcess(ChildWindow());
    if (argc >= 7 && !strcmp(argv[2], "caller"))
        ExitProcess(CallerMain(argv));
    if (argc >= 4 && !strcmp(argv[2], "call"))
        ExitProcess(CallMain(argv));
    if (argc >= 5 && !strcmp(argv[2], "rights"))
        ExitProcess(MaximumRights(strtoul(argv[3], NULL, 10), NULL, strtoul(argv[4], NULL, 10) != 0));
    if (argc >= 3)
    {
        service_process(start_service, argc, argv);
        return;
    }

    /* The caller's own desktop; runas names none */
    Status = CreateAccount(&Target, L"sldd");
    if (Status == ERROR_ACCESS_DENIED)
    {
        skip("NetUserAdd needs an elevated administrator\n");
        return;
    }
    ok(Status == NERR_Success, "NetUserAdd failed: %lu\n", Status);
    if (Target.Created)
    {
        CheckOwnDesktop("no desktop", &Target, NULL, FALSE);
        CheckOwnDesktop("empty name", &Target, L"", FALSE);
        CheckOwnDesktop("WinSta0\\Default", &Target, L"WinSta0\\Default", TRUE);
        CheckOwnDesktop("Default", &Target, L"Default", TRUE);
    }
    Status = DeleteAccount(&Target, &ProfileLeft);
    ok(Status == NERR_Success, "NetUserDel failed: %lu\n", Status);
    ros_ok(!ProfileLeft, "the profile of the account is left\n");

    test_runner(my_test_server, NULL);
}
