/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NotifyServiceStatusChange: what only the service control manager can tell
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Rows (Windows Server 2022, measured earlier): a RUNNING waiter on a service that runs for a very short time gets its
 * notification; SERVICE_NOTIFY_DELETE_PENDING on a service handle returns 0 and is delivered when DeleteService is called;
 * registering on a service that is already marked for deletion returns ERROR_SERVICE_MARKED_FOR_DELETE; a service control
 * manager handle takes SERVICE_NOTIFY_CREATED. Not measured, so not checked: the contents of pszServiceNames and the
 * trigger bit of a created/deleted notification.
 * The test creates a service of its own whose image is this program: it reports RUNNING and STOPPED at once.
 */

#include "precomp.h"
#include "NotifyServiceScmRpc.h"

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

#define LIMIT_TRY 600

/*
 * What a client may make the service control manager hold. Rows: a manager handle without the enumerate right and a
 * service handle without the query right are refused; a process that keeps registering gets an error (not memory
 * without end) and gets registrations again after it has cancelled them. The Windows limit, if any, is not measured:
 * verify on the Windows reference (register on one service handle until the call fails, note the count and the error).
 */
static VOID
TestLimits(SC_HANDLE hScm, DWORD (WINAPI *pW)(SC_HANDLE, DWORD, SERVICE_NOTIFYW *))
{
    static SERVICE_NOTIFYW Many[LIMIT_TRY];
    CHAR Name3[64];
    SC_HANDLE hSvc, hStatus, hNoRight, hScmConnect;
    SERVICE_NOTIFYW One;
    DWORD Err = ERROR_SUCCESS;
    int i, Done = 0;

    StringCbPrintfA(Name3, sizeof(Name3), "RosNscC%lu", GetTickCount());
    hSvc = MakeService(hScm, Name3, FALSE);
    ok(hSvc != NULL, "CreateService failed with %lu\n", GetLastError());
    if (!hSvc)
        return;

    /* access: the right that QueryServiceStatus needs, the right that EnumServicesStatus needs */
    memset(&One, 0, sizeof(One));
    One.dwVersion = SERVICE_NOTIFY_STATUS_CHANGE;
    One.pfnNotifyCallback = NotifyCallback;
    hNoRight = OpenServiceA(hScm, Name3, SERVICE_INTERROGATE);
    ok(hNoRight != NULL, "OpenService failed with %lu\n", GetLastError());
    if (hNoRight)
    {
        Err = pW(hNoRight, SERVICE_NOTIFY_RUNNING, &One);
        ok(Err == ERROR_ACCESS_DENIED, "registration without SERVICE_QUERY_STATUS returned %lu\n", Err);
        CloseServiceHandle(hNoRight);
    }
    hScmConnect = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    ok(hScmConnect != NULL, "OpenSCManager failed with %lu\n", GetLastError());
    if (hScmConnect)
    {
        Err = pW(hScmConnect, SERVICE_NOTIFY_CREATED, &One);
        ok(Err == ERROR_ACCESS_DENIED, "registration on a manager handle without SC_MANAGER_ENUMERATE_SERVICE returned %lu\n", Err);
        CloseServiceHandle(hScmConnect);
    }

    /* the limit: the service is stopped and the mask asks for RUNNING, so every registration stays pending */
    hStatus = OpenServiceA(hScm, Name3, SERVICE_QUERY_STATUS | DELETE);
    ok(hStatus != NULL, "OpenService failed with %lu\n", GetLastError());
    if (hStatus)
    {
        for (i = 0; i < LIMIT_TRY; i++)
        {
            Many[i].dwVersion = SERVICE_NOTIFY_STATUS_CHANGE;
            Many[i].pfnNotifyCallback = NotifyCallback;
            Err = pW(hStatus, SERVICE_NOTIFY_RUNNING, &Many[i]);
            if (Err != ERROR_SUCCESS)
                break;
            Done++;
        }
        /* Windows shows no limit up to 30000 pending registrations of one process (measured); the service
           control manager here bounds them far above that (32768 per client), more than this test makes */
        ok(Done == LIMIT_TRY, "%d registrations accepted on one handle, last error %lu: expected all %d\n", Done, Err, LIMIT_TRY);
        trace("%d registrations accepted, then %lu\n", Done, Err);

        /* a cancelled registration gives its place back */
        CloseServiceHandle(hStatus);
        Sleep(500);
        hStatus = OpenServiceA(hScm, Name3, SERVICE_QUERY_STATUS | DELETE);
        if (hStatus)
        {
            Err = pW(hStatus, SERVICE_NOTIFY_RUNNING, &One);
            ok(Err == ERROR_SUCCESS, "registration after the others were cancelled returned %lu\n", Err);
            DeleteService(hStatus);
            CloseServiceHandle(hStatus);
        }
    }
    CloseServiceHandle(hSvc);
}

