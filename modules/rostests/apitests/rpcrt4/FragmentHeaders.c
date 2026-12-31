/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The fragments of one packet have the same type, call id and object UUID flag
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Server: a client on a socket of the test sends requests of two fragments. Fragments that belong together are served,
 * with and without an object UUID; a second fragment with another type, call id or object UUID flag ends the connection
 * without a call of the server routine, and the next client is served.
 * Client: a server on a socket of the test answers with a response of two fragments. Fragments that belong together
 * give the whole answer; a second one that differs makes the call fail with RPC_S_PROTOCOL_ERROR.
 */

#include <apitest.h>

#include <stdio.h>
#include <winsock2.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>

#define PKT_REQUEST     0
#define PKT_RESPONSE    2
#define PKT_FAULT       3
#define PKT_BIND        11
#define PKT_BIND_ACK    12

#define FLAG_FIRST      1
#define FLAG_LAST       2
#define FLAG_OBJECT     0x80

#define FRAGMENT_DATA   64

static const RPC_SYNTAX_IDENTIFIER NdrSyntax =
{
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
};
static const GUID InterfaceGuid = { 0x5ec0ad42, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 1 } };

typedef struct
{
    BYTE Type;
    BYTE Flags;     /* without first and last */
    ULONG CallId;
} FRAGMENT;

static RPC_SERVER_INTERFACE ServerIf;
static RPC_CLIENT_INTERFACE ClientIf;
static RPC_DISPATCH_TABLE DispatchTable;
static volatile LONG ServerCalls, ServerLength;

static BYTE Pattern(ULONG Index)
{
    return (BYTE)(Index * 7 + 3);
}

static ULONG PatternSum(ULONG Length)
{
    ULONG i, Sum = 0;

    for (i = 0; i < Length; i++)
        Sum += Pattern(i);
    return Sum;
}

static void WINAPI Dispatch(PRPC_MESSAGE Msg)
{
    const BYTE *Data = Msg->Buffer;
    ULONG i, Sum = 0;

    for (i = 0; i < Msg->BufferLength; i++)
        Sum += Data[i];
    ServerLength = Msg->BufferLength;
    InterlockedIncrement(&ServerCalls);
    Msg->BufferLength = sizeof(ULONG);
    if (I_RpcGetBuffer(Msg) == RPC_S_OK)
        *(ULONG *)Msg->Buffer = Sum;
}

static BOOL ReadAll(SOCKET Socket, BYTE *Buffer, ULONG Length)
{
    ULONG Got = 0;

    while (Got < Length)
    {
        int Ret = recv(Socket, (char *)Buffer + Got, Length - Got, 0);
        if (Ret <= 0)
            return FALSE;
        Got += Ret;
    }
    return TRUE;
}

static BOOL ReadPdu(SOCKET Socket, BYTE *Pdu, ULONG Size)
{
    ULONG Length;

    if (!ReadAll(Socket, Pdu, 16))
        return FALSE;
    Length = *(USHORT *)(Pdu + 8);
    return Length >= 16 && Length <= Size && ReadAll(Socket, Pdu + 16, Length - 16);
}

static ULONG PutHeader(BYTE *Pdu, BYTE Type, BYTE Flags, ULONG CallId, ULONG Header, ULONG Data)
{
    memset(Pdu, 0, Header + Data);
    Pdu[0] = 5;
    Pdu[2] = Type;
    Pdu[3] = Flags;
    Pdu[4] = 0x10;
    *(USHORT *)(Pdu + 8) = (USHORT)(Header + Data);
    *(ULONG *)(Pdu + 12) = CallId;
    return Header + Data;
}

