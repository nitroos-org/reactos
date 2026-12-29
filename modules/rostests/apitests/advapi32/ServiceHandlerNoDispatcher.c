/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     RegisterServiceCtrlHandler fails in a process without a running service control dispatcher
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The error codes are printed and not checked: they are not measured on Windows.
 */

#include "precomp.h"

static VOID WINAPI Handler(DWORD Control)
{
}

static DWORD WINAPI HandlerEx(DWORD Control, DWORD EventType, PVOID EventData, PVOID Context)
{
    return ERROR_CALL_NOT_IMPLEMENTED;
}

static VOID WINAPI ServiceMain(DWORD Argc, PWSTR *Argv)
{
}

#define CHECK(Call) do { \
    SetLastError(0xdeadbeef); \
    Status = Call; \
    Error = GetLastError(); \
    ok(Status == NULL, "%s: %s returned %p\n", When, #Call, Status); \
    ok(Error != 0xdeadbeef && Error != ERROR_SUCCESS, "%s: %s: error %lu\n", When, #Call, Error); \
    trace("%s: %s: error %lu\n", When, #Call, Error); \
} while (0)

static VOID TestRegister(PCSTR When)
{
    SERVICE_STATUS_HANDLE Status;
    DWORD Error;

    CHECK(RegisterServiceCtrlHandlerW(L"RosNoDispatcher", Handler));
    CHECK(RegisterServiceCtrlHandlerA("RosNoDispatcher", Handler));
    CHECK(RegisterServiceCtrlHandlerExW(L"RosNoDispatcher", HandlerEx, NULL));
    CHECK(RegisterServiceCtrlHandlerExA("RosNoDispatcher", HandlerEx, NULL));
}

START_TEST(ServiceHandlerNoDispatcher)
{
    static WCHAR Name[] = L"RosNoDispatcher";
    SERVICE_TABLE_ENTRYW Table[] = { { Name, ServiceMain }, { NULL, NULL } };
    DWORD Error;
    BOOL Ok;

    TestRegister("no dispatcher yet");

    /* This process is not a service */
    SetLastError(0xdeadbeef);
    Ok = StartServiceCtrlDispatcherW(Table);
    Error = GetLastError();
    ok(!Ok && Error == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT, "StartServiceCtrlDispatcher returned %d, error %lu\n",
       Ok, Error);

    TestRegister("after a dispatcher that failed");
}
