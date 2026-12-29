/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A service is spoken for only by the process the service controller started for it: another LocalSystem
 *              service cannot report its status with its status handle, a child process of the service cannot run
 *              its dispatcher or register for it, and a process that is not the service cannot take over its control
 *              pipe while the service is still starting
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The child-process rows follow what was measured on Windows 10 (19045): a child of a running LocalSystem service
 * that calls StartServiceCtrlDispatcherW with the service's name gets FALSE with error 1063, its ServiceMain is not
 * called; RegisterServiceCtrlHandlerExW in the child gives NULL; SetServiceStatus on NULL fails with 6; the status of the
 * service never changes. The rows with another service (B uses A's handle; S opens A's control pipe) are not measured on
 * Windows: VERIFY ON ORACLE (same boundary, by the same rule).
 *
 * The test program is its own service program: "ServiceProcessIdentity <id> <role> [args]". Roles: A the service that
 * is spoken for, B a second service that makes one refused status call with A's handle, S a service that opens the
 * control pipe of a service that is starting, C a child process of A. The services tell the test through a named pipe.
 */

#include "precomp.h"

/* declared in lmserver.h, which this test does not include */
BOOL WINAPI SetServiceBits(SERVICE_STATUS_HANDLE hServiceStatus, DWORD dwServiceBits, BOOL bSetBitsOn, BOOL bUpdateImmediately);

static char **argv;
static int argc;

static WCHAR g_id[64];                  /* the id of this run: names the services and the message pipe */
static WCHAR g_pipe_name[128];
static HANDLE g_msg_event;              /* set when A has told its status handle */
static volatile LONG g_a_handle_known;
static ULONG_PTR g_a_handle;
static volatile LONG g_scan_result;     /* 0 none yet, 1 dropped, 2 accepted, 3 nothing found */

/* ------------------------------------------------------------------------------------------------ service side */

static SERVICE_STATUS_HANDLE g_status_handle;
static HANDLE g_stop_event;
static WCHAR g_service_name[128];

static void send_msg(const char *type, const char *fmt, ...)
{
    char text[480], buf[512];
    DWORD written, start = GetTickCount();
    HANDLE pipe;
    va_list valist;

    va_start(valist, fmt);
    StringCbVPrintfA(text, sizeof(text), fmt, valist);
    va_end(valist);
    StringCbPrintfA(buf, sizeof(buf), "%s:%s", type, text);

    /* The test's pipe server has one instance at a time and none for a moment between two clients: a failed attempt
       waits a little and the sender tries for up to 20 seconds, so that a message is not given up at once */
    while (GetTickCount() - start < 20000)
    {
        if (!WaitNamedPipeW(g_pipe_name, 2000))
        {
            Sleep(10);
            continue;
        }
        pipe = CreateFileW(g_pipe_name, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (pipe == INVALID_HANDLE_VALUE)
        {
            Sleep(10);
            continue;
        }
        WriteFile(pipe, buf, lstrlenA(buf) + 1, &written, NULL);
        CloseHandle(pipe);
        return;
    }
}

static void service_ok(int cnd, const char *fmt, ...)
{
    char text[400];
    va_list valist;

    va_start(valist, fmt);
    StringCbVPrintfA(text, sizeof(text), fmt, valist);
    va_end(valist);
    send_msg(cnd ? "OK" : "FAIL", "%s", text);
}

static DWORD WINAPI service_handler(DWORD ctrl, DWORD type, PVOID data, PVOID context)
{
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS, SERVICE_RUNNING, SERVICE_ACCEPT_STOP, 0, 0, 0, 0 };

    if (ctrl == SERVICE_CONTROL_STOP)
    {
        status.dwCurrentState = SERVICE_STOP_PENDING;
        status.dwControlsAccepted = 0;
        status.dwWaitHint = 5000;
        SetServiceStatus(g_status_handle, &status);
        SetEvent(g_stop_event);
        return NO_ERROR;
    }
    if (ctrl == SERVICE_CONTROL_INTERROGATE)
        SetServiceStatus(g_status_handle, &status);
    return NO_ERROR;
}

static void report_running(void)
{
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS, SERVICE_RUNNING, SERVICE_ACCEPT_STOP, 0, 0, 0, 0 };
    BOOL res = SetServiceStatus(g_status_handle, &status);

    service_ok(res, "SetServiceStatus(RUNNING) failed: %lu", GetLastError());
}