/* one fragment of a request, response or fault: its header, then FRAGMENT_DATA bytes of the pattern */
static ULONG BuildFragment(BYTE *Pdu, const FRAGMENT *Fragment, BYTE Place, ULONG FirstIndex)
{
    ULONG Header = (Fragment->Type == PKT_FAULT ? 32 : 24) + ((Fragment->Flags & FLAG_OBJECT) ? 16 : 0), i;

    PutHeader(Pdu, Fragment->Type, Fragment->Flags | Place, Fragment->CallId, Header, FRAGMENT_DATA);
    *(ULONG *)(Pdu + 16) = 2 * FRAGMENT_DATA;
    for (i = 0; i < FRAGMENT_DATA; i++)
        Pdu[Header + i] = Pattern(FirstIndex + i);
    return Header + FRAGMENT_DATA;
}

/* TRUE when the request was answered with a response, which is then in Answer */
static BOOL SendRequest(USHORT Port, const FRAGMENT *First, const FRAGMENT *Second, ULONG *Answer)
{
    SOCKET Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in Address;
    DWORD Timeout = 10000;
    BYTE Pdu[1024];
    ULONG Length;
    BOOL Served = FALSE;

    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Address.sin_port = htons(Port);
    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));
    if (connect(Socket, (struct sockaddr *)&Address, sizeof(Address)))
    {
        ok(0, "no connection to the server (%d)\n", WSAGetLastError());
        closesocket(Socket);
        return FALSE;
    }

    /* a bind with one context: the interface, NDR */
    Length = PutHeader(Pdu, PKT_BIND, FLAG_FIRST | FLAG_LAST, 1, 28, 4 + 20 + 20);
    *(USHORT *)(Pdu + 16) = *(USHORT *)(Pdu + 18) = 5840;
    Pdu[24] = 1;
    Pdu[30] = 1;
    memcpy(Pdu + 32, &ServerIf.InterfaceId, 20);
    memcpy(Pdu + 52, &NdrSyntax, 20);
    send(Socket, (const char *)Pdu, Length, 0);
    ok(ReadPdu(Socket, Pdu, sizeof(Pdu)) && Pdu[2] == PKT_BIND_ACK, "no bind_ack\n");

    Length = BuildFragment(Pdu, First, FLAG_FIRST, 0);
    send(Socket, (const char *)Pdu, Length, 0);
    Length = BuildFragment(Pdu, Second, FLAG_LAST, FRAGMENT_DATA);
    send(Socket, (const char *)Pdu, Length, 0);
    if (ReadPdu(Socket, Pdu, sizeof(Pdu)) && Pdu[2] == PKT_RESPONSE)
    {
        Served = TRUE;
        *Answer = *(ULONG *)(Pdu + 24);
    }
    closesocket(Socket);
    return Served;
}

static void ServerRow(USHORT Port, FRAGMENT First, FRAGMENT Second, BOOL Matching)
{
    ULONG Answer = 0;
    BOOL Served;

    ServerCalls = ServerLength = 0;
    Served = SendRequest(Port, &First, &Second, &Answer);
    if (Matching)
    {
        ok(Served, "request flags 0x%x: not served\n", First.Flags);
        ok_eq_long(ServerCalls, 1L);
        ok_eq_long(ServerLength, (LONG)(2 * FRAGMENT_DATA));
        ok_eq_ulong(Answer, PatternSum(2 * FRAGMENT_DATA));
        return;
    }
    ok(!Served, "second fragment type %u flags 0x%x call %lu: served\n", Second.Type, Second.Flags, Second.CallId);
    ok_eq_long(ServerCalls, 0L);

    /* the next client */
    First.Type = PKT_REQUEST;
    First.Flags = 0;
    ServerRow(Port, First, First, TRUE);
}

