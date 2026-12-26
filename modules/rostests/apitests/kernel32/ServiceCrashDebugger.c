/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test that a crashed service ends when its crash debugger does not attach
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <winsvc.h>
#include <winuser.h>
#include <tlhelp32.h>

/*
 * With a debugger under AeDebug and Auto = 1, a crashing program starts it and
 * waits until it signals that it is attached, or ends. The debugger of a
 * service runs on the window station and the desktop of the service and can
 * make a window there (Windows 10, for LocalService, NetworkService and
 * LocalSystem). The service has to end when its debugger has ended.
 *
 * The service and the debugger are this program. The debugger ends without
 * attaching. The test runs on ReactOS only: it changes the debugger of the
 * machine from just before the crash until the debugger is seen.
 *
 * Where the crashed service does not end, the test ends it and its debugger.
 */

#define SERVICE_NAME        L"k32svccrash"
#define AEDEBUG_KEY         L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\AeDebug"

/* How long the service lives before it crashes, and how long it may take to end */
#define CRASH_DELAY         2000
#define END_LIMIT           20000

/* What the service and its debugger say of the desktop they are on */
#define REPORT_NAME         L"Global\\k32svccrash"

typedef struct _DESKTOP_REPORT
{
    LONG Written;
    WCHAR Station[64];
    WCHAR Desktop[64];
    DWORD WindowError;
} DESKTOP_REPORT, *PDESKTOP_REPORT;

typedef struct _REPORT
{
    DESKTOP_REPORT Service;
    DESKTOP_REPORT Debugger;
} REPORT, *PREPORT;

static VOID WriteReport(BOOL Debugger)
{
    HANDLE hMapping = OpenFileMappingW(FILE_MAP_WRITE, FALSE, REPORT_NAME);
    PREPORT Report = hMapping ? MapViewOfFile(hMapping, FILE_MAP_WRITE, 0, 0, sizeof(REPORT)) : NULL;
    PDESKTOP_REPORT Own;
    HWND hWnd;
    DWORD Length;

    if (!Report)
        return;
    Own = Debugger ? &Report->Debugger : &Report->Service;
    GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, Own->Station, sizeof(Own->Station), &Length);
    GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, Own->Desktop, sizeof(Own->Desktop), &Length);
    SetLastError(ERROR_SUCCESS);
    hWnd = CreateWindowW(L"STATIC", L"k32svccrash", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    Own->WindowError = hWnd ? ERROR_SUCCESS : GetLastError();
    if (hWnd)
        DestroyWindow(hWnd);
    InterlockedExchange(&Own->Written, TRUE);
}

/* Service side **************************************************************/

static SERVICE_STATUS_HANDLE StatusHandle;

static VOID WINAPI ServiceHandler(DWORD Control)
{
}

static VOID WINAPI ServiceMain(DWORD Argc, LPWSTR *Argv)
{
    SERVICE_STATUS Status = { SERVICE_WIN32_OWN_PROCESS, SERVICE_RUNNING };
    volatile LONG *NullPointer = NULL;

    StatusHandle = RegisterServiceCtrlHandlerW(SERVICE_NAME, ServiceHandler);
    SetServiceStatus(StatusHandle, &Status);
    WriteReport(FALSE);

    /* Time for the test to open this process and to set the debugger */
    Sleep(CRASH_DELAY);

    /* Crash with all the error boxes on, whatever mode this process was started in */
    SetErrorMode(0);
    *NullPointer = 1;
}

/* Test side *****************************************************************/

typedef struct _SAVED_VALUE
{
    PCWSTR Name;
    LONG Error;
    DWORD Type;
    DWORD Size;
    BYTE Data[1024];
} SAVED_VALUE;

static BOOL IsReactOS(VOID)
{
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ReactOS", 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(hKey);
    return TRUE;
}

static BOOL SaveValue(HKEY hKey, PCWSTR Name, SAVED_VALUE *Saved)
{
    Saved->Name = Name;
    Saved->Size = sizeof(Saved->Data);
    Saved->Error = RegQueryValueExW(hKey, Name, NULL, &Saved->Type, Saved->Data, &Saved->Size);
    return Saved->Error == ERROR_SUCCESS || Saved->Error == ERROR_FILE_NOT_FOUND;
}

static VOID RestoreValue(HKEY hKey, const SAVED_VALUE *Saved)
{
    LONG Error;

    if (Saved->Error == ERROR_SUCCESS)
        Error = RegSetValueExW(hKey, Saved->Name, 0, Saved->Type, Saved->Data, Saved->Size);
    else
        Error = RegDeleteValueW(hKey, Saved->Name);
    ok(Error == ERROR_SUCCESS || Error == ERROR_FILE_NOT_FOUND, "Cannot restore %S: %ld\n", Saved->Name, Error);
}