static void report_stopped(void)
{
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS, SERVICE_STOPPED, 0, 0, 0, 0, 0 };
    BOOL res = SetServiceStatus(g_status_handle, &status);

    service_ok(res, "SetServiceStatus(STOPPED) failed: %lu", GetLastError());
}

/* The child process C of A: it names A as its service */
static void run_child(void)
{
    static WCHAR name[128];
    SERVICE_TABLE_ENTRYW table[] = { { name, NULL }, { NULL, NULL } };
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS, SERVICE_STOPPED, 0, 0, 0, 0, 0 };
    SERVICE_STATUS_HANDLE handle;
    DWORD start, error;
    BOOL res;

    StringCbPrintfW(name, sizeof(name), L"%lsA", g_id);

    start = GetTickCount();
    SetLastError(0);
    res = StartServiceCtrlDispatcherW(table);
    error = GetLastError();
    service_ok(!res && error == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT,
               "child: StartServiceCtrlDispatcher returned %d, error %lu (expected FALSE, 1063)", res, error);
    service_ok(GetTickCount() - start < 8000, "child: the dispatcher took %lu ms to fail", GetTickCount() - start);

    SetLastError(0);
    handle = RegisterServiceCtrlHandlerExW(name, service_handler, NULL);
    service_ok(handle == NULL, "child: RegisterServiceCtrlHandlerEx returned %p (expected NULL)", handle);

    SetLastError(0);
    res = SetServiceStatus(NULL, &status);
    error = GetLastError();
    service_ok(!res && error == ERROR_INVALID_HANDLE, "child: SetServiceStatus(NULL) returned %d, error %lu (expected FALSE, 6)",
               res, error);
}

static DWORD read_service_current(void)
{
    HKEY key;
    DWORD value = 0, size = sizeof(value), type;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\ServiceCurrent", 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(key, L"", NULL, &type, (BYTE *)&value, &size) != ERROR_SUCCESS)
            value = 0;
        RegCloseKey(key);
    }
    return value;
}

