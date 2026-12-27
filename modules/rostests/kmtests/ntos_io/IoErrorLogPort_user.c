/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoErrorLogPort test, user-mode part
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The kernel's error logger reconnects to the event log service after a failed send, so the service must
 * listen again once a client has closed its port. The kernel part connects twice and more from the System
 * process. The service is ended and started again first: its port then has no client, whatever the logger
 * did before the test.
 */

#include <kmt_test.h>
#include <ndk/lpcfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/setypes.h>

static
BOOL
QueryService(
    _In_ SC_HANDLE Service,
    _Out_ SERVICE_STATUS_PROCESS *Status)
{
    DWORD Needed;

    ZeroMemory(Status, sizeof(*Status));
    return QueryServiceStatusEx(Service, SC_STATUS_PROCESS_INFO, (PBYTE)Status, sizeof(*Status), &Needed);
}

static
BOOL
WaitForState(
    _In_ SC_HANDLE Service,
    _In_ DWORD State)
{
    SERVICE_STATUS_PROCESS Status;
    ULONG i;

    for (i = 0; i < 100; i++)
    {
        if (QueryService(Service, &Status) && Status.dwCurrentState == State)
            return TRUE;
        Sleep(200);
    }
    return FALSE;
}

/* The service takes only the shutdown control, so its process is ended */
static
BOOL
EndService(
    _In_ SC_HANDLE Service)
{
    SERVICE_STATUS_PROCESS Status;
    HANDLE Process;
    BOOLEAN WasEnabled;
    BOOL Ended;

    if (!QueryService(Service, &Status))
        return FALSE;
    if (Status.dwCurrentState == SERVICE_STOPPED)
        return TRUE;

    RtlAdjustPrivilege(SE_DEBUG_PRIVILEGE, TRUE, FALSE, &WasEnabled);
    Process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, Status.dwProcessId);
    ok(Process != NULL, "OpenProcess(%lu) failed with %lu\n", Status.dwProcessId, GetLastError());
    if (!Process)
        return FALSE;

    Ended = TerminateProcess(Process, 0) && WaitForSingleObject(Process, 10000) == WAIT_OBJECT_0;
    CloseHandle(Process);
    return Ended && WaitForState(Service, SERVICE_STOPPED);
}

/* Waits until the port exists: a user process is then refused, not told that there is no such name */
static
NTSTATUS
WaitForPort(VOID)
{
    UNICODE_STRING PortName = RTL_CONSTANT_STRING(L"\\ErrorLogPort");
    SECURITY_QUALITY_OF_SERVICE Qos = { sizeof(Qos), SecurityIdentification, SECURITY_DYNAMIC_TRACKING, TRUE };
    NTSTATUS Status = STATUS_OBJECT_NAME_NOT_FOUND;
    HANDLE Port;
    ULONG i;

    for (i = 0; i < 100; i++)
    {
        Status = NtConnectPort(&Port, &PortName, &Qos, NULL, NULL, NULL, NULL, NULL);
        if (Status != STATUS_OBJECT_NAME_NOT_FOUND)
            break;
        Sleep(200);
    }
    if (NT_SUCCESS(Status))
        NtClose(Port);
    return Status;
}

START_TEST(IoErrorLogPort)
{
    SC_HANDLE Manager, Service;
    NTSTATUS Status;
    LONG Failures;
    DWORD Error;
    BOOL Ret;

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    ok(Manager != NULL, "OpenSCManager failed with %lu\n", GetLastError());
    if (!Manager)
        return;

    Service = OpenServiceW(Manager, L"EventLog", SERVICE_QUERY_STATUS | SERVICE_START);
    ok(Service != NULL, "OpenService failed with %lu\n", GetLastError());
    if (!Service)
    {
        CloseServiceHandle(Manager);
        return;
    }

    Ret = EndService(Service);
    ok(Ret, "The event log service did not end\n");
    if (!Ret)
        goto Done;

    Ret = StartServiceW(Service, 0, NULL);
    ok(Ret, "StartService failed with %lu\n", GetLastError());
    if (!Ret || !WaitForState(Service, SERVICE_RUNNING))
        goto Done;

    /* The ok_eq macros evaluate their argument twice: both calls are made once, here */
    Status = WaitForPort();
    ok_eq_hex(Status, STATUS_PORT_CONNECTION_REFUSED);

    Failures = ResultBuffer->Failures;
    Error = KmtRunKernelTest("IoErrorLogPort");
    ok_eq_int(Error, ERROR_SUCCESS);

    /* If a connection request was left unanswered, ending the service fails it and the client thread ends
     * before this test's driver is unloaded */
    if (ResultBuffer->Failures != Failures)
    {
        EndService(Service);
        Sleep(1000);
        StartServiceW(Service, 0, NULL);
    }

Done:
    CloseServiceHandle(Service);
    CloseServiceHandle(Manager);
}
