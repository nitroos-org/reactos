/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         What the service calls return while a service is being started and has not reported a state
 */

#include "precomp.h"

#include "svchlp.h"

/* The expected values are those of Windows 10 (19045), the same for a 32-bit and a 64-bit caller */

#define HOLD_TIME 10000 /* ms the service waits for the test at most */

static WCHAR test_suffix[32];

static HANDLE
open_event(PCWSTR what, PCWSTR suffix)
{
    WCHAR name[80];

    StringCchPrintfW(name, _countof(name), L"Global\\RosPending%ls%ls", what, suffix);
    return CreateEventW(NULL, TRUE, FALSE, name);
}

/*** Service part of the test ***/

static char service_mode[16];
static WCHAR service_suffix[32];
static HANDLE stop_event;

/* Tells the test that the service is where it is to be looked at, and waits until the test has done so */
static void
hold(void)
{
    HANDLE ready = open_event(L"Ready", service_suffix);
    HANDLE go = open_event(L"Go", service_suffix);

    SetEvent(ready);
    WaitForSingleObject(go, HOLD_TIME);
    CloseHandle(ready);
    CloseHandle(go);
}

static VOID WINAPI
service_handler(DWORD ctrl)
{
    if (ctrl == SERVICE_CONTROL_STOP)
        SetEvent(stop_event);
}

static void WINAPI
service_main(DWORD dwArgc, LPWSTR *lpszArgv)
{
    SERVICE_STATUS_HANDLE status_handle;
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS };

    stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    status_handle = RegisterServiceCtrlHandlerW(lpszArgv[0], service_handler);
    if (!status_handle)
        return;

    if (!strcmp(service_mode, "report"))
        hold();

    status.dwCurrentState = SERVICE_RUNNING;
    status.dwControlsAccepted = SERVICE_ACCEPT_STOP;
    SetServiceStatus(status_handle, &status);

    WaitForSingleObject(stop_event, 60000);

    /* The accepted controls stay in the report; a stopped service is shown without them */
    status.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(status_handle, &status);
}

static void
start_service_dispatcher(PWSTR service_nameW)
{
    SERVICE_TABLE_ENTRYW servtbl[] =
    {
        { service_nameW, service_main },
        { NULL, NULL }
    };

    if (!strcmp(service_mode, "connect"))
        hold();

    StartServiceCtrlDispatcherW(servtbl);
}


/*** Tester part of the test ***/

static SC_HANDLE hSC;

static SC_HANDLE
create_test_service(PWSTR name, SIZE_T cch, PCWSTR mode, PCWSTR depends)
{
    WCHAR args[80];

    StringCchPrintfW(name, cch, L"RosPending%ls%ls", mode, test_suffix);
    StringCchPrintfW(args, _countof(args), L"%ls %ls", mode, test_suffix);
    return register_service_exW(hSC, L"ServiceStartPending", name, args,
                                SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                                SERVICE_ERROR_IGNORE, NULL, NULL, depends, NULL, NULL);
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

static DWORD WINAPI
start_thread(PVOID name)
{
    /* The calls on one handle run one after the other: every start has a handle of its own */
    SC_HANDLE service = OpenServiceW(hSC, name, SERVICE_START);
    DWORD error;

    if (!service)
        return GetLastError();
    error = StartServiceW(service, 0, NULL) ? ERROR_SUCCESS : GetLastError();
    CloseServiceHandle(service);
    return error;
}

/* The state of the service in the list of the active or of the inactive services, 0 if it is not there */
static DWORD
state_in_list(PCWSTR name, DWORD which, PDWORD process_id)
{
    ENUM_SERVICE_STATUS_PROCESSW *list;
    DWORD size = 0, count = 0, resume = 0, state = 0, i;

    EnumServicesStatusExW(hSC, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, which, NULL, 0, &size, &count, &resume, NULL);
    size += 4096;
    list = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
    if (!list)
        return 0;
    resume = 0;
    if (EnumServicesStatusExW(hSC, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, which, (LPBYTE)list, size, &size, &count, &resume, NULL))
    {
        for (i = 0; i < count; i++)
        {
            if (!_wcsicmp(list[i].lpServiceName, name))
            {
                state = list[i].ServiceStatusProcess.dwCurrentState;
                *process_id = list[i].ServiceStatusProcess.dwProcessId;
            }
        }
    }
    else
    {
        ok(0, "EnumServicesStatusEx failed: %lu\n", GetLastError());
    }
    HeapFree(GetProcessHeap(), 0, list);
    return state;
}

static void
check_status(PCWSTR mode, SC_HANDLE service, DWORD state, BOOL process, DWORD hint)
{
    SERVICE_STATUS_PROCESS status;
    DWORD size;
    BOOL ret;

    ZeroMemory(&status, sizeof(status));
    ret = QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &size);
    ok(ret, "%ls: QueryServiceStatusEx failed: %lu\n", mode, GetLastError());
    ok(status.dwCurrentState == state, "%ls: state %lu, expected %lu\n", mode, status.dwCurrentState, state);
    ok((status.dwProcessId != 0) == process, "%ls: process id %lu\n", mode, status.dwProcessId);
    ok(status.dwControlsAccepted == 0, "%ls: controls accepted 0x%lx\n", mode, status.dwControlsAccepted);
    ok(status.dwWin32ExitCode == (state == SERVICE_STOPPED ? ERROR_SERVICE_NEVER_STARTED : ERROR_SUCCESS),
       "%ls: exit code %lu\n", mode, status.dwWin32ExitCode);
    ok(status.dwCheckPoint == 0, "%ls: checkpoint %lu\n", mode, status.dwCheckPoint);
    ok(status.dwWaitHint == hint, "%ls: wait hint %lu, expected %lu\n", mode, status.dwWaitHint, hint);
}

