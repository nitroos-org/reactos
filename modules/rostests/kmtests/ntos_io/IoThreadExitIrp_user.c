/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoThreadExitIrp test, user-mode part: a request built for a thread during the close of its
 *              process's handles
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * A child process inherits the only other handle of the test device and ends. Its last thread closes the handle on
 * its way out; the driver's cleanup then sends a request built for that thread to a second device and does not wait
 * for it. The second device completes it IOTEI_HOLD_MS later. The request's event must be signalled and its status
 * block written, and the child must end.
 */

#include <kmt_test.h>
#include "IoThreadExitIrp.h"

#define ROUNDS 3

static
VOID
RunRound(
    _In_ ULONG Round)
{
    WCHAR CommandLine[MAX_PATH];
    WCHAR SystemDir[MAX_PATH];
    SECURITY_ATTRIBUTES Sa;
    STARTUPINFOW Si;
    PROCESS_INFORMATION Pi;
    IOTEI_RESULT Result;
    HANDLE hDevice;
    DWORD Error, Length, Wait, Start, Elapsed;
    ULONG i;

    Error = KmtSendToDriver(IOCTL_IOTEI_ARM);
    ok(Error == ERROR_SUCCESS, "round %lu: arm failed with %lu\n", Round, Error);
    if (Error != ERROR_SUCCESS)
        return;

    Sa.nLength = sizeof(Sa);
    Sa.lpSecurityDescriptor = NULL;
    Sa.bInheritHandle = TRUE;
    hDevice = CreateFileW(L"\\\\.\\Global\\GLOBALROOT\\Device\\Kmtest-IoThreadExitIrp",
                          GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &Sa,
                          OPEN_EXISTING, 0, NULL);
    ok(hDevice != INVALID_HANDLE_VALUE, "round %lu: open failed with %lu\n", Round, GetLastError());
    if (hDevice == INVALID_HANDLE_VALUE)
        return;

    GetSystemDirectoryW(SystemDir, RTL_NUMBER_OF(SystemDir));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\\cmd.exe\" /c exit 0", SystemDir);
    RtlZeroMemory(&Si, sizeof(Si));
    Si.cb = sizeof(Si);
    if (!CreateProcessW(NULL, CommandLine, NULL, NULL, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, NULL,
                        &Si, &Pi))
    {
        ok(0, "round %lu: CreateProcess failed with %lu\n", Round, GetLastError());
        CloseHandle(hDevice);
        return;
    }

    /* the child's copy is now the only one: its end closes it */
    CloseHandle(hDevice);
    Start = GetTickCount();
    ResumeThread(Pi.hThread);
    Wait = WaitForSingleObject(Pi.hProcess, 60000);
    Elapsed = GetTickCount() - Start;
    ok(Wait == WAIT_OBJECT_0, "round %lu: the child did not end (%lu)\n", Round, Wait);
    trace("round %lu: the child ended after %lu ms\n", Round, Elapsed);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);

    /* the second device completes the request IOTEI_HOLD_MS after it got it */
    RtlZeroMemory(&Result, sizeof(Result));
    for (i = 0; i < 100; i++)
    {
        Length = sizeof(Result);
        Error = KmtSendBufferToDriver(IOCTL_IOTEI_RESULT, &Result, 0, &Length);
        ok(Error == ERROR_SUCCESS, "round %lu: result failed with %lu\n", Round, Error);
        if (Error != ERROR_SUCCESS)
            return;
        if (Result.EventSignalled && Result.DeviceCompleted)
            break;
        Sleep(100);
    }

    ok(Result.Issued == 1, "round %lu: the cleanup did not issue the request\n", Round);
    ok(Result.CleanupThreadTerminating == 1, "round %lu: the cleanup did not run in the ending thread\n", Round);
    ok(Result.CallStatus == STATUS_PENDING, "round %lu: IoCallDriver returned 0x%lx\n", Round, Result.CallStatus);
    ok(Result.DeviceCompleted == 1, "round %lu: the second device did not complete the request\n", Round);
    ok(Result.EventSignalled == 1, "round %lu: the request's event was not signalled\n", Round);
    ok(Result.IosbStatus == STATUS_SUCCESS, "round %lu: the request's status block has 0x%lx\n",
       Round, Result.IosbStatus);
}

START_TEST(IoThreadExitIrp)
{
    DWORD Error;
    ULONG Round;

    Error = KmtLoadAndOpenDriver(L"IoThreadExitIrp", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
        return;

    for (Round = 0; Round < ROUNDS; Round++)
        RunRound(Round);

    KmtCloseDriver();
    KmtUnloadDriver();
}