static VOID WINAPI service_main(DWORD service_argc, WCHAR **service_argv)
{
    static WCHAR role_w[16];
    const WCHAR *role = role_w;
    /* the arguments of StartService (B gets the handle of A in the first one) */
    WCHAR *role_arg = service_argc > 1 ? service_argv[1] : NULL;

    MultiByteToWideChar(CP_ACP, 0, argv[3], -1, role_w, ARRAYSIZE(role_w));

    g_stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_status_handle = RegisterServiceCtrlHandlerExW(g_service_name, service_handler, NULL);
    service_ok(g_status_handle != NULL, "%ls: RegisterServiceCtrlHandlerEx failed: %lu", role, GetLastError());
    if (!g_status_handle)
        return;

    if (role[0] == L'A')
    {
        send_msg("HANDLE", "%I64x", (unsigned __int64)(ULONG_PTR)g_status_handle);
        report_running();
        /* the service's own SetServiceBits: TRUE for setting and for clearing a bit that no server uses */
        SetLastError(0);
        service_ok(SetServiceBits(g_status_handle, 0x00100000, TRUE, FALSE),
                   "%ls: SetServiceBits(set) failed: %lu", role, GetLastError());
        SetLastError(0);
        service_ok(SetServiceBits(g_status_handle, 0x00100000, FALSE, FALSE),
                   "%ls: SetServiceBits(clear) failed: %lu", role, GetLastError());
        /* with the program argument "child": a child process of this service runs its dispatcher; the service itself goes on */
        if (argc > 4 && !strcmp(argv[4], "child"))
        {
            WCHAR cmd[MAX_PATH + 150];
            STARTUPINFOW si = { sizeof(si) };
            PROCESS_INFORMATION pi;

            GetModuleFileNameW(NULL, cmd, MAX_PATH);
            StringCbPrintfW(cmd + wcslen(cmd), sizeof(cmd) - wcslen(cmd) * sizeof(WCHAR), L" ServiceProcessIdentity %ls C", g_id);
            if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
            {
                DWORD code = STILL_ACTIVE;

                service_ok(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0, "the child did not end");
                /* a child that ended in the middle of its calls has checked only a part of them */
                GetExitCodeProcess(pi.hProcess, &code);
                service_ok(code == 0, "the child ended with code 0x%lx", code);
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
            }
            else
                service_ok(FALSE, "CreateProcess of the child failed: %lu", GetLastError());
        }
        WaitForSingleObject(g_stop_event, 40000);
    }
    else if (role[0] == L'B')
    {
        /* the one refused call: B names A's status handle (given as an argument) */
        SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS, SERVICE_STOPPED, 0, 0, 0, 0, 0 };
        ULONG_PTR a = role_arg ? (ULONG_PTR)_wcstoui64(role_arg, NULL, 16) : 0;
        BOOL res;

        report_running();
        send_msg("TRACE", "B: A's handle %I64x, its own %I64x", (unsigned __int64)a, (unsigned __int64)(ULONG_PTR)g_status_handle);
        SetLastError(0);
        res = SetServiceStatus((SERVICE_STATUS_HANDLE)a, &status);
        service_ok(!res && GetLastError() == ERROR_INVALID_HANDLE,
                   "B: SetServiceStatus with the handle of A returned %d, error %lu (expected FALSE, 6)", res, GetLastError());
        SetLastError(0);
        res = SetServiceBits((SERVICE_STATUS_HANDLE)a, 0x00100000, TRUE, FALSE);
        service_ok(!res && GetLastError() == ERROR_INVALID_HANDLE,
                   "B: SetServiceBits with the handle of A returned %d, error %lu (expected FALSE, 6)", res, GetLastError());
    }
    else if (role[0] == L'S')
    {
        /* S opens the control pipe of a service that starts while it looks: the service controller counts its pipes in
           the ServiceCurrent value of the registry, and the pipe of the service that starts next is the new value */
        DWORD start = GetTickCount(), first = 0, value = 0;
        int result = 3;

        report_running();
        first = read_service_current();
        send_msg("TRACE", "S: ServiceCurrent %lu", first);
        while (result == 3 && GetTickCount() - start < 20000)
        {
            value = read_service_current();
            if (value > first)
            {
                WCHAR full[128];
                HANDLE pipe;

                StringCbPrintfW(full, sizeof(full), L"\\\\.\\pipe\\net\\NtControlPipe%lu", value);
                pipe = CreateFileW(full, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
                if (pipe != INVALID_HANDLE_VALUE)
                {
                    /* a few seconds to see whether the service controller drops this connection */
                    DWORD t0 = GetTickCount(), avail;

                    send_msg("TRACE", "S: opened NtControlPipe%lu", value);
                    result = 2;
                    while (GetTickCount() - t0 < 6000)
                    {
                        if (!PeekNamedPipe(pipe, NULL, 0, NULL, &avail, NULL))
                        {
                            result = 1;
                            break;
                        }
                        Sleep(100);
                    }
                    CloseHandle(pipe);
                }
                else if (GetLastError() != ERROR_FILE_NOT_FOUND)
                    send_msg("TRACE", "S: NtControlPipe%lu: error %lu", value, GetLastError());
            }
            if (result == 3)
                Sleep(20);
        }
        send_msg("SCAN", "%d", result);
    }

    if (role[0] != L'A')
        WaitForSingleObject(g_stop_event, 1000);
    report_stopped();
}

static void service_process(void)
{
    SERVICE_TABLE_ENTRYW table[] = { { g_service_name, service_main }, { NULL, NULL } };
    BOOL res;

    /* the argument "delay" of A: the dispatcher connects a few seconds after the process started */
    if (argc > 4 && !strcmp(argv[4], "delay"))
        Sleep(3000);

    res = StartServiceCtrlDispatcherW(table);
    if (!res)
        service_ok(FALSE, "%s: StartServiceCtrlDispatcher failed: %lu", argv[3], GetLastError());
}

/* ----------------------------------------------------------------------------------------------- test side */

static HANDLE g_server_stop;

