/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Test for unreceived datagrams of a client that closes its port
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
    TEST_MESSAGE Message;
    NTSTATUS Status;
} RECEIVE;

static UNICODE_STRING PortName = RTL_CONSTANT_STRING(L"\\NtdllApitestLpcDatagramAfterClose");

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

static void Send(HANDLE ClientPort, ULONG Value)
{
    TEST_MESSAGE Message;
    NTSTATUS Status;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Header.u1.s1.DataLength = sizeof(ULONG);
    Message.Header.u1.s1.TotalLength = sizeof(PORT_MESSAGE) + sizeof(ULONG);
    Message.Data[0] = Value;
    Status = NtRequestPort(ClientPort, &Message.Header);
    ok_hex(Status, STATUS_SUCCESS);
}

static UINT CALLBACK ReceiveThread(PVOID Parameter)
{
    RECEIVE *Receive = Parameter;

    Receive->Status = NtReplyWaitReceivePort(Receive->Port, NULL, NULL, &Receive->Message.Header);
    return 0;
}

START_TEST(LpcDatagramAfterClose)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE Port, Client1, Client2, Server1, Server2, Thread;
    TEST_MESSAGE Message;
    static RECEIVE Receive;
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

    if (!Connect(Port, &Client1, &Server1) || !Connect(Port, &Client2, &Server2))
    {
        skip("No connection\n");
        return;
    }

    /* Both clients leave datagrams in the queue, then the first one closes */
    Send(Client1, 11);
    Send(Client2, 21);
    Send(Client1, 12);
    Status = NtClose(Client1);
    ok_hex(Status, STATUS_SUCCESS);

    /* The other client's datagram stays, the closed one's are gone */
    RtlZeroMemory(&Message, sizeof(Message));
    Status = NtReplyWaitReceivePort(Port, NULL, NULL, &Message.Header);
    ok_hex(Status, STATUS_SUCCESS);
    ok_eq_ulong(Message.Header.u2.s2.Type, (ULONG)LPC_DATAGRAM);
    ok_eq_ulong(Message.Data[0], 21UL);

    RtlZeroMemory(&Message, sizeof(Message));
    Status = NtReplyWaitReceivePort(Port, NULL, NULL, &Message.Header);
    ok_hex(Status, STATUS_SUCCESS);
    ok_eq_ulong(Message.Header.u2.s2.Type, (ULONG)LPC_PORT_CLOSED);

    /* The queue is empty now: a receive waits for the next message */
    Receive.Port = Port;
    Thread = (HANDLE)_beginthreadex(NULL, 0, ReceiveThread, &Receive, 0, NULL);
    ok(Thread != NULL, "_beginthreadex failed\n");
    if (Thread)
    {
        ok_eq_ulong(WaitForSingleObject(Thread, 500), (ULONG)WAIT_TIMEOUT);
        Send(Client2, 22);
        ok_eq_ulong(WaitForSingleObject(Thread, 10000), (ULONG)WAIT_OBJECT_0);
        CloseHandle(Thread);
        ok_hex(Receive.Status, STATUS_SUCCESS);
        ok_eq_ulong(Receive.Message.Data[0], 22UL);
    }

    NtClose(Client2);
    NtClose(Server1);
    NtClose(Server2);
    NtClose(Port);
}
