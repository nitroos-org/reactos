/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NotifyServiceStatusChange: what only the service control manager can tell
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@e2b.dev>
 *
 * Rows (Windows Server 2022, measured earlier): a RUNNING waiter on a service that runs for a very short time gets its
 * notification; SERVICE_NOTIFY_DELETE_PENDING on a service handle returns 0 and is delivered when DeleteService is called;
 * registering on a service that is already marked for deletion returns ERROR_SERVICE_MARKED_FOR_DELETE; a service control
 * manager handle takes SERVICE_NOTIFY_CREATED. Not measured, so not checked: the contents of pszServiceNames and the
 * trigger bit of a created/deleted notification.
 * The test creates a service of its own whose image is this program: it reports RUNNING and STOPPED at once.
 */

#include "precomp.h"

static volatile LONG s_Hits;

static VOID CALLBACK NotifyCallback(PVOID Param)
{
    InterlockedIncrement(&s_Hits);
}

/* Waits up to Ms for Count callbacks in the alertable state of this thread */
static LONG PumpFor(DWORD Ms, LONG Count)
{
    DWORD Start = GetTickCount();

    while (GetTickCount() - Start < Ms && s_Hits < Count)
        SleepEx(20, TRUE);
    return s_Hits;
}

/* Service process side */
static WCHAR ServiceName[64];

static DWORD WINAPI
Handler(DWORD Control, DWORD EventType, LPVOID EventData, LPVOID Context)
{
    return NO_ERROR;
}

static VOID WINAPI
ServiceMainEx(DWORD argc, LPWSTR *argv)
{
    SERVICE_STATUS Status;
    SERVICE_STATUS_HANDLE hStatus;

    hStatus = RegisterServiceCtrlHandlerExW(ServiceName, Handler, NULL);
    if (!hStatus)
        return;
    RtlZeroMemory(&Status, sizeof(Status));
    Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    Status.dwCurrentState = SERVICE_RUNNING;
    SetServiceStatus(hStatus, &Status);
    Status.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(hStatus, &Status);
}

static VOID
ServiceProcess(PCSTR Name)
{
    SERVICE_TABLE_ENTRYW Table[2];

    MultiByteToWideChar(CP_ACP, 0, Name, -1, ServiceName, _countof(ServiceName));
    Table[0].lpServiceName = ServiceName;
    Table[0].lpServiceProc = ServiceMainEx;
    Table[1].lpServiceName = NULL;
    Table[1].lpServiceProc = NULL;
    StartServiceCtrlDispatcherW(Table);
}

/* Tester side */
static SC_HANDLE
MakeService(SC_HANDLE hScm, PCSTR Name, BOOL bRunnable)
{
    CHAR FileName[MAX_PATH], Command[MAX_PATH + 128];

    GetModuleFileNameA(NULL, FileName, _countof(FileName));
    StringCbPrintfA(Command, sizeof(Command), "\"%s\" NotifyServiceScm service %s", FileName, Name);
    return CreateServiceA(hScm, Name, Name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                          SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE, bRunnable ? Command : "C:\\nowhere.exe",
                          NULL, NULL, NULL, NULL, NULL);
}