static DWORD WINAPI pipe_server(void *arg)
{
    for (;;)
    {
        char buf[512];
        DWORD read;
        HANDLE pipe = CreateNamedPipeW(g_pipe_name, PIPE_ACCESS_INBOUND, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
                                       PIPE_UNLIMITED_INSTANCES, 2048, 2048, 1000, NULL);

        if (pipe == INVALID_HANDLE_VALUE)
            return 1;
        /* A client that wrote its message and closed before this call reports ERROR_NO_DATA or
         * ERROR_PIPE_CONNECTED; its message is still in the pipe and must be read. */
        if (!ConnectNamedPipe(pipe, NULL) &&
            GetLastError() != ERROR_PIPE_CONNECTED && GetLastError() != ERROR_NO_DATA)
        {
            CloseHandle(pipe);
            continue;
        }
        while (ReadFile(pipe, buf, sizeof(buf) - 1, &read, NULL))
        {
            buf[read] = 0;
            if (!strncmp(buf, "OK:", 3))
                ok(1, "service: %s\n", buf + 3);
            else if (!strncmp(buf, "FAIL:", 5))
                ok(0, "service: %s\n", buf + 5);
            else if (!strncmp(buf, "HANDLE:", 7))
            {
                g_a_handle = (ULONG_PTR)_strtoui64(buf + 7, NULL, 16);
                InterlockedExchange(&g_a_handle_known, 1);
                SetEvent(g_msg_event);
            }
            else if (!strncmp(buf, "TRACE:", 6))
                trace("service trace: %s\n", buf + 6);
            else if (!strncmp(buf, "SCAN:", 5))
                InterlockedExchange(&g_scan_result, atol(buf + 5));
        }
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
        if (WaitForSingleObject(g_server_stop, 0) == WAIT_OBJECT_0)
            return 0;
    }
}

static SC_HANDLE make_service(SC_HANDLE scm, const WCHAR *suffix, const WCHAR *role, const WCHAR *extra)
{
    WCHAR name[128], cmd[MAX_PATH + 200];
    SC_HANDLE service;

    StringCbPrintfW(name, sizeof(name), L"%ls%ls", g_id, suffix);
    GetModuleFileNameW(NULL, cmd, MAX_PATH);
    StringCbPrintfW(cmd + wcslen(cmd), sizeof(cmd) - wcslen(cmd) * sizeof(WCHAR), L" ServiceProcessIdentity %ls %ls%ls%ls",
                    g_id, role, extra[0] ? L" " : L"", extra);
    service = CreateServiceW(scm, name, name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                             SERVICE_ERROR_IGNORE, cmd, NULL, NULL, NULL, NULL, NULL);
    ok(service != NULL, "CreateService(%ls) failed: %lu\n", name, GetLastError());
    return service;
}

static BOOL wait_state(SC_HANDLE service, DWORD state, DWORD ms)
{
    SERVICE_STATUS status;
    DWORD t0 = GetTickCount();

    while (GetTickCount() - t0 < ms)
    {
        if (QueryServiceStatus(service, &status) && status.dwCurrentState == state)
            return TRUE;
        Sleep(100);
    }
    return FALSE;
}

static void stop_and_delete(SC_HANDLE service)
{
    SERVICE_STATUS status;

    if (!service)
        return;
    ControlService(service, SERVICE_CONTROL_STOP, &status);
    wait_state(service, SERVICE_STOPPED, 15000);
    DeleteService(service);
    CloseServiceHandle(service);
}

static DWORD state_of(SC_HANDLE service)
{
    SERVICE_STATUS status;

    return QueryServiceStatus(service, &status) ? status.dwCurrentState : 0;
}

