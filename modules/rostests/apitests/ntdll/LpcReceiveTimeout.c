/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Test for the Timeout of NtReplyWaitReceivePortEx
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <process.h>

typedef struct _TEST_MESSAGE
{
    PORT_MESSAGE Header;
    ULONG Data[0x10];
} TEST_MESSAGE;

typedef struct _RECEIVE
{
    HANDLE Port;
    LONG Milliseconds;
    TEST_MESSAGE Message;
    NTSTATUS Status;
} RECEIVE;

static UINT CALLBACK ReceiveThread(PVOID Parameter)
{
    RECEIVE *Receive = Parameter;
    LARGE_INTEGER Timeout;

    Timeout.QuadPart = Receive->Milliseconds * -10000LL;
    Receive->Status = NtReplyWaitReceivePortEx(Receive->Port, NULL, NULL, &Receive->Message.Header, &Timeout);
    return 0;
}

static void Send(HANDLE Port)
{
    TEST_MESSAGE Message;
    NTSTATUS Status;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Header.u1.s1.DataLength = sizeof(ULONG);
    Message.Header.u1.s1.TotalLength = sizeof(PORT_MESSAGE) + sizeof(ULONG);
    Message.Data[0] = 0x4455cdef;
    Status = NtRequestPort(Port, &Message.Header);
    ok_hex(Status, STATUS_SUCCESS);
}

/* Receives on another thread, so that a receive that never returns fails instead of hanging */
static void Receive(HANDLE Port, LONG Milliseconds, BOOLEAN SendMeanwhile, NTSTATUS Expected)
{
    static RECEIVE Data;
    HANDLE Thread;
    DWORD Wait;

    RtlZeroMemory(&Data, sizeof(Data));
    Data.Port = Port;
    Data.Milliseconds = Milliseconds;
    Thread = (HANDLE)_beginthreadex(NULL, 0, ReceiveThread, &Data, 0, NULL);
    ok(Thread != NULL, "_beginthreadex failed\n");
    if (!Thread)
        return;

    if (SendMeanwhile)
    {
        Sleep(200);
        Send(Port);
    }

    Wait = WaitForSingleObject(Thread, 10000);
    ok(Wait == WAIT_OBJECT_0, "The receive did not return\n");
    if (Wait != WAIT_OBJECT_0)
    {
        Send(Port);
        WaitForSingleObject(Thread, 10000);
    }
    else
    {
        ok_hex(Data.Status, Expected);
        if (Data.Status == STATUS_SUCCESS)
        {
            ok_eq_ulong(Data.Message.Header.u2.s2.Type, (ULONG)LPC_DATAGRAM);
            ok_eq_ulong(Data.Message.Data[0], 0x4455cdefUL);
        }
    }
    CloseHandle(Thread);
}

START_TEST(LpcReceiveTimeout)
{
    UNICODE_STRING PortName = RTL_CONSTANT_STRING(L"\\NtdllApitestLpcReceiveTimeout");
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE Port;
    NTSTATUS Status;
    BOOL IsWow64 = FALSE;

    IsWow64Process(GetCurrentProcess(), &IsWow64);
    if (IsWow64)
    {
        skip("LPC message layout differs on WOW64\n");
        return;
    }

    InitializeObjectAttributes(&ObjectAttributes, &PortName, 0, NULL, NULL);
    Status = NtCreatePort(&Port, &ObjectAttributes, 0, sizeof(TEST_MESSAGE), 0);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    /* Nothing comes */
    Receive(Port, 500, FALSE, STATUS_TIMEOUT);

    /* A message that is there, and one that arrives during the wait */
    Send(Port);
    Receive(Port, 500, FALSE, STATUS_SUCCESS);
    Receive(Port, 8000, TRUE, STATUS_SUCCESS);

    /* The timed out receive has taken nothing from the queue */
    Receive(Port, 500, FALSE, STATUS_TIMEOUT);

    NtClose(Port);
}
