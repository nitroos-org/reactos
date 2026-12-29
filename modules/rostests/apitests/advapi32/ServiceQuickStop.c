/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         A service that reports SERVICE_STOPPED as its first state, before the start control has been answered
 */

#include "precomp.h"

#include "svchlp.h"

/*
 * Public documentation, StartService: the call sets the current state of the service to SERVICE_START_PENDING. The state
 * after that is the one the service reports with SetServiceStatus: a service that reports SERVICE_STOPPED is stopped,
 * however early the report comes.
 * https://learn.microsoft.com/windows/win32/api/winsvc/nf-winsvc-startservicew
 * https://learn.microsoft.com/windows/win32/api/winsvc/nf-winsvc-setservicestatus
 */

#define QUICK_EXIT_CODE 77
#define QUICK_STARTS    6

/*** Service part of the test ***/

static char service_mode[16];
static HANDLE spin_event;
static volatile LONG spin_end;

static VOID WINAPI
service_handler(DWORD ctrl)
{
}

/* From the event on, keeps the processor from the threads of lower priority, for two seconds at most */
static DWORD WINAPI
spin_thread(PVOID param)
{
    DWORD start;

    WaitForSingleObject(spin_event, INFINITE);
    start = GetTickCount();
    while (!spin_end && GetTickCount() - start < 2000)
        ;
    return 0;
}

static void WINAPI
service_main(DWORD dwArgc, LPWSTR *lpszArgv)
{
    SERVICE_STATUS_HANDLE status_handle;
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS };

    if (spin_event)
        SetEvent(spin_event);

    status_handle = RegisterServiceCtrlHandlerW(lpszArgv[0], service_handler);
    if (!status_handle)
        return;

    status.dwCurrentState = SERVICE_STOPPED;
    status.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
    status.dwServiceSpecificExitCode = QUICK_EXIT_CODE;
    SetServiceStatus(status_handle, &status);

    spin_end = 1;
}

static BOOL
start_service_dispatcher(PCWSTR service_nameW)
{
    SERVICE_TABLE_ENTRYW servtbl[] =
    {
        { (PWSTR)service_nameW, service_main },
        { NULL, NULL }
    };

    if (!strncmp(service_mode, "early", 5))
    {
        WCHAR alive[80];

        /* Exists as long as this process, see wait_process_gone */
        StringCchPrintfW(alive, _countof(alive), L"Global\\%ls", service_nameW);
        CreateMutexW(NULL, FALSE, alive);

        /* This thread answers the start control after it has made the thread of the service. On one processor and with
           a lower priority than that thread it answers only when the state has been reported: the spinning thread has
           the processor while the thread of the service waits for its report. In the high class all of them, this one
           too, come before the threads of normal priority: a busy processor does not hold back the start. */
        HANDLE thread;

        SetProcessAffinityMask(GetCurrentProcess(), 1);
        SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
        spin_event = CreateEventW(NULL, TRUE, FALSE, NULL);
        thread = CreateThread(NULL, 0, spin_thread, NULL, 0, NULL);
        if (thread)
            CloseHandle(thread);
        SetThreadPriorityBoost(GetCurrentThread(), TRUE);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    }

    return StartServiceCtrlDispatcherW(servtbl);
}


/*** Tester part of the test ***/

static SC_HANDLE hSC;
static WCHAR test_suffix[32];

static SC_HANDLE
create_test_service(PWSTR name, SIZE_T cch, PCWSTR base, PCWSTR args, DWORD type)
{
    StringCchPrintfW(name, cch, L"RosQuick%ls%ls", base, test_suffix);
    return register_service_exW(hSC, L"ServiceQuickStop", name, args,
                                SERVICE_ALL_ACCESS, type, SERVICE_DEMAND_START,
                                SERVICE_ERROR_IGNORE, NULL, NULL, NULL, NULL, NULL);
}

/* Waits up to five seconds for the service to be stopped */
static BOOL
wait_stopped(SC_HANDLE service, SERVICE_STATUS_PROCESS *status)
{
    DWORD size;
    int i;

    for (i = 0; i < 100; i++)
    {
        ZeroMemory(status, sizeof(*status));
        if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (BYTE *)status, sizeof(*status), &size))
            return FALSE;
        if (status->dwCurrentState == SERVICE_STOPPED)
            return TRUE;
        Sleep(50);
    }
    return FALSE;
}

/* Waits up to five seconds for the end of the process of an "early" service. A service that shares its process and is
   started before that is started in the process that runs already, which is not what the test is about. */
static BOOL
wait_process_gone(PCWSTR name)
{
    WCHAR alive[80];
    HANDLE mutex;
    int i;

    StringCchPrintfW(alive, _countof(alive), L"Global\\%ls", name);
    for (i = 0; i < 100; i++)
    {
        mutex = OpenMutexW(SYNCHRONIZE, FALSE, alive);
        if (!mutex)
            return GetLastError() == ERROR_FILE_NOT_FOUND;
        CloseHandle(mutex);
        Sleep(50);
    }
    return FALSE;
}