/*
 * The context handles of the interface are not typed: a client can pass a service, manager or lock handle where a
 * notification handle is expected, and a notification handle where the others are. advapi32 never does, so these rows
 * call the interface directly (NotifyServiceScmRpc.c). A handle of the wrong kind must be refused and left as it is
 * (the handle stays valid for its owner); forgetting it without closing it leaves the object in the service control
 * manager for ever: the service record of a service marked for deletion is then never removed and a lock is never
 * released. The service handle row shows that: it deletes a service while a second handle of it was passed to
 * RCloseNotifyHandle, closes everything and asks whether the service is gone, next to the same sequence without the
 * wrong close. Nothing here is measured on Windows (the interface is the same, the answers of a Windows service control
 * manager to a handle of the wrong kind are not recorded): verify on the Windows reference.
 */
static VOID
TestServiceRecordLeak(SC_HANDLE hScm, BOOL bWrongClose)
{
    CHAR Name[64];
    SC_HANDLE hCreate, hVictim, hGone;
    PVOID hRaw;
    DWORD Err;

    StringCbPrintfA(Name, sizeof(Name), "RosNscF%c%lu", bWrongClose ? 'W' : 'N', GetTickCount());
    hCreate = MakeService(hScm, Name, FALSE);
    ok(hCreate != NULL, "CreateService failed with %lu\n", GetLastError());
    if (!hCreate)
        return;
    hVictim = OpenServiceA(hScm, Name, SERVICE_QUERY_STATUS | DELETE);
    ok(hVictim != NULL, "OpenService failed with %lu\n", GetLastError());

    if (bWrongClose && hVictim)
    {
        hRaw = hVictim;
        Err = NscRawCloseNotify(&hRaw);
        ok(Err == ERROR_INVALID_HANDLE, "RCloseNotifyHandle on a service handle returned %lu\n", Err);
        ok(hRaw == (PVOID)hVictim, "RCloseNotifyHandle forgot the service handle (%p, was %p)\n", hRaw, hVictim);
        if (hRaw != (PVOID)hVictim)
            hVictim = NULL;     /* the client no longer has it: it is not ours to close */
    }

    ok(DeleteService(hCreate), "DeleteService failed with %lu\n", GetLastError());
    CloseServiceHandle(hCreate);
    if (hVictim)
        ok(CloseServiceHandle(hVictim), "CloseServiceHandle failed with %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    hGone = OpenServiceA(hScm, Name, SERVICE_QUERY_STATUS);
    ok(hGone == NULL, "a service deleted and closed everywhere (%s) can still be opened\n",
       bWrongClose ? "after a service handle went to RCloseNotifyHandle" : "control row");
    ok(GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST, "OpenService of the deleted service failed with %lu\n", GetLastError());
    if (hGone)
        CloseServiceHandle(hGone);
}

static VOID
TestForeignHandles(SC_HANDLE hScm)
{
    CHAR Name[64];
    SC_HANDLE hCreate, hQuery, hMgr, hTmp;
    PVOID hRaw, hNotify = NULL, hLock = NULL;
    SERVICE_STATUS Status;
    DWORD Err, Count;

    TestServiceRecordLeak(hScm, FALSE);
    TestServiceRecordLeak(hScm, TRUE);

    StringCbPrintfA(Name, sizeof(Name), "RosNscG%lu", GetTickCount());
    hCreate = MakeService(hScm, Name, FALSE);
    ok(hCreate != NULL, "CreateService failed with %lu\n", GetLastError());
    if (!hCreate)
        return;
    hQuery = OpenServiceA(hScm, Name, SERVICE_QUERY_STATUS);
    hMgr = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    ok(hQuery != NULL && hMgr != NULL, "OpenService/OpenSCManager failed with %lu\n", GetLastError());
    if (!hQuery || !hMgr)
        goto cleanup;

    /* a manager handle through RCloseNotifyHandle: refused, and still a manager handle */
    hRaw = hMgr;
    Err = NscRawCloseNotify(&hRaw);
    ok(Err == ERROR_INVALID_HANDLE, "RCloseNotifyHandle on a manager handle returned %lu\n", Err);
    ok(hRaw == (PVOID)hMgr, "RCloseNotifyHandle forgot the manager handle\n");
    if (hRaw == (PVOID)hMgr)
    {
        hTmp = OpenServiceA(hMgr, Name, SERVICE_QUERY_STATUS);
        ok(hTmp != NULL, "the manager handle that went to RCloseNotifyHandle does not work any more (%lu)\n", GetLastError());
        if (hTmp)
            CloseServiceHandle(hTmp);
    }

    /* a registration (a notification handle) through the calls that take the other kinds */
    Err = NscRawRegister(hQuery, SERVICE_NOTIFY_RUNNING, &hNotify);
    ok(Err == ERROR_SUCCESS && hNotify != NULL, "RNotifyServiceStatusChange returned %lu (handle %p)\n", Err, hNotify);
    if (Err == ERROR_SUCCESS && hNotify != NULL)
    {
        hRaw = hNotify;
        Err = NscRawCloseService(&hRaw);
        ok(Err == ERROR_INVALID_HANDLE, "RCloseServiceHandle on a notification handle returned %lu\n", Err);
        ok(hRaw == hNotify, "RCloseServiceHandle forgot the notification handle\n");

        Err = NscRawQueryStatus(hNotify);
        ok(Err == ERROR_INVALID_HANDLE, "RQueryServiceStatus on a notification handle returned %lu\n", Err);

        hRaw = hNotify;
        Err = NscRawUnlock(&hRaw);
        ok(Err == ERROR_INVALID_SERVICE_LOCK, "RUnlockServiceDatabase on a notification handle returned %lu\n", Err);
        ok(hRaw == hNotify, "RUnlockServiceDatabase forgot the notification handle\n");

        Err = NscRawRegister(hNotify, SERVICE_NOTIFY_RUNNING, &hRaw);
        ok(Err == ERROR_INVALID_HANDLE, "RNotifyServiceStatusChange on a notification handle returned %lu\n", Err);
        ok(hRaw == NULL, "a registration made on a notification handle: %p\n", hRaw);

        /* nothing was freed: the registration still answers */
        Err = NscRawGetResults(hNotify, &Count);
        ok(Err == ERROR_SUCCESS, "RGetNotifyResults on the registration returned %lu after the foreign calls\n", Err);

        /* the right close frees it; there is nothing left to close a second time */
        hRaw = hNotify;
        Err = NscRawCloseNotify(&hRaw);
        ok(Err == ERROR_SUCCESS, "RCloseNotifyHandle on the registration returned %lu\n", Err);
        ok(hRaw == NULL, "RCloseNotifyHandle did not forget the registration (%p)\n", hRaw);
        hRaw = NULL;
        Err = NscRawCloseNotify(&hRaw);
        ok(Err != ERROR_SUCCESS, "a second RCloseNotifyHandle returned success\n");
        trace("second RCloseNotifyHandle on the forgotten handle: 0x%lx\n", Err);
        hNotify = NULL;
    }

    /* RGetNotifyResults with a handle of another kind */
    Err = NscRawGetResults(hQuery, &Count);
    ok(Err == ERROR_INVALID_HANDLE, "RGetNotifyResults on a service handle returned %lu\n", Err);
    Err = NscRawGetResults(hMgr, &Count);
    ok(Err == ERROR_INVALID_HANDLE, "RGetNotifyResults on a manager handle returned %lu\n", Err);
    ok(QueryServiceStatus(hQuery, &Status), "the service handle does not work after RGetNotifyResults: %lu\n", GetLastError());

    /* a lock handle through RCloseNotifyHandle: refused, and the lock is still held by its owner, who can release it.
       (Before the change the lock was forgotten and held for ever: this row leaves the database locked in a services.exe
       without the change, so it is the last one.) */
    Err = NscRawLock(hMgr, &hLock);
    ok(Err == ERROR_SUCCESS && hLock != NULL, "RLockServiceDatabase returned %lu\n", Err);
    if (Err == ERROR_SUCCESS && hLock != NULL)
    {
        hRaw = hLock;
        Err = NscRawCloseNotify(&hRaw);
        ok(Err == ERROR_INVALID_HANDLE, "RCloseNotifyHandle on a lock handle returned %lu\n", Err);
        ok(hRaw == hLock, "RCloseNotifyHandle forgot the lock handle\n");
        if (hRaw == hLock)
        {
            Err = NscRawUnlock(&hLock);
            ok(Err == ERROR_SUCCESS, "RUnlockServiceDatabase returned %lu\n", Err);
            ok(hLock == NULL, "RUnlockServiceDatabase did not forget the lock\n");
            Err = NscRawLock(hMgr, &hLock);
            ok(Err == ERROR_SUCCESS, "the database cannot be locked again after the lock was released (%lu)\n", Err);
            if (Err == ERROR_SUCCESS)
                NscRawUnlock(&hLock);
        }
    }

cleanup:
    if (hMgr)
        CloseServiceHandle(hMgr);
    if (hQuery)
        CloseServiceHandle(hQuery);
    DeleteService(hCreate);
    CloseServiceHandle(hCreate);
}

/*
 * Measured on Windows Server 2022 (10.0.20348.587) on an existing stopped service, manager handles opened with
 * SC_MANAGER_CONNECT (1), SC_MANAGER_ENUMERATE_SERVICE (4), 5 and SC_MANAGER_ALL_ACCESS, masks CREATED (0x80), DELETED (0x100)
 * and both (0x180): dwVersion 1 on a manager handle returns 87 (ERROR_INVALID_PARAMETER) in every combination, also when the
 * handle lacks the right (the version is judged before the right); dwVersion 2 returns 0, or 5 for CONNECT only. A second
 * registration (the other mask) on a manager handle that already has one returns 1242 (ERROR_ALREADY_REGISTERED).
 * Not measured: a second registration with the SAME mask, and a new one after the first has fired.
 */
static VOID
TestManagerHandle(SC_HANDLE hScm, DWORD (WINAPI *pW)(SC_HANDLE, DWORD, SERVICE_NOTIFYW *))
{
    static const DWORD Rights[] = { SC_MANAGER_CONNECT, SC_MANAGER_ENUMERATE_SERVICE, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE, SC_MANAGER_ALL_ACCESS };
    static const DWORD Masks[] = { SERVICE_NOTIFY_CREATED, SERVICE_NOTIFY_DELETED, SERVICE_NOTIFY_CREATED | SERVICE_NOTIFY_DELETED };
    SC_HANDLE hMgr, hMgr2;
    SERVICE_NOTIFYW Notify, Second;
    CHAR Name[64];
    SC_HANDLE hCreated;
    DWORD Err, Expected;
    int i, j;

    for (i = 0; i < (int)RTL_NUMBER_OF(Rights); i++)
    {
        for (j = 0; j < (int)RTL_NUMBER_OF(Masks); j++)
        {
            hMgr = OpenSCManagerW(NULL, NULL, Rights[i]);
            ok(hMgr != NULL, "OpenSCManager(0x%lx) failed with %lu\n", Rights[i], GetLastError());
            if (!hMgr)
                continue;

            memset(&Notify, 0, sizeof(Notify));
            Notify.dwVersion = SERVICE_NOTIFY_STATUS_CHANGE_1;
            Notify.pfnNotifyCallback = NotifyCallback;
            Err = pW(hMgr, Masks[j], &Notify);
            ok(Err == ERROR_INVALID_PARAMETER, "manager 0x%lx mask 0x%lx dwVersion 1: returned %lu, expected 87\n", Rights[i], Masks[j], Err);

            memset(&Notify, 0, sizeof(Notify));
            Notify.dwVersion = SERVICE_NOTIFY_STATUS_CHANGE_2;
            Notify.pfnNotifyCallback = NotifyCallback;
            Expected = (Rights[i] & SC_MANAGER_ENUMERATE_SERVICE) ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
            Err = pW(hMgr, Masks[j], &Notify);
            ok(Err == Expected, "manager 0x%lx mask 0x%lx dwVersion 2: returned %lu, expected %lu\n", Rights[i], Masks[j], Err, Expected);

            CloseServiceHandle(hMgr);
        }
    }

    /* a second registration on the handle; the first one keeps working and the handle gives its place back when it is closed */
    hMgr = OpenSCManagerW(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    ok(hMgr != NULL, "OpenSCManager failed with %lu\n", GetLastError());
    if (!hMgr)
        return;
    memset(&Notify, 0, sizeof(Notify));
    Notify.dwVersion = SERVICE_NOTIFY_STATUS_CHANGE_2;
    Notify.pfnNotifyCallback = NotifyCallback;
    memset(&Second, 0, sizeof(Second));
    Second.dwVersion = SERVICE_NOTIFY_STATUS_CHANGE_2;
    Second.pfnNotifyCallback = NotifyCallback;

    s_Hits = 0;
    Err = pW(hMgr, SERVICE_NOTIFY_CREATED, &Notify);
    ok(Err == ERROR_SUCCESS, "first registration on the manager handle returned %lu\n", Err);
    if (Err == ERROR_SUCCESS)
    {
        Err = pW(hMgr, SERVICE_NOTIFY_DELETED, &Second);
        ok(Err == ERROR_ALREADY_REGISTERED, "second registration on a manager handle returned %lu, expected 1242\n", Err);

        StringCbPrintfA(Name, sizeof(Name), "RosNscD%lu", GetTickCount());
        hCreated = MakeService(hScm, Name, FALSE);
        ok(hCreated != NULL, "CreateService failed with %lu\n", GetLastError());
        ok(PumpFor(10000, 1) == 1, "no notification for a created service after the second registration was refused (hits %ld)\n", s_Hits);
        ok(Notify.dwNotificationStatus == ERROR_SUCCESS, "status %lu\n", Notify.dwNotificationStatus);
        if (Notify.dwNotificationTriggered != 0 && Notify.pszServiceNames != NULL)
            LocalFree(Notify.pszServiceNames);
        if (hCreated)
        {
            DeleteService(hCreated);
            CloseServiceHandle(hCreated);
        }
    }
    CloseServiceHandle(hMgr);

    /* another handle is a place of its own, and a closed handle left nothing behind */
    hMgr2 = OpenSCManagerW(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    ok(hMgr2 != NULL, "OpenSCManager failed with %lu\n", GetLastError());
    if (hMgr2)
    {
        memset(&Second, 0, sizeof(Second));
        Second.dwVersion = SERVICE_NOTIFY_STATUS_CHANGE_2;
        Second.pfnNotifyCallback = NotifyCallback;
        Err = pW(hMgr2, SERVICE_NOTIFY_DELETED, &Second);
        ok(Err == ERROR_SUCCESS, "registration on a new manager handle returned %lu\n", Err);
        CloseServiceHandle(hMgr2);
    }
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

    TestLimits(hScm, pW);
    TestForeignHandles(hScm);
    TestManagerHandle(hScm, pW);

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