static LONG SetString(HKEY hKey, PCWSTR Name, PCWSTR Value)
{
    return RegSetValueExW(hKey, Name, 0, REG_SZ, (const BYTE *)Value, (wcslen(Value) + 1) * sizeof(WCHAR));
}

/* A service process of another account is opened with the debug privilege only */
static VOID EnableDebugPrivilege(VOID)
{
    TOKEN_PRIVILEGES Privileges;
    HANDLE hToken;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken))
        return;
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, L"SeDebugPrivilege", &Privileges.Privileges[0].Luid))
        AdjustTokenPrivileges(hToken, FALSE, &Privileges, 0, NULL, NULL);
    CloseHandle(hToken);
}

/* The debugger that a process started: a program of this name whose parent it is */
static HANDLE OpenDebuggerOf(DWORD ProcessId, PCWSTR ExeName)
{
    PROCESSENTRY32W Entry = { sizeof(Entry) };
    HANDLE hSnapshot, hProcess = NULL;
    BOOL More;

    hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnapshot == INVALID_HANDLE_VALUE)
        return NULL;
    for (More = Process32FirstW(hSnapshot, &Entry); More && !hProcess; More = Process32NextW(hSnapshot, &Entry))
    {
        if (Entry.th32ParentProcessID == ProcessId && !_wcsicmp(Entry.szExeFile, ExeName))
            hProcess = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, Entry.th32ProcessID);
    }
    CloseHandle(hSnapshot);
    return hProcess;
}

/* Lets the running service crash with this program as the debugger, and waits for its end */
static VOID TestCrash(HKEY hAeDebug, PCWSTR Account, HANDLE hProcess, DWORD ProcessId, PCWSTR FileName)
{
    SAVED_VALUE Debugger, Auto;
    WCHAR Command[MAX_PATH + 80];
    HANDLE hDebugger = NULL;
    DWORD Start, Elapsed, Code = 0, Wait;
    BOOL Changed;

    if (!SaveValue(hAeDebug, L"Debugger", &Debugger) || !SaveValue(hAeDebug, L"Auto", &Auto))
    {
        skip("Cannot read the debugger of the machine\n");
        TerminateProcess(hProcess, 0xDEAD);
        return;
    }

    StringCchPrintfW(Command, _countof(Command), L"\"%s\" ServiceCrashDebugger debugger %%ld %%ld", FileName);
    Changed = TRUE;
    ok(SetString(hAeDebug, L"Debugger", Command) == ERROR_SUCCESS &&
       SetString(hAeDebug, L"Auto", L"1") == ERROR_SUCCESS, "Cannot set the debugger\n");

    Start = GetTickCount();
    do
    {
        Wait = WaitForSingleObject(hProcess, 20);
        if (!hDebugger)
            hDebugger = OpenDebuggerOf(ProcessId, wcsrchr(FileName, L'\\') + 1);
        Elapsed = GetTickCount() - Start;

        /* The service has read the setting: no other program should */
        if (Changed && (hDebugger || Wait == WAIT_OBJECT_0 || Elapsed >= END_LIMIT))
        {
            RestoreValue(hAeDebug, &Debugger);
            RestoreValue(hAeDebug, &Auto);
            Changed = FALSE;
        }
    } while (Wait != WAIT_OBJECT_0 && Elapsed < END_LIMIT);

    ok(Wait == WAIT_OBJECT_0, "%S: the crashed service is still there after %lu ms\n", Account, Elapsed);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(hProcess, 0xDEAD);
    WaitForSingleObject(hProcess, 10000);
    GetExitCodeProcess(hProcess, &Code);
    ok(Code == STATUS_ACCESS_VIOLATION, "%S: exit code 0x%lx\n", Account, Code);
    trace("%S: ended after %lu ms with code 0x%lx\n", Account, Elapsed, Code);

    /* It may be too short-lived to be seen */
    if (hDebugger)
    {
        Wait = WaitForSingleObject(hDebugger, 5000);
        ok(Wait == WAIT_OBJECT_0, "%S: the debugger is left\n", Account);
        if (Wait != WAIT_OBJECT_0)
            TerminateProcess(hDebugger, 0xDEAD);
        CloseHandle(hDebugger);
    }
}

