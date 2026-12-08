/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test that a service that answers a control slowly does not hold up the services of other processes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define SLOW_MS     6000    /* The slow service sleeps this long on INTERROGATE */
#define FAST_LIMIT  3000    /* What another service's control, or its start, may take meanwhile */

/* Service process side */
static WCHAR g_ServiceName[64];
static DWORD g_InterrogateDelay;
static SERVICE_STATUS_HANDLE g_StatusHandle;
static HANDLE g_StopEvent;

static VOID
ReportState(DWORD State)
{
    SERVICE_STATUS Status;

    RtlZeroMemory(&Status, sizeof(Status));
    Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    Status.dwCurrentState = State;
    Status.dwControlsAccepted = (State == SERVICE_RUNNING) ? SERVICE_ACCEPT_STOP : 0;
    Status.dwWaitHint = (State == SERVICE_RUNNING || State == SERVICE_STOPPED) ? 0 : 5000;
    SetServiceStatus(g_StatusHandle, &Status);
}

static DWORD WINAPI
ServiceHandler(DWORD Control, DWORD EventType, LPVOID EventData, LPVOID Context)
{
    if (Control == SERVICE_CONTROL_INTERROGATE)
    {
        Sleep(g_InterrogateDelay);
        ReportState(SERVICE_RUNNING);
    }
    else if (Control == SERVICE_CONTROL_STOP)
    {
        ReportState(SERVICE_STOP_PENDING);
        SetEvent(g_StopEvent);
    }
    return NO_ERROR;
}

static VOID WINAPI
ServiceMain(DWORD argc, LPWSTR *argv)
{
    g_StatusHandle = RegisterServiceCtrlHandlerExW(g_ServiceName, ServiceHandler, NULL);
    if (!g_StatusHandle)
        return;
    ReportState(SERVICE_RUNNING);
    WaitForSingleObject(g_StopEvent, 120000);
    ReportState(SERVICE_STOPPED);
}

static VOID
ServiceProcess(PCSTR Name, PCSTR DelayMs)
{
    SERVICE_TABLE_ENTRYW Table[2];

    MultiByteToWideChar(CP_ACP, 0, Name, -1, g_ServiceName, _countof(g_ServiceName));
    g_InterrogateDelay = strtoul(DelayMs, NULL, 10);
    g_StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Table[0].lpServiceName = g_ServiceName;
    Table[0].lpServiceProc = ServiceMain;
    Table[1].lpServiceName = NULL;
    Table[1].lpServiceProc = NULL;
    StartServiceCtrlDispatcherW(Table);
}

/* Tester side */
static BOOL
WaitForState(SC_HANDLE hService, DWORD State, DWORD Limit, LPSERVICE_STATUS_PROCESS Status)
{
    DWORD Needed, Waited;

    RtlZeroMemory(Status, sizeof(*Status));
    for (Waited = 0; Waited <= Limit; Waited += 100)
    {
        if (!QueryServiceStatusEx(hService, SC_STATUS_PROCESS_INFO, (LPBYTE)Status, sizeof(*Status), &Needed))
            return FALSE;
        if (Status->dwCurrentState == State)
            return TRUE;
        Sleep(100);
    }
    return FALSE;
}

static VOID
Cleanup(SC_HANDLE hService)
{
    SERVICE_STATUS_PROCESS Status;
    SERVICE_STATUS StopStatus;
    HANDLE hProcess;
    DWORD Needed;

    if (!hService)
        return;
    if (QueryServiceStatusEx(hService, SC_STATUS_PROCESS_INFO, (LPBYTE)&Status, sizeof(Status), &Needed) &&
        Status.dwCurrentState != SERVICE_STOPPED)
    {
        ControlService(hService, SERVICE_CONTROL_STOP, &StopStatus);
        if (!WaitForState(hService, SERVICE_STOPPED, 15000, &Status) && Status.dwProcessId)
        {
            hProcess = OpenProcess(PROCESS_TERMINATE, FALSE, Status.dwProcessId);
            if (hProcess)
            {
                TerminateProcess(hProcess, 1);
                CloseHandle(hProcess);
            }
        }
    }
    DeleteService(hService);
    CloseServiceHandle(hService);
}

static SC_HANDLE
CreateTestService(SC_HANDLE hScm, PCSTR Name, DWORD DelayMs)
{
    CHAR FileName[MAX_PATH], Command[MAX_PATH + 128];
    SC_HANDLE hService;
    DWORD Error;

    GetModuleFileNameA(NULL, FileName, _countof(FileName));
    StringCbPrintfA(Command, sizeof(Command), "\"%s\" ServiceControlLock service %s %lu", FileName, Name, DelayMs);
    hService = CreateServiceA(hScm, Name, Name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                              SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE, Command,
                              NULL, NULL, NULL, NULL, NULL);
    Error = GetLastError();
    ok(hService != NULL, "CreateService(%s) failed with %lu\n", Name, Error);
    return hService;
}

typedef struct _SLOW_CONTROL
{
    SC_HANDLE hService;
    BOOL Result;
    DWORD Error;
    DWORD Elapsed;
} SLOW_CONTROL;