static void
check_control(PCWSTR mode, SC_HANDLE service, DWORD control, DWORD expected, DWORD state)
{
    SERVICE_STATUS status;
    DWORD error;

    ZeroMemory(&status, sizeof(status));
    error = ControlService(service, control, &status) ? ERROR_SUCCESS : GetLastError();
    ok(error == expected, "%ls: control %lu: error %lu, expected %lu\n", mode, control, error, expected);
    ok(status.dwCurrentState == state, "%ls: control %lu: state %lu, expected %lu\n", mode, control, status.dwCurrentState, state);
}

/* Returns FALSE when the service did not get where it was to go: every wait has ended then, but the rest is worth nothing */
static BOOL
test_held(PCWSTR mode, SC_HANDLE needed, PCWSTR needed_name)
{
    BOOL connected = !wcscmp(mode, L"report");
    ENUM_SERVICE_STATUSW dependents[8];
    SERVICE_STATUS status;
    DWORD state, process_id, size, count, error;
    SC_HANDLE service;
    HANDLE ready, go, thread;
    WCHAR name[80], depends[80];
    BOOL ret, done = FALSE;

    ready = open_event(L"Ready", test_suffix);
    go = open_event(L"Go", test_suffix);
    ResetEvent(ready);
    ResetEvent(go);

    ZeroMemory(depends, sizeof(depends));
    StringCchCopyW(depends, _countof(depends) - 1, needed_name);
    service = create_test_service(name, _countof(name), mode, depends);
    if (!service)
        goto done;

    check_status(mode, service, SERVICE_STOPPED, FALSE, 0);

    thread = CreateThread(NULL, 0, start_thread, name, 0, NULL);
    error = WaitForSingleObject(ready, HOLD_TIME);
    ok(error == WAIT_OBJECT_0, "%ls: the service does not run: %lu\n", mode, error);
    if (error != WAIT_OBJECT_0)
    {
        SetEvent(go);
        CloseHandle(thread);
        goto delete;
    }

    /* StartService returns when the service main has been called, not before the process has connected */
    error = WaitForSingleObject(thread, connected ? 5000 : 0);
    ok(error == (connected ? WAIT_OBJECT_0 : WAIT_TIMEOUT), "%ls: StartService: wait %lu\n", mode, error);

    check_status(mode, service, SERVICE_START_PENDING, connected, 2000);

    ret = QueryServiceStatus(service, &status);
    ok(ret && status.dwCurrentState == SERVICE_START_PENDING, "%ls: QueryServiceStatus: %d, state %lu\n",
       mode, ret, status.dwCurrentState);

    process_id = 0;
    state = state_in_list(name, SERVICE_ACTIVE, &process_id);
    ok(state == SERVICE_START_PENDING, "%ls: state %lu in the active list\n", mode, state);
    ok((process_id != 0) == connected, "%ls: process id %lu in the active list\n", mode, process_id);
    state = state_in_list(name, SERVICE_INACTIVE, &process_id);
    ok(state == 0, "%ls: state %lu in the inactive list\n", mode, state);

    count = 0;
    ret = EnumDependentServicesW(needed, SERVICE_ACTIVE, dependents, sizeof(dependents), &size, &count);
    ok(ret && count == 1, "%ls: active dependents: %d, count %lu\n", mode, ret, count);
    if (ret && count == 1)
        ok(dependents[0].ServiceStatus.dwCurrentState == SERVICE_START_PENDING, "%ls: state %lu of the dependent\n",
           mode, dependents[0].ServiceStatus.dwCurrentState);

    count = 0;
    ret = EnumDependentServicesW(needed, SERVICE_INACTIVE, dependents, sizeof(dependents), &size, &count);
    ok(ret && count == 0, "%ls: inactive dependents: %d, count %lu\n", mode, ret, count);

    check_control(mode, service, SERVICE_CONTROL_INTERROGATE, connected ? ERROR_SUCCESS : ERROR_SERVICE_NOT_ACTIVE,
                  SERVICE_START_PENDING);
    check_control(mode, service, SERVICE_CONTROL_STOP, connected ? ERROR_INVALID_SERVICE_CONTROL : ERROR_SERVICE_NOT_ACTIVE,
                  SERVICE_START_PENDING);
    check_control(mode, needed, SERVICE_CONTROL_STOP, ERROR_DEPENDENT_SERVICES_RUNNING, SERVICE_RUNNING);

    /* A second start does not wait for the first */
    error = start_thread(name);
    ok(error == ERROR_SERVICE_ALREADY_RUNNING, "%ls: second StartService: error %lu\n", mode, error);
    ret = QueryServiceStatus(service, &status);
    ok(ret && status.dwCurrentState == SERVICE_START_PENDING, "%ls: after the second StartService: %d, state %lu\n",
       mode, ret, status.dwCurrentState);

    SetEvent(go);
    error = WaitForSingleObject(thread, 10000);
    ok(error == WAIT_OBJECT_0, "%ls: StartService does not return: %lu\n", mode, error);
    if (error != WAIT_OBJECT_0)
    {
        CloseHandle(thread);
        goto delete;
    }
    error = 0xdeadbeef;
    GetExitCodeThread(thread, &error);
    ok(error == ERROR_SUCCESS, "%ls: StartService failed: %lu\n", mode, error);
    CloseHandle(thread);

    ok(wait_state(service, SERVICE_RUNNING), "%ls: the service does not get to run\n", mode);
    ControlService(service, SERVICE_CONTROL_STOP, &status);
    done = wait_state(service, SERVICE_STOPPED);
    ok(done, "%ls: the service does not stop\n", mode);
    ret = QueryServiceStatus(service, &status);
    ok(ret && status.dwControlsAccepted == 0, "%ls: stopped: %d, controls accepted 0x%lx\n", mode, ret, status.dwControlsAccepted);

delete:
    ok(DeleteService(service), "DeleteService failed: %lu\n", GetLastError());
    CloseServiceHandle(service);
done:
    CloseHandle(ready);
    CloseHandle(go);
    return done;
}

