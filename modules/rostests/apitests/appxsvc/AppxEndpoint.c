/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The running deployment service holds its local endpoint
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Once started, the service does not stop when idle, so the name of its endpoint stays its own until it is stopped. The row reads
 * the state only: while the service runs, the server end of the endpoint belongs to the service's process (as the pipe file
 * system recorded it). It starts and stops nothing. (That it is still so after five idle minutes, the old idle limit, is not in
 * the row: a row runs under a minute.)
 */

#include <apitest.h>
#include <windows.h>
#include <winsvc.h>

#define APPX_ENDPOINT_PIPE                  L"\\\\.\\pipe\\lrpc\\appxsvc"
#define APPX_FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE 0x110030      /* CTL_CODE(FILE_DEVICE_NAMED_PIPE, 12, METHOD_BUFFERED, FILE_ANY_ACCESS) */
LONG NTAPI NtFsControlFile(HANDLE File, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, PVOID IoStatus, ULONG Code,
                           PVOID Input, ULONG InputLength, PVOID Output, ULONG OutputLength);

/* the process of the server end of the endpoint; 0: none */
static DWORD EndpointServerProcess(void)
{
    struct { LONG Status; ULONG_PTR Information; } Iosb;
    ULONG Pid = 0;
    HANDLE Pipe = INVALID_HANDLE_VALUE;
    DWORD i;

    for (i = 0; i < 5 && Pipe == INVALID_HANDLE_VALUE; i++)
    {
        Pipe = CreateFileW(APPX_ENDPOINT_PIPE, GENERIC_READ, 0, NULL, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, NULL);
        if (Pipe == INVALID_HANDLE_VALUE && (GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeW(APPX_ENDPOINT_PIPE, 2000))) break;
    }
    if (Pipe == INVALID_HANDLE_VALUE) return 0;
    if (NtFsControlFile(Pipe, NULL, NULL, NULL, &Iosb, APPX_FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE, (PVOID)"ServerProcessId",
                        sizeof("ServerProcessId"), &Pid, sizeof(Pid)) < 0)
        Pid = 0;
    CloseHandle(Pipe);
    return Pid;
}

START_TEST(AppxEndpoint)
{
    SC_HANDLE Manager, Service;
    SERVICE_STATUS_PROCESS Status;
    DWORD Needed, Server;

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    ok(Manager != NULL, "OpenSCManager: %lu\n", GetLastError());
    if (!Manager) return;
    Service = OpenServiceW(Manager, L"AppXSvc", SERVICE_QUERY_STATUS);
    if (!Service)
    {
        skip("no deployment service: %lu\n", GetLastError());
        CloseServiceHandle(Manager);
        return;
    }

    /* E1: while it runs, the server end of its endpoint is its own process */
    memset(&Status, 0, sizeof(Status));
    ok(QueryServiceStatusEx(Service, SC_STATUS_PROCESS_INFO, (BYTE *)&Status, sizeof(Status), &Needed), "QueryServiceStatusEx: %lu\n", GetLastError());
    /* an administrator (or a test run before this one) may have stopped it: then there is nothing to read */
    if (Status.dwCurrentState != SERVICE_RUNNING)
        skip("E1: the service is in state %lu (stopped by an administrator or an earlier test)\n", Status.dwCurrentState);
    else
    {
        Server = EndpointServerProcess();
        ok(Server && Server == Status.dwProcessId, "E1: the endpoint's server process is %lu, the service runs in %lu\n", Server, Status.dwProcessId);
    }

    CloseServiceHandle(Service);
    CloseServiceHandle(Manager);
}
