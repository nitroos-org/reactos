/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Test for the receive on a communication port after the client closed its port
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <process.h>

typedef struct _TEST_MESSAGE
{
    PORT_MESSAGE Header;
    UCHAR Data[0x40];
} TEST_MESSAGE;

static UNICODE_STRING PortName = RTL_CONSTANT_STRING(L"\\NtdllApitestLpcPortClosedMessage");

static UINT CALLBACK ConnectThread(PVOID Parameter)
{
    SECURITY_QUALITY_OF_SERVICE Qos = { sizeof(Qos), SecurityImpersonation, SECURITY_STATIC_TRACKING, TRUE };
    NTSTATUS Status;

    Status = NtConnectPort(Parameter, &PortName, &Qos, NULL, NULL, NULL, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    return 0;
}

static BOOLEAN Connect(HANDLE Port, PHANDLE ClientPort, PHANDLE ServerPort)
{
    TEST_MESSAGE Message;
    HANDLE Thread;
    NTSTATUS Status;

    *ClientPort = *ServerPort = NULL;
    Thread = (HANDLE)_beginthreadex(NULL, 0, ConnectThread, ClientPort, 0, NULL);
    ok(Thread != NULL, "_beginthreadex failed\n");
    if (!Thread)
        return FALSE;

    Status = NtListenPort(Port, &Message.Header);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = NtAcceptConnectPort(ServerPort, NULL, &Message.Header, TRUE, NULL, NULL);
        ok_hex(Status, STATUS_SUCCESS);
    }
    if (NT_SUCCESS(Status))
    {
        Status = NtCompleteConnectPort(*ServerPort);
        ok_hex(Status, STATUS_SUCCESS);
    }

    ok_eq_ulong(WaitForSingleObject(Thread, 10000), (ULONG)WAIT_OBJECT_0);
    CloseHandle(Thread);
    return NT_SUCCESS(Status) && *ClientPort != NULL;
}

static void TestClose(HANDLE Port, BOOLEAN SendFirst)
{
    HANDLE ClientPort, ServerPort;
    TEST_MESSAGE Message;
    NTSTATUS Status;

    if (!Connect(Port, &ClientPort, &ServerPort))
    {
        skip("No connection\n");
        return;
    }

    if (SendFirst)
    {
        /* The server takes a datagram before the client closes */
        RtlZeroMemory(&Message, sizeof(Message));
        Message.Header.u1.s1.DataLength = sizeof(ULONG);
        Message.Header.u1.s1.TotalLength = sizeof(PORT_MESSAGE) + sizeof(ULONG);
        Status = NtRequestPort(ClientPort, &Message.Header);
        ok_hex(Status, STATUS_SUCCESS);
        Status = NtReplyWaitReceivePort(ServerPort, NULL, NULL, &Message.Header);
        ok_hex(Status, STATUS_SUCCESS);
        ok_eq_ulong(Message.Header.u2.s2.Type, (ULONG)LPC_DATAGRAM);
    }

    Status = NtClose(ClientPort);
    ok_hex(Status, STATUS_SUCCESS);

    /* The receive starts after the close and gets the message about it */
    RtlZeroMemory(&Message, sizeof(Message));
    Status = NtReplyWaitReceivePort(ServerPort, NULL, NULL, &Message.Header);
    ok_hex(Status, STATUS_SUCCESS);
    ok_eq_ulong(Message.Header.u2.s2.Type, (ULONG)LPC_PORT_CLOSED);
    ok_eq_ulong(Message.Header.u1.s1.DataLength, (ULONG)sizeof(LARGE_INTEGER));

    /* Nothing can be sent to the client */
    RtlZeroMemory(&Message, sizeof(Message));
    Message.Header.u1.s1.TotalLength = sizeof(PORT_MESSAGE);
    Status = NtRequestPort(ServerPort, &Message.Header);
    ok_hex(Status, STATUS_PORT_DISCONNECTED);

    Status = NtClose(ServerPort);
    ok_hex(Status, STATUS_SUCCESS);
}

START_TEST(LpcPortClosedMessage)
{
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

    TestClose(Port, FALSE);
    TestClose(Port, TRUE);

    NtClose(Port);
}