START_TEST(ServiceStartPending)
{
    int argc;
    char **argv;
    SC_HANDLE needed;
    SERVICE_STATUS status;
    WCHAR name[80];
    BOOL ret;

    /* Started as the service of the test: argv[2] is its name, argv[3] what it does, argv[4] belongs to the event names */
    argc = winetest_get_mainargs(&argv);
    if (argc >= 5)
    {
        WCHAR nameW[100];

        StringCchCopyA(service_mode, sizeof(service_mode), argv[3]);
        MultiByteToWideChar(CP_ACP, 0, argv[2], -1, nameW, _countof(nameW));
        MultiByteToWideChar(CP_ACP, 0, argv[4], -1, service_suffix, _countof(service_suffix));
        start_service_dispatcher(nameW);
        return;
    }

    hSC = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!hSC)
    {
        skip("OpenSCManager failed: %lu\n", GetLastError());
        return;
    }

    StringCchPrintfW(test_suffix, _countof(test_suffix), L"%lu", GetTickCount());

    /* The service the others depend on */
    needed = create_test_service(name, _countof(name), L"needed", NULL);
    if (needed)
    {
        ok(StartServiceW(needed, 0, NULL), "StartService failed: %lu\n", GetLastError());
        ret = wait_state(needed, SERVICE_RUNNING);
        ok(ret, "The needed service does not run\n");

        if (ret && test_held(L"connect", needed, name))
            test_held(L"report", needed, name);

        ControlService(needed, SERVICE_CONTROL_STOP, &status);
        ok(wait_state(needed, SERVICE_STOPPED), "The needed service does not stop\n");
        ok(DeleteService(needed), "DeleteService failed: %lu\n", GetLastError());
        CloseServiceHandle(needed);
    }

    CloseServiceHandle(hSC);
}