static DWORD WINAPI
SlowControlThread(LPVOID Param)
{
    SLOW_CONTROL *Control = Param;
    SERVICE_STATUS Status;
    DWORD Start = GetTickCount();

    Control->Result = ControlService(Control->hService, SERVICE_CONTROL_INTERROGATE, &Status);
    Control->Error = GetLastError();
    Control->Elapsed = GetTickCount() - Start;
    return 0;
}

START_TEST(ServiceControlLock)
{
    SC_HANDLE hScm, hSlow = NULL, hFast = NULL, hThird = NULL;
    SERVICE_STATUS_PROCESS Status;
    SERVICE_STATUS ControlStatus;
    SLOW_CONTROL Slow;
    HANDLE hThread;
    CHAR Names[3][64];
    DWORD Start, Elapsed, Error;
    BOOL Ret;
    int argc;
    char **argv;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 5 && !strcmp(argv[2], "service"))
    {
        ServiceProcess(argv[3], argv[4]);
        return;
    }

    hScm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!hScm)
    {
        skip("OpenSCManager failed with %lu\n", GetLastError());
        return;
    }

    StringCbPrintfA(Names[0], sizeof(Names[0]), "RosSvcLockSlow%lu", GetTickCount());
    StringCbPrintfA(Names[1], sizeof(Names[1]), "RosSvcLockFast%lu", GetTickCount());
    StringCbPrintfA(Names[2], sizeof(Names[2]), "RosSvcLockThird%lu", GetTickCount());
    hSlow = CreateTestService(hScm, Names[0], SLOW_MS);
    hFast = CreateTestService(hScm, Names[1], 0);
    hThird = CreateTestService(hScm, Names[2], 0);
    if (!hSlow || !hFast || !hThird)
        goto done;

    Ret = StartServiceA(hSlow, 0, NULL);
    Error = GetLastError();
    ok(Ret, "StartService(slow) failed with %lu\n", Error);
    Ret = StartServiceA(hFast, 0, NULL);
    Error = GetLastError();
    ok(Ret, "StartService(fast) failed with %lu\n", Error);
    Ret = WaitForState(hSlow, SERVICE_RUNNING, 15000, &Status);
    ok(Ret, "slow service state %lu, expected running\n", Status.dwCurrentState);
    Ret = WaitForState(hFast, SERVICE_RUNNING, 15000, &Status);
    ok(Ret, "fast service state %lu, expected running\n", Status.dwCurrentState);

    /* The slow service holds its own control for SLOW_MS ... */
    RtlZeroMemory(&Slow, sizeof(Slow));
    Slow.hService = hSlow;
    hThread = CreateThread(NULL, 0, SlowControlThread, &Slow, 0, NULL);
    ok(hThread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (!hThread)
        goto done;
    Sleep(1000);

    /* ... but the control of a service in another process does not wait for it */
    Start = GetTickCount();
    Ret = ControlService(hFast, SERVICE_CONTROL_INTERROGATE, &ControlStatus);
    Error = GetLastError();
    Elapsed = GetTickCount() - Start;
    ok(Ret, "ControlService(fast, INTERROGATE) failed with %lu\n", Error);
    ok(Elapsed < FAST_LIMIT, "ControlService(fast, INTERROGATE) took %lu ms while another service was slow\n", Elapsed);

    /* Neither does a stop */
    Start = GetTickCount();
    Ret = ControlService(hFast, SERVICE_CONTROL_STOP, &ControlStatus);
    Error = GetLastError();
    Elapsed = GetTickCount() - Start;
    ok(Ret, "ControlService(fast, STOP) failed with %lu\n", Error);
    ok(Elapsed < FAST_LIMIT, "ControlService(fast, STOP) took %lu ms while another service was slow\n", Elapsed);
    Ret = WaitForState(hFast, SERVICE_STOPPED, FAST_LIMIT, &Status);
    ok(Ret, "fast service state %lu, expected stopped within %d ms\n", Status.dwCurrentState, FAST_LIMIT);

    /* Nor the start of a service in another process (the start itself is serialized with other starts only) */
    Start = GetTickCount();
    Ret = StartServiceA(hThird, 0, NULL);
    Error = GetLastError();
    ok(Ret, "StartService(third) failed with %lu\n", Error);
    Ret = WaitForState(hThird, SERVICE_RUNNING, FAST_LIMIT, &Status);
    Elapsed = GetTickCount() - Start;
    ok(Ret, "third service state %lu after %lu ms, expected running within %d ms\n",
       Status.dwCurrentState, Elapsed, FAST_LIMIT);

    /* The slow control itself still completes, with its own delay */
    WaitForSingleObject(hThread, 30000);
    CloseHandle(hThread);
    ok(Slow.Result, "ControlService(slow, INTERROGATE) failed with %lu\n", Slow.Error);
    ok(Slow.Elapsed >= SLOW_MS - 500, "ControlService(slow, INTERROGATE) took only %lu ms\n", Slow.Elapsed);

done:
    Cleanup(hSlow);
    Cleanup(hFast);
    Cleanup(hThird);
    CloseServiceHandle(hScm);
}
