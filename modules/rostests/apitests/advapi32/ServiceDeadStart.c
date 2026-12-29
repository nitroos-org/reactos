/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         StartService for a service whose process ends before it connects to the service controller
 */

#include "precomp.h"

#include "svchlp.h"

/*
 * Measured on Windows 10 (19045), 64-bit and 32-bit services, SERVICE_WIN32_OWN_PROCESS and
 * SERVICE_WIN32_SHARE_PROCESS (alone in its process):
 * - AtOnce: the process ends as soon as it runs. The start fails with ERROR_SERVICE_REQUEST_TIMEOUT within 16 ms.
 * - Later: the process lives for half a second and ends without a connect. The start does not return while it lives, and
 *   fails with the same error as soon as it has ended.
 * After both the service is stopped, without a process id. One with a process of its own has exit code 0 and a wait hint
 * of two seconds then; for the other type it was not measured with a service that had never run before.
 * That a process can take its time before it connects (Slow) is documented: "within 30 seconds".
 * https://learn.microsoft.com/windows/win32/api/winsvc/nf-winsvc-startservicectrldispatcherw
 */

#define SLOW_START 1500     /* ms, a process that takes its time before it connects */
#define TIME_LIMIT 10000    /* ms, far below the time limit of a start */

/*** Service part of the test ***/

static SERVICE_STATUS_HANDLE status_handle;
static HANDLE stop_event;

static void
report(DWORD state)
{
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS };

    status.dwCurrentState = state;
    status.dwControlsAccepted = (state == SERVICE_RUNNING) ? SERVICE_ACCEPT_STOP : 0;
    SetServiceStatus(status_handle, &status);
}

static VOID WINAPI
service_handler(DWORD ctrl)
{
    if (ctrl == SERVICE_CONTROL_STOP)
        SetEvent(stop_event);
}

static void WINAPI
service_main(DWORD argc, LPWSTR *argv)
{
    stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    status_handle = RegisterServiceCtrlHandlerW(argv[0], service_handler);
    if (!status_handle)
        return;
    report(SERVICE_RUNNING);
    WaitForSingleObject(stop_event, 30000);
    report(SERVICE_STOPPED);
}


/*** Tester part of the test ***/

static SC_HANDLE hSC;

static SC_HANDLE
create_test_service(PCWSTR mode, DWORD type)
{
    WCHAR name[64];

    StringCchPrintfW(name, _countof(name), L"RosDead%ls%lu", mode, GetTickCount());
    return register_service_exW(hSC, L"ServiceDeadStart", name, mode, SERVICE_ALL_ACCESS, type,
                                SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE, NULL, NULL, NULL, NULL, NULL);
}

static BOOL
wait_state(SC_HANDLE service, DWORD state)
{
    SERVICE_STATUS status;
    int i;

    for (i = 0; i < 100; i++)
    {
        if (!QueryServiceStatus(service, &status))
            return FALSE;
        if (status.dwCurrentState == state)
            return TRUE;
        Sleep(50);
    }
    return FALSE;
}

/* A service that connects at once or after a while, twice. The start does not return before the connect: see Later above. */
static void
test_living_process(PCWSTR mode, DWORD least)
{
    SC_HANDLE service = create_test_service(mode, SERVICE_WIN32_OWN_PROCESS);
    SERVICE_STATUS status;
    DWORD start, time;
    BOOL ret;
    int i;

    if (!service)
        return;
    for (i = 0; i < 2; i++)
    {
        start = GetTickCount();
        ret = StartServiceW(service, 0, NULL);
        ok(ret, "%ls %d: StartService failed: %lu\n", mode, i, GetLastError());
        time = GetTickCount() - start;
        ok(time + 100 >= least, "%ls %d: the start took %lu ms\n", mode, i, time);
        if (!ret)
            break;
        ok(wait_state(service, SERVICE_RUNNING), "%ls %d: the service does not get to run\n", mode, i);
        ok(ControlService(service, SERVICE_CONTROL_STOP, &status), "%ls %d: ControlService: %lu\n", mode, i, GetLastError());
        ret = wait_state(service, SERVICE_STOPPED);
        ok(ret, "%ls %d: the service does not stop\n", mode, i);
        if (!ret)
            break;
    }
    ok(DeleteService(service), "%ls: DeleteService failed: %lu\n", mode, GetLastError());
    CloseServiceHandle(service);
}