static VOID TestAccount(SC_HANDLE hManager, HKEY hAeDebug, PREPORT Report, PCWSTR Account)
{
    WCHAR FileName[MAX_PATH], Command[MAX_PATH + 80];
    SERVICE_STATUS_PROCESS Status = { 0 };
    SC_HANDLE hService;
    HANDLE hProcess = NULL;
    DWORD Needed, i;

    ZeroMemory(Report, sizeof(*Report));
    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCchPrintfW(Command, _countof(Command), L"\"%s\" ServiceCrashDebugger service", FileName);
    hService = CreateServiceW(hManager, SERVICE_NAME, NULL, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                              SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE, Command, NULL, NULL, NULL, Account, NULL);
    if (!hService)
    {
        skip("%S: CreateService failed with %lu\n", Account, GetLastError());
        return;
    }

    if (StartServiceW(hService, 0, NULL) &&
        QueryServiceStatusEx(hService, SC_STATUS_PROCESS_INFO, (PBYTE)&Status, sizeof(Status), &Needed) &&
        Status.dwProcessId)
    {
        hProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION | PROCESS_TERMINATE, FALSE, Status.dwProcessId);
    }
    if (hProcess)
    {
        TestCrash(hAeDebug, Account, hProcess, Status.dwProcessId, FileName);
        CloseHandle(hProcess);

        ok(Report->Service.Written, "%S: the service wrote no report\n", Account);
        ok(Report->Debugger.Written, "%S: the debugger did not start\n", Account);
        if (Report->Service.Written && Report->Debugger.Written)
        {
            ok(!_wcsicmp(Report->Debugger.Station, Report->Service.Station) &&
               !_wcsicmp(Report->Debugger.Desktop, Report->Service.Desktop),
               "%S: the debugger is on %S\\%S, the service on %S\\%S\n", Account, Report->Debugger.Station,
               Report->Debugger.Desktop, Report->Service.Station, Report->Service.Desktop);
            ok(Report->Debugger.WindowError == ERROR_SUCCESS, "%S: the debugger can make no window, error %lu\n",
               Account, Report->Debugger.WindowError);
        }
    }
    else
    {
        skip("%S: no service process (error %lu)\n", Account, GetLastError());
    }

    ok(DeleteService(hService), "%S: DeleteService failed with %lu\n", Account, GetLastError());
    CloseServiceHandle(hService);
    /* The name is free again when the service control manager has seen the process end */
    for (i = 0; i < 100; i++)
    {
        hService = OpenServiceW(hManager, SERVICE_NAME, SERVICE_QUERY_STATUS);
        if (!hService)
            break;
        CloseServiceHandle(hService);
        Sleep(100);
    }
}

START_TEST(ServiceCrashDebugger)
{
    static const SERVICE_TABLE_ENTRYW ServiceTable[] = { { (PWSTR)SERVICE_NAME, ServiceMain }, { NULL, NULL } };
    SECURITY_DESCRIPTOR Descriptor;
    SECURITY_ATTRIBUTES Attributes = { sizeof(Attributes), &Descriptor, FALSE };
    HANDLE hMapping;
    PREPORT Report = NULL;
    SC_HANDLE hManager;
    PCHAR *Argv;
    HKEY hKey;

    if (winetest_get_mainargs(&Argv) >= 3)
    {
        if (!strcmp(Argv[2], "service"))
            StartServiceCtrlDispatcherW(ServiceTable);
        else /* The debugger, which ends without attaching */
            WriteReport(TRUE);
        return;
    }

    if (!IsReactOS())
    {
        skip("This test changes the debugger of the machine\n");
        return;
    }

    hManager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
    if (!hManager)
    {
        skip("OpenSCManager failed with %lu\n", GetLastError());
        return;
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, AEDEBUG_KEY, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hKey) != ERROR_SUCCESS)
    {
        skip("Cannot open the AeDebug key\n");
        CloseServiceHandle(hManager);
        return;
    }

    /* The accounts of the services write to it */
    InitializeSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&Descriptor, TRUE, NULL, FALSE);
    hMapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &Attributes, PAGE_READWRITE, 0, sizeof(REPORT), REPORT_NAME);
    if (hMapping)
        Report = MapViewOfFile(hMapping, FILE_MAP_WRITE, 0, 0, sizeof(REPORT));
    ok(Report != NULL, "No memory for the reports, error %lu\n", GetLastError());
    if (Report)
    {
        EnableDebugPrivilege();
        TestAccount(hManager, hKey, Report, L"NT AUTHORITY\\LocalService");
        TestAccount(hManager, hKey, Report, L"NT AUTHORITY\\NetworkService");
        TestAccount(hManager, hKey, Report, L"LocalSystem");
        UnmapViewOfFile(Report);
    }
    if (hMapping)
        CloseHandle(hMapping);

    RegCloseKey(hKey);
    CloseServiceHandle(hManager);
}