/* Deletes the service; its record is gone soon after the last handle is closed */
static void
delete_and_check(SC_HANDLE service, PCWSTR name)
{
    SC_HANDLE again;
    DWORD error = ERROR_SUCCESS;
    BOOL ret;
    int i;

    ret = DeleteService(service);
    ok(ret, "DeleteService failed: %lu\n", GetLastError());
    CloseServiceHandle(service);

    for (i = 0; i < 100; i++)
    {
        again = OpenServiceW(hSC, name, SERVICE_QUERY_STATUS);
        if (!again)
        {
            error = GetLastError();
            break;
        }
        CloseServiceHandle(again);
        Sleep(50);
    }
    ok(error == ERROR_SERVICE_DOES_NOT_EXIST, "%ls: opened after the delete, error %lu\n", name, error);
}

/* Returns FALSE when a start failed: it can have taken the whole time limit of a start, and the next one would again */
static BOOL
test_quick_stop(PCWSTR mode, DWORD type)
{
    BOOL started = TRUE;
    SERVICE_STATUS_PROCESS status;
    SC_HANDLE service;
    HANDLE process;
    WCHAR name[64];
    BOOL ret;
    int i;

    service = create_test_service(name, _countof(name), mode, mode, type);
    if (!service)
        return TRUE;

    for (i = 0; i < QUICK_STARTS; i++)
    {
        started = StartServiceW(service, 0, NULL);
        ok(started, "%ls %d: StartService failed: %lu\n", mode, i, GetLastError());
        if (!started)
            break;

        ret = wait_stopped(service, &status);
        ok(ret, "%ls %d: state %lu, expected stopped\n", mode, i, status.dwCurrentState);
        ok(status.dwWin32ExitCode == ERROR_SERVICE_SPECIFIC_ERROR, "%ls %d: exit code %lu\n", mode, i, status.dwWin32ExitCode);
        ok(status.dwServiceSpecificExitCode == QUICK_EXIT_CODE, "%ls %d: specific exit code %lu\n",
           mode, i, status.dwServiceSpecificExitCode);
        ok(status.dwControlsAccepted == 0, "%ls %d: controls accepted 0x%lx\n", mode, i, status.dwControlsAccepted);
        if (!ret)
        {
            /* Do not leave the process behind */
            process = OpenProcess(PROCESS_TERMINATE, FALSE, status.dwProcessId);
            if (process)
            {
                TerminateProcess(process, 1);
                CloseHandle(process);
            }
            wait_stopped(service, &status);
            break;
        }
        if (type == SERVICE_WIN32_SHARE_PROCESS)
        {
            ret = wait_process_gone(name);
            ok(ret, "%ls %d: the process does not end: %lu\n", mode, i, GetLastError());
            if (!ret)
                break;
        }
    }

    delete_and_check(service, name);
    return started;
}

/* The process of the service does not have the service in its table: the start fails, and the service is stopped */
static void
test_failed_start(void)
{
    SERVICE_STATUS_PROCESS status;
    SC_HANDLE service;
    WCHAR name[64];
    DWORD error, size;
    BOOL ret;
    int i;

    service = create_test_service(name, _countof(name), L"Other", L"other", SERVICE_WIN32_SHARE_PROCESS);
    if (!service)
        return;

    for (i = 0; i < 2; i++)
    {
        SetLastError(0xdeadbeef);
        ret = StartServiceW(service, 0, NULL);
        error = GetLastError();
        ok(!ret && error == ERROR_SERVICE_NOT_IN_EXE, "%d: StartService: %d, error %lu\n", i, ret, error);
        if (ret || error != ERROR_SERVICE_NOT_IN_EXE)
            break;

        ZeroMemory(&status, sizeof(status));
        ret = QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &size);
        ok(ret, "QueryServiceStatusEx failed: %lu\n", GetLastError());
        ok(status.dwCurrentState == SERVICE_STOPPED, "%d: state %lu\n", i, status.dwCurrentState);
        ok(status.dwProcessId == 0, "%d: process id %lu\n", i, status.dwProcessId);
    }

    delete_and_check(service, name);
}

START_TEST(ServiceQuickStop)
{
    SYSTEM_INFO info;
    BOOL started = TRUE;
    int argc;
    char **argv;

    /* Started as the service of the test: argv[2] is its name, argv[3] what it does */
    argc = winetest_get_mainargs(&argv);
    if (argc >= 4)
    {
        WCHAR nameW[100];

        StringCchCopyA(service_mode, sizeof(service_mode), argv[3]);
        MultiByteToWideChar(CP_ACP, 0, argv[2], -1, nameW, _countof(nameW));
        start_service_dispatcher(!strcmp(service_mode, "other") ? L"RosQuickNobody" : nameW);
        return;
    }

    hSC = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!hSC)
    {
        skip("OpenSCManager failed: %lu\n", GetLastError());
        return;
    }

    StringCchPrintfW(test_suffix, _countof(test_suffix), L"%lu", GetTickCount());

    /* On one processor the service process keeps services.exe from taking its report before the start is answered */
    GetSystemInfo(&info);
    if (info.dwNumberOfProcessors > 1)
    {
        started = test_quick_stop(L"early", SERVICE_WIN32_OWN_PROCESS) &&
                  test_quick_stop(L"early-share", SERVICE_WIN32_SHARE_PROCESS);
    }
    else
        skip("The early report needs two processors\n");
    if (started && test_quick_stop(L"plain", SERVICE_WIN32_OWN_PROCESS))
        test_failed_start();
    else
        skip("A service does not start\n");

    CloseServiceHandle(hSC);
}