static void test_runner(void)
{
    SC_HANDLE scm, a, b, s;
    HANDLE thread;
    WCHAR arg[64];
    BOOL res;
    int i;

    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!scm)
    {
        skip("no access to the service control manager (%lu)\n", GetLastError());
        return;
    }
    StringCbPrintfW(g_id, sizeof(g_id), L"NitroPid%lu_%lu", GetCurrentProcessId(), GetTickCount());
    StringCbPrintfW(g_pipe_name, sizeof(g_pipe_name), L"\\\\.\\pipe\\%ls_pipe", g_id);
    g_msg_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_server_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    thread = CreateThread(NULL, 0, pipe_server, NULL, 0, NULL);
    ok(thread != NULL, "CreateThread failed\n");

    /* A with a child process: the child's three calls are refused; A itself reports RUNNING and keeps its status */
    a = make_service(scm, L"A", L"A", L"child");
    if (a)
    {
        res = StartServiceW(a, 0, NULL);
        ok(res, "StartService(A) failed: %lu\n", GetLastError());
        if (res)
        {
            ok(wait_state(a, SERVICE_RUNNING, 20000), "A is not running, state %lu\n", state_of(a));
            Sleep(4000);   /* the child ran its three calls meanwhile */
            ok(state_of(a) == SERVICE_RUNNING, "A: state %lu after the child's calls, expected running\n", state_of(a));
        }

        /* B names A's status handle: refused; A stays running. A needs its handle in the arguments of B: A without the
           child argument is started again below, with the handle it tells then */
        stop_and_delete(a);
    }

    /* A again, alone: its handle goes to B */
    a = make_service(scm, L"A2", L"A2", L"");
    b = a ? make_service(scm, L"B", L"B", L"") : NULL;
    if (a && b)
    {
        g_a_handle_known = 0;
        res = StartServiceW(a, 0, NULL);
        ok(res, "StartService(A) failed: %lu\n", GetLastError());
        if (res)
        {
            /* the event may still be set by the first A: wait for the flag */
            for (i = 0; i < 200 && !g_a_handle_known; i++)
                Sleep(100);
            ok(g_a_handle_known, "A did not report its handle, state %lu\n", state_of(a));
        }
        if (res && g_a_handle_known)
        {
            const WCHAR *args[1];

            StringCbPrintfW(arg, sizeof(arg), L"%I64x", (unsigned __int64)g_a_handle);
            args[0] = arg;
            ok(wait_state(a, SERVICE_RUNNING, 20000), "A is not running, state %lu\n", state_of(a));
            res = StartServiceW(b, 1, args);
            ok(res, "StartService(B) failed: %lu\n", GetLastError());
            if (res)
                wait_state(b, SERVICE_STOPPED, 20000);
            ok(state_of(a) == SERVICE_RUNNING, "A: state %lu after B named its handle, expected running\n", state_of(a));
        }
        /* a restart of A after the refusals: it stops and starts again */
        {
            SERVICE_STATUS status;

            ControlService(a, SERVICE_CONTROL_STOP, &status);
            ok(wait_state(a, SERVICE_STOPPED, 15000), "A did not stop, state %lu\n", state_of(a));
            res = StartServiceW(a, 0, NULL);
            ok(res, "restart of A failed: %lu\n", GetLastError());
            ok(wait_state(a, SERVICE_RUNNING, 20000), "A is not running after the restart, state %lu\n", state_of(a));
        }
    }
    stop_and_delete(a);
    stop_and_delete(b);

    /* S opens the control pipe of A while A is still starting (its dispatcher comes 3 seconds late): the service
       controller drops S and A starts; with the pipe taken by S, A would fail to start */
    a = make_service(scm, L"A3", L"A3", L"delay");
    s = a ? make_service(scm, L"S", L"S", L"") : NULL;
    if (a && s)
    {
        g_scan_result = 0;
        res = StartServiceW(s, 0, NULL);
        ok(res, "StartService(S) failed: %lu\n", GetLastError());
        ok(wait_state(s, SERVICE_RUNNING, 20000), "S is not running, state %lu\n", state_of(s));
        Sleep(1000);
        res = StartServiceW(a, 0, NULL);
        ok(res, "StartService(A, delayed dispatcher) failed: %lu\n", GetLastError());
        ok(res && wait_state(a, SERVICE_RUNNING, 30000), "A is not running, state %lu\n", state_of(a));
        for (i = 0; i < 100 && !g_scan_result; i++)
            Sleep(200);
        ok(g_scan_result == 1, "S: result %ld (1: its connection was dropped, 2: accepted, 3: no pipe found)\n", g_scan_result);
    }
    stop_and_delete(s);
    stop_and_delete(a);

    SetEvent(g_server_stop);
    send_msg("TRACE", "end");
    WaitForSingleObject(thread, 10000);
    CloseHandle(thread);
    CloseHandle(g_msg_event);
    CloseHandle(g_server_stop);
    CloseServiceHandle(scm);
}

START_TEST(ServiceProcessIdentity)
{
    argc = winetest_get_mainargs(&argv);

    if (argc < 4)
    {
        test_runner();
        return;
    }

    /* service or child mode: "ServiceProcessIdentity <id> <role> [arg]" */
    MultiByteToWideChar(CP_ACP, 0, argv[2], -1, g_id, ARRAYSIZE(g_id));
    StringCbPrintfW(g_pipe_name, sizeof(g_pipe_name), L"\\\\.\\pipe\\%ls_pipe", g_id);
    StringCbPrintfW(g_service_name, sizeof(g_service_name), L"%ls%hs", g_id, argv[3]);
    if (argv[3][0] == 'C')
        run_child();
    else
        service_process();
}