/* The process ends without a connect, at once or after a while. FALSE: a start took the whole time limit. */
static BOOL
test_dead_process(PCWSTR mode, DWORD type)
{
    SC_HANDLE service = create_test_service(mode, type);
    SERVICE_STATUS_PROCESS status;
    DWORD start, time = 0, error, size;
    BOOL ret;
    int i;

    if (!service)
        return TRUE;
    winetest_push_context("type 0x%lx", type);
    for (i = 0; i < 2; i++)
    {
        start = GetTickCount();
        SetLastError(0xdeadbeef);
        ret = StartServiceW(service, 0, NULL);
        error = GetLastError();
        time = GetTickCount() - start;
        ok(!ret && error == ERROR_SERVICE_REQUEST_TIMEOUT, "%ls %d: StartService: %d, error %lu\n", mode, i, ret, error);
        ok(time < TIME_LIMIT, "%ls %d: the start took %lu ms\n", mode, i, time);

        ZeroMemory(&status, sizeof(status));
        ret = QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &size);
        ok(ret, "%ls %d: QueryServiceStatusEx failed: %lu\n", mode, i, GetLastError());
        ok(status.dwCurrentState == SERVICE_STOPPED, "%ls %d: state %lu\n", mode, i, status.dwCurrentState);
        ok(status.dwProcessId == 0, "%ls %d: process id %lu\n", mode, i, status.dwProcessId);
        if (type == SERVICE_WIN32_OWN_PROCESS)
        {
            ok(status.dwWin32ExitCode == ERROR_SUCCESS, "%ls %d: exit code %lu\n", mode, i, status.dwWin32ExitCode);
            ok(status.dwWaitHint == 2000, "%ls %d: wait hint %lu\n", mode, i, status.dwWaitHint);
        }

        /* One start that takes the whole time limit is enough */
        if (time >= TIME_LIMIT)
            break;
    }
    ok(DeleteService(service), "%ls: DeleteService failed: %lu\n", mode, GetLastError());
    CloseServiceHandle(service);
    winetest_pop_context();
    return time < TIME_LIMIT;
}

START_TEST(ServiceDeadStart)
{
    char **argv;
    int argc;

    /* Started as the service of the test: argv[2] is its name, argv[3] what it does */
    argc = winetest_get_mainargs(&argv);
    if (argc >= 4)
    {
        WCHAR name[100];
        SERVICE_TABLE_ENTRYW table[] = { { name, service_main }, { NULL, NULL } };

        if (!strcmp(argv[3], "AtOnce"))
            ExitProcess(0);
        if (strcmp(argv[3], "Plain"))
            Sleep(SLOW_START);
        if (!strcmp(argv[3], "Later"))
            ExitProcess(5);
        MultiByteToWideChar(CP_ACP, 0, argv[2], -1, name, _countof(name));
        StartServiceCtrlDispatcherW(table);
        return;
    }

    hSC = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!hSC)
    {
        skip("OpenSCManager failed: %lu\n", GetLastError());
        return;
    }
    if (test_dead_process(L"AtOnce", SERVICE_WIN32_OWN_PROCESS) &&
        test_dead_process(L"Later", SERVICE_WIN32_OWN_PROCESS) &&
        test_dead_process(L"AtOnce", SERVICE_WIN32_SHARE_PROCESS))
    {
        test_dead_process(L"Later", SERVICE_WIN32_SHARE_PROCESS);
    }
    test_living_process(L"Plain", 0);
    test_living_process(L"Slow", SLOW_START);
    CloseServiceHandle(hSC);
}