START_TEST(NotifyServiceScm)
{
    DWORD (WINAPI *pW)(SC_HANDLE, DWORD, SERVICE_NOTIFYW *);
    SC_HANDLE hScm, hScmEnum, hService = NULL, hQuery = NULL, hOther = NULL;
    SERVICE_NOTIFYW Notify, Notify2;
    CHAR Name[64], Name2[64];
    SERVICE_STATUS_PROCESS Status;
    DWORD Needed, Err;
    int argc;
    char **argv;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "service"))
    {
        ServiceProcess(argv[3]);
        return;
    }

    pW = (PVOID)GetProcAddress(GetModuleHandleW(L"advapi32.dll"), "NotifyServiceStatusChangeW");
    if (!pW)
    {
        skip("NotifyServiceStatusChangeW is not exported\n");
        return;
    }

    hScm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!hScm)
    {
        skip("OpenSCManager failed with %lu\n", GetLastError());
        return;
    }

    StringCbPrintfA(Name, sizeof(Name), "RosNscA%lu", GetTickCount());
    StringCbPrintfA(Name2, sizeof(Name2), "RosNscB%lu", GetTickCount());
    hService = MakeService(hScm, Name, TRUE);
    ok(hService != NULL, "CreateService failed with %lu\n", GetLastError());
    if (!hService)
        goto done;
    hQuery = OpenServiceA(hScm, Name, SERVICE_QUERY_STATUS | DELETE);
    ok(hQuery != NULL, "OpenService failed with %lu\n", GetLastError());
    if (!hQuery)
        goto done;

    memset(&Notify, 0, sizeof(Notify));
    Notify.dwVersion = SERVICE_NOTIFY_STATUS_CHANGE;
    Notify.pfnNotifyCallback = NotifyCallback;

    /* A service that is RUNNING for no time at all: the notification still comes */
    s_Hits = 0;
    Err = pW(hQuery, SERVICE_NOTIFY_RUNNING, &Notify);
    ok(Err == ERROR_SUCCESS, "NotifyServiceStatusChange(RUNNING) returned %lu\n", Err);
    ok(StartServiceA(hService, 0, NULL), "StartService failed with %lu\n", GetLastError());
    ok(PumpFor(10000, 1) == 1, "no notification for a service that was running for a moment\n");
    ok(Notify.dwNotificationTriggered == SERVICE_NOTIFY_RUNNING, "triggered 0x%lx\n", Notify.dwNotificationTriggered);
    ok(Notify.ServiceStatus.dwCurrentState == SERVICE_RUNNING, "state %lu\n", Notify.ServiceStatus.dwCurrentState);
    /* it ended by itself */
    for (Needed = 0; Needed < 100; Needed++)
    {
        QueryServiceStatusEx(hQuery, SC_STATUS_PROCESS_INFO, (LPBYTE)&Status, sizeof(Status), &Err);
        if (Status.dwCurrentState == SERVICE_STOPPED)
            break;
        Sleep(100);
    }

    /* the service control manager handle: created services */
    hScmEnum = OpenSCManagerW(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    ok(hScmEnum != NULL, "OpenSCManager failed with %lu\n", GetLastError());
    memset(&Notify2, 0, sizeof(Notify2));
    Notify2.dwVersion = SERVICE_NOTIFY_STATUS_CHANGE;
    Notify2.pfnNotifyCallback = NotifyCallback;
    s_Hits = 0;
    Err = hScmEnum ? pW(hScmEnum, SERVICE_NOTIFY_CREATED, &Notify2) : ERROR_INVALID_HANDLE;
    ok(Err == ERROR_SUCCESS, "NotifyServiceStatusChange(CREATED) on the service control manager returned %lu\n", Err);
    if (Err == ERROR_SUCCESS)
    {
        hOther = MakeService(hScm, Name2, FALSE);
        ok(hOther != NULL, "CreateService failed with %lu\n", GetLastError());
        ok(PumpFor(10000, 1) == 1, "no notification for a created service\n");
        ok(Notify2.dwNotificationStatus == ERROR_SUCCESS, "status %lu\n", Notify2.dwNotificationStatus);
        if (Notify2.dwVersion >= 2 && Notify2.pszServiceNames != NULL)
            LocalFree(Notify2.pszServiceNames);
    }
    if (hScmEnum)
        CloseServiceHandle(hScmEnum);

    /* delete pending: registered on a service that is not marked, delivered when DeleteService is called */
    s_Hits = 0;
    Err = pW(hQuery, SERVICE_NOTIFY_DELETE_PENDING, &Notify);
    ok(Err == ERROR_SUCCESS, "NotifyServiceStatusChange(DELETE_PENDING) returned %lu\n", Err);
    Sleep(300);
    ok(PumpFor(100, 1) == 0, "DELETE_PENDING came before the service was deleted\n");
    ok(DeleteService(hQuery), "DeleteService failed with %lu\n", GetLastError());
    if (Err == ERROR_SUCCESS)
    {
        ok(PumpFor(10000, 1) == 1, "no notification for the delete mark\n");
        ok(Notify.dwNotificationTriggered == SERVICE_NOTIFY_DELETE_PENDING, "triggered 0x%lx\n", Notify.dwNotificationTriggered);
    }

    /* a service that is marked for deletion */
    Err = pW(hQuery, SERVICE_NOTIFY_RUNNING, &Notify);
    ok(Err == ERROR_SERVICE_MARKED_FOR_DELETE, "NotifyServiceStatusChange on a marked service returned %lu\n", Err);

done:
    if (hOther)
    {
        DeleteService(hOther);
        CloseServiceHandle(hOther);
    }
    if (hQuery)
        CloseServiceHandle(hQuery);
    if (hService)
    {
        DeleteService(hService);
        CloseServiceHandle(hService);
    }
    CloseServiceHandle(hScm);
}