static void TestServer(USHORT Port)
{
    static const FRAGMENT Plain = { PKT_REQUEST, 0, 2 }, Object = { PKT_REQUEST, FLAG_OBJECT, 2 };
    static const FRAGMENT OtherCall = { PKT_REQUEST, 0, 3 }, Response = { PKT_RESPONSE, 0, 2 };
    static const FRAGMENT Fault = { PKT_FAULT, 0, 2 };

    ServerRow(Port, Plain, Plain, TRUE);
    ServerRow(Port, Object, Object, TRUE);
    ServerRow(Port, Plain, Object, FALSE);
    ServerRow(Port, Object, Plain, FALSE);
    ServerRow(Port, Plain, OtherCall, FALSE);
    ServerRow(Port, Plain, Response, FALSE);
    ServerRow(Port, Plain, Fault, FALSE);
}

typedef struct
{
    SOCKET Listener;
    FRAGMENT First, Second;     /* CallId: what is added to the one of the request */
} ANSWER;

static DWORD WINAPI AnswerThread(PVOID Param)
{
    ANSWER *Answer = Param;
    SOCKET Socket = accept(Answer->Listener, NULL, NULL);
    DWORD Timeout = 10000;
    BYTE Pdu[1024], Reply[256];
    ULONG Length, CallId;

    if (Socket == INVALID_SOCKET)
        return 1;
    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));
    if (ReadPdu(Socket, Pdu, sizeof(Pdu)))
    {
        Length = PutHeader(Reply, PKT_BIND_ACK, FLAG_FIRST | FLAG_LAST, *(ULONG *)(Pdu + 12), 24, 4 + 4 + 4 + 20);
        *(USHORT *)(Reply + 16) = *(USHORT *)(Reply + 18) = 5840;
        *(ULONG *)(Reply + 20) = 1;
        Reply[28] = 1;
        memcpy(Reply + 36, &NdrSyntax, sizeof(NdrSyntax));
        send(Socket, (const char *)Reply, Length, 0);
        if (ReadPdu(Socket, Pdu, sizeof(Pdu)))
        {
            CallId = *(ULONG *)(Pdu + 12);
            Answer->First.CallId += CallId;
            Answer->Second.CallId += CallId;
            Length = BuildFragment(Reply, &Answer->First, FLAG_FIRST, 0);
            send(Socket, (const char *)Reply, Length, 0);
            Length = BuildFragment(Reply, &Answer->Second, FLAG_LAST, FRAGMENT_DATA);
            send(Socket, (const char *)Reply, Length, 0);
            /* until the client goes; it may also keep the connection for a next call */
            Timeout = 500;
            setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));
            ReadPdu(Socket, Pdu, sizeof(Pdu));
        }
    }
    closesocket(Socket);
    return 0;
}

static void ClientRow(FRAGMENT First, FRAGMENT Second, BOOL Matching)
{
    ANSWER Answer;
    struct sockaddr_in Address;
    int AddressLength = sizeof(Address);
    char String[64];
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_MESSAGE Msg;
    RPC_STATUS Status;
    HANDLE Thread;
    ULONG i, Sum = 0;

    Answer.First = First;
    Answer.Second = Second;
    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Answer.Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (bind(Answer.Listener, (struct sockaddr *)&Address, sizeof(Address)) || listen(Answer.Listener, 1) ||
        getsockname(Answer.Listener, (struct sockaddr *)&Address, &AddressLength))
    {
        ok(0, "no socket for the server (%d)\n", WSAGetLastError());
        closesocket(Answer.Listener);
        return;
    }
    Thread = CreateThread(NULL, 0, AnswerThread, &Answer, 0, NULL);

    sprintf(String, "ncacn_ip_tcp:127.0.0.1[%u]", ntohs(Address.sin_port));
    Status = RpcBindingFromStringBindingA((RPC_CSTR)String, &Binding);
    ok_eq_hex(Status, RPC_S_OK);
    memset(&Msg, 0, sizeof(Msg));
    Msg.Handle = Binding;
    Msg.RpcInterfaceInformation = &ClientIf;
    Msg.DataRepresentation = 0x10;
    Msg.BufferLength = 4;
    Status = I_RpcGetBuffer(&Msg);
    ok_eq_hex(Status, RPC_S_OK);
    if (Status == RPC_S_OK)
    {
        memset(Msg.Buffer, 0, 4);
        Status = I_RpcSendReceive(&Msg);
        if (Matching)
        {
            ok(Status == RPC_S_OK, "response flags 0x%x: status %ld\n", First.Flags, (long)Status);
            ok(Status != RPC_S_OK || Msg.BufferLength == 2 * FRAGMENT_DATA, "%u bytes\n", Msg.BufferLength);
        }
        else
            ok(Status == RPC_S_PROTOCOL_ERROR, "second fragment type %u flags 0x%x call +%lu: status %ld\n", Second.Type,
               Second.Flags, Second.CallId, (long)Status);
        if (Status == RPC_S_OK)
        {
            for (i = 0; i < Msg.BufferLength; i++)
                Sum += ((BYTE *)Msg.Buffer)[i];
            ok_eq_ulong(Sum, PatternSum(2 * FRAGMENT_DATA));
            I_RpcFreeBuffer(&Msg);
        }
    }
    RpcBindingFree(&Binding);
    ok(WaitForSingleObject(Thread, 30000) == WAIT_OBJECT_0, "the server did not end\n");
    CloseHandle(Thread);
    closesocket(Answer.Listener);
}

