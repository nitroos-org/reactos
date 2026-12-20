/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests with data information (one entry, no entry) and a request without it:
 *              the server receives the message with its data information as the client wrote it,
 *              the reply completes the call, and the client's buffer is left alone.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <process.h>

#define MAX_TOTAL 256
#define CLIENT_DATA_SIZE 64
#define CASES 3

typedef struct _TEST_DATA_INFO
{
    ULONG NumberOfEntries;
    struct
    {
        PVOID BaseAddress;
        ULONG DataLength;
    } Entries[1];
} TEST_DATA_INFO;

typedef struct _REQUEST_MESSAGE
{
    PORT_MESSAGE Header;
    TEST_DATA_INFO Info;
} REQUEST_MESSAGE;

typedef struct _FULL_MESSAGE
{
    PORT_MESSAGE Header;
    UCHAR Data[MAX_TOTAL - sizeof(PORT_MESSAGE)];
} FULL_MESSAGE;

static UNICODE_STRING PortName = RTL_CONSTANT_STRING(L"\\NtdllApitestLpcRequestDataPort");
static HANDLE ServerReady;
static UCHAR ClientData[CLIENT_DATA_SIZE];

static void ServeOneConnection(HANDLE ServerPort, ULONG Case)
{
    HANDLE Port = NULL;
    NTSTATUS Status;
    FULL_MESSAGE Conn, Received, Reply;
    REQUEST_MESSAGE *Request;

    RtlZeroMemory(&Conn, sizeof(Conn));
    Status = NtListenPort(ServerPort, &Conn.Header);
    ok_hex(Status, STATUS_SUCCESS);
    Status = NtAcceptConnectPort(&Port, NULL, &Conn.Header, TRUE, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = NtCompleteConnectPort(Port);
    ok_hex(Status, STATUS_SUCCESS);

    RtlZeroMemory(&Received, sizeof(Received));
    Status = NtReplyWaitReceivePort(Port, NULL, NULL, &Received.Header);
    ok_hex(Status, STATUS_SUCCESS);
    ok(Received.Header.u2.s2.Type == LPC_REQUEST, "Case %lu: Type = %x\n", Case, Received.Header.u2.s2.Type);

    Request = (REQUEST_MESSAGE *)&Received;
    if (Case == 0)
    {
        ok(Received.Header.u1.s1.DataLength == sizeof(TEST_DATA_INFO),
           "Case %lu: DataLength = %u\n", Case, Received.Header.u1.s1.DataLength);
        ok_eq_ulong(Request->Info.NumberOfEntries, 1UL);
        ok(Request->Info.Entries[0].BaseAddress == ClientData, "BaseAddress = %p\n", Request->Info.Entries[0].BaseAddress);
        ok_eq_ulong(Request->Info.Entries[0].DataLength, (ULONG)CLIENT_DATA_SIZE);
    }
    else if (Case == 1)
    {
        ok_eq_ulong(Request->Info.NumberOfEntries, 0UL);
    }
    else
    {
        ok(Received.Header.u1.s1.DataLength == 0,
           "Case %lu: DataLength = %u\n", Case, Received.Header.u1.s1.DataLength);
    }

    RtlZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.u1.s1.TotalLength = sizeof(PORT_MESSAGE);
    Reply.Header.ClientId = Received.Header.ClientId;
    Reply.Header.MessageId = Received.Header.MessageId;
    Status = NtReplyPort(Port, &Reply.Header);
    ok_hex(Status, STATUS_SUCCESS);

    NtClose(Port);
}

static UINT CALLBACK ServerThread(PVOID Parameter)
{
    ULONG Case;

    SetEvent(ServerReady);
    for (Case = 0; Case < CASES; Case++)
        ServeOneConnection(Parameter, Case);
    return 0;
}

static void ClientRequest(ULONG Case)
{
    HANDLE Port;
    NTSTATUS Status;
    SECURITY_QUALITY_OF_SERVICE Qos;
    REQUEST_MESSAGE Request;
    FULL_MESSAGE Reply;
    ULONG i;

    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityIdentification;
    Qos.EffectiveOnly = TRUE;
    Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
    Status = NtConnectPort(&Port, &PortName, &Qos, NULL, NULL, NULL, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    for (i = 0; i < sizeof(ClientData); i++)
        ClientData[i] = (UCHAR)(i + 1);

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Reply, sizeof(Reply));
    if (Case < 2)
    {
        Request.Header.u1.s1.DataLength = sizeof(TEST_DATA_INFO);
        Request.Header.u1.s1.TotalLength = sizeof(REQUEST_MESSAGE);
        Request.Header.u2.s2.DataInfoOffset = sizeof(PORT_MESSAGE);
        Request.Info.NumberOfEntries = (Case == 0) ? 1 : 0;
        Request.Info.Entries[0].BaseAddress = (Case == 0) ? ClientData : NULL;
        Request.Info.Entries[0].DataLength = (Case == 0) ? sizeof(ClientData) : 0;
    }
    else
    {
        Request.Header.u1.s1.TotalLength = sizeof(PORT_MESSAGE);
    }
    Status = NtRequestWaitReplyPort(Port, &Request.Header, &Reply.Header);
    ok_hex(Status, STATUS_SUCCESS);
    for (i = 0; i < sizeof(ClientData); i++)
    {
        if (ClientData[i] != (UCHAR)(i + 1))
        {
            ok(0, "Case %lu: ClientData[%lu] = %x\n", Case, i, ClientData[i]);
            break;
        }
    }
    NtClose(Port);
}

static UINT CALLBACK ClientThread(PVOID Parameter)
{
    ULONG Case;

    WaitForSingleObject(ServerReady, 10000);
    for (Case = 0; Case < CASES; Case++)
        ClientRequest(Case);
    return 0;
}

START_TEST(LpcRequestData)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE ServerPort, Threads[2];
    UINT ServerId, ClientId;
    BOOL bIsWow64 = FALSE;

    IsWow64Process(GetCurrentProcess(), &bIsWow64);
    if (bIsWow64)
    {
        skip("LPC message layout differs on WOW64\n");
        return;
    }

    ServerReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    InitializeObjectAttributes(&ObjectAttributes, &PortName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreatePort(&ServerPort, &ObjectAttributes, 0, MAX_TOTAL, 16 * MAX_TOTAL);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        skip("no port\n");
        return;
    }

    Threads[0] = (HANDLE)_beginthreadex(NULL, 0, ServerThread, ServerPort, 0, &ServerId);
    Threads[1] = (HANDLE)_beginthreadex(NULL, 0, ClientThread, NULL, 0, &ClientId);
    ok(Threads[0] && Threads[1], "threads\n");
    if (Threads[0] && Threads[1])
    {
        DWORD Wait = WaitForMultipleObjects(2, Threads, TRUE, 30000);
        ok(Wait == WAIT_OBJECT_0, "wait returned %lu\n", Wait);
    }
    CloseHandle(Threads[0]);
    CloseHandle(Threads[1]);
    NtClose(ServerPort);
    CloseHandle(ServerReady);
}