static void TestClient(void)
{
    static const FRAGMENT Plain = { PKT_RESPONSE, 0, 0 }, Object = { PKT_RESPONSE, FLAG_OBJECT, 0 };
    static const FRAGMENT OtherCall = { PKT_RESPONSE, 0, 1 }, Request = { PKT_REQUEST, 0, 0 };
    static const FRAGMENT Fault = { PKT_FAULT, 0, 0 };

    ClientRow(Plain, Plain, TRUE);
    ClientRow(Plain, Object, FALSE);
    ClientRow(Object, Plain, FALSE);
    ClientRow(Plain, OtherCall, FALSE);
    ClientRow(Plain, Request, FALSE);
    ClientRow(Plain, Fault, FALSE);
}

START_TEST(FragmentHeaders)
{
    static RPC_DISPATCH_FUNCTION Function = (RPC_DISPATCH_FUNCTION)Dispatch;
    DWORD Pid = GetCurrentProcessId();
    USHORT Port = 0;
    char Endpoint[16];
    RPC_STATUS Status;
    WSADATA Wsa;
    ULONG i;

    if (WSAStartup(MAKEWORD(2, 2), &Wsa))
    {
        skip("no sockets\n");
        return;
    }
    DispatchTable.DispatchTableCount = 1;
    DispatchTable.DispatchTable = &Function;
    ServerIf.Length = sizeof(ServerIf);
    ServerIf.InterfaceId.SyntaxGUID = InterfaceGuid;
    ServerIf.InterfaceId.SyntaxVersion.MajorVersion = 1;
    ServerIf.TransferSyntax = NdrSyntax;
    ServerIf.DispatchTable = &DispatchTable;
    ClientIf.Length = sizeof(ClientIf);
    ClientIf.InterfaceId = ServerIf.InterfaceId;
    ClientIf.TransferSyntax = NdrSyntax;

    for (i = 0; i < 10; i++)
    {
        Port = (USHORT)(45000 + (Pid + i * 101) % 1000);
        sprintf(Endpoint, "%u", Port);
        Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_ip_tcp", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Endpoint, NULL);
        if (Status == RPC_S_OK)
            break;
    }
    ok_eq_hex(Status, RPC_S_OK);
    /* the client of the test sets no authentication */
    Status = RpcServerRegisterIf3((RPC_IF_HANDLE)&ServerIf, NULL, NULL, RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,
                                  RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1, NULL, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok_eq_hex(Status, RPC_S_OK);

    TestServer(Port);
    TestClient();

    RpcMgmtStopServerListening(NULL);
    RpcServerUnregisterIf((RPC_IF_HANDLE)&ServerIf, NULL, FALSE);
    WSACleanup();
}
