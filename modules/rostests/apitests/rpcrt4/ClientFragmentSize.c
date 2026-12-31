/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The fragment sizes in a bind_ack: too small ones fail the bind, others limit what the client sends
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A server on a socket of the test answers the bind of the client with a bind_ack that names the fragment sizes of the
 * row. Sizes below the 1432 bytes that every implementation must be able to receive are a protocol error, and the client
 * sends nothing more. With a valid size a large request arrives whole, in fragments that are no larger than what the
 * server said it receives.
 */

#include <apitest.h>

#include <stdio.h>
#include <winsock2.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>

#define PKT_REQUEST     0
#define PKT_RESPONSE    2
#define PKT_BIND_ACK    12

#define FLAG_FIRST      1
#define FLAG_LAST       2

#define REQUEST_SIZE    12000
#define OFFERED_SIZE    5840    /* the size the client names in its bind */

static const RPC_SYNTAX_IDENTIFIER NdrSyntax =
{
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
};

typedef struct
{
    SOCKET Listener;
    USHORT MaxTransmit, MaxReceive;     /* the sizes in the bind_ack */
    ULONG Offered;                      /* the smaller size in the bind */
    ULONG Fragments, Largest;           /* of the request */
    ULONG Received;                     /* data bytes of the request */
    BOOL DataCorrect, FlagsCorrect;
    ULONG BytesAfterAck;
} SERVER;

static BOOL ReadAll(SOCKET Socket, BYTE *Buffer, ULONG Length, ULONG *Total)
{
    ULONG Got = 0;

    while (Got < Length)
    {
        int Ret = recv(Socket, (char *)Buffer + Got, Length - Got, 0);
        if (Ret <= 0)
            return FALSE;
        Got += Ret;
        if (Total)
            *Total += Ret;
    }
    return TRUE;
}

static BOOL ReadPdu(SOCKET Socket, BYTE *Pdu, ULONG *Total)
{
    ULONG Length;

    if (!ReadAll(Socket, Pdu, 16, Total))
        return FALSE;
    Length = *(USHORT *)(Pdu + 8);
    return Length >= 16 && ReadAll(Socket, Pdu + 16, Length - 16, Total);
}

static void PutHeader(BYTE *Pdu, BYTE Type, USHORT Length, ULONG CallId)
{
    memset(Pdu, 0, Length);
    Pdu[0] = 5;
    Pdu[2] = Type;
    Pdu[3] = FLAG_FIRST | FLAG_LAST;
    Pdu[4] = 0x10;
    *(USHORT *)(Pdu + 8) = Length;
    *(ULONG *)(Pdu + 12) = CallId;
}

static BYTE Pattern(ULONG Index)
{
    return (BYTE)(Index * 7 + 3);
}

static DWORD WINAPI ServerThread(PVOID Param)
{
    SERVER *Server = Param;
    BYTE *Pdu = HeapAlloc(GetProcessHeap(), 0, 65536), Answer[64];
    SOCKET Socket = accept(Server->Listener, NULL, NULL);
    DWORD Timeout = 10000;
    ULONG i;

    if (Socket == INVALID_SOCKET)
        goto done;
    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));

    if (!ReadPdu(Socket, Pdu, NULL))
        goto done;
    Server->Offered = min(*(USHORT *)(Pdu + 16), *(USHORT *)(Pdu + 18));

    /* 24 bytes of header, no secondary address (its length and padding), one accepted result */
    PutHeader(Answer, PKT_BIND_ACK, 24 + 4 + 4 + 4 + 20, *(ULONG *)(Pdu + 12));
    *(USHORT *)(Answer + 16) = Server->MaxTransmit;
    *(USHORT *)(Answer + 18) = Server->MaxReceive;
    *(ULONG *)(Answer + 20) = 1;
    Answer[28] = 1;
    memcpy(Answer + 36, &NdrSyntax, sizeof(NdrSyntax));
    send(Socket, (const char *)Answer, *(USHORT *)(Answer + 8), 0);

    Server->DataCorrect = Server->FlagsCorrect = TRUE;
    for (;;)
    {
        ULONG Length, Header = 24;
        BOOL First, Last;

        if (!ReadPdu(Socket, Pdu, &Server->BytesAfterAck))
            goto done;
        if (Pdu[2] != PKT_REQUEST)
            goto done;
        Length = *(USHORT *)(Pdu + 8);
        First = (Pdu[3] & FLAG_FIRST) != 0;
        Last = (Pdu[3] & FLAG_LAST) != 0;
        if (First != (Server->Fragments == 0))
            Server->FlagsCorrect = FALSE;
        Server->Fragments++;
        Server->Largest = max(Server->Largest, Length);
        for (i = Header; i < Length; i++)
        {
            if (Pdu[i] != Pattern(Server->Received++))
                Server->DataCorrect = FALSE;
        }
        if (Last)
            break;
        /* a client that makes no progress is not waited for */
        if (Server->Fragments > 2 * REQUEST_SIZE)
            goto done;
    }

    PutHeader(Answer, PKT_RESPONSE, 24 + 4, *(ULONG *)(Pdu + 12));
    *(ULONG *)(Answer + 16) = 4;
    *(ULONG *)(Answer + 24) = Server->Received;
    send(Socket, (const char *)Answer, 28, 0);
    /* until the client goes; it may also keep the connection for a next call */
    Timeout = 500;
    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));
    ReadPdu(Socket, Pdu, NULL);

done:
    if (Socket != INVALID_SOCKET)
        closesocket(Socket);
    HeapFree(GetProcessHeap(), 0, Pdu);
    return 0;
}

static RPC_STATUS Call(USHORT Port, ULONG *Answer)
{
    static RPC_CLIENT_INTERFACE ClientIf;
    static const GUID InterfaceGuid = { 0x5ec0ad41, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 1 } };
    char String[64];
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_MESSAGE Msg;
    RPC_STATUS Status;
    ULONG i;

    ClientIf.Length = sizeof(ClientIf);
    ClientIf.InterfaceId.SyntaxGUID = InterfaceGuid;
    ClientIf.InterfaceId.SyntaxVersion.MajorVersion = 1;
    ClientIf.TransferSyntax = NdrSyntax;

    *Answer = 0;
    sprintf(String, "ncacn_ip_tcp:127.0.0.1[%u]", Port);
    Status = RpcBindingFromStringBindingA((RPC_CSTR)String, &Binding);
    ok_eq_hex(Status, RPC_S_OK);

    memset(&Msg, 0, sizeof(Msg));
    Msg.Handle = Binding;
    Msg.RpcInterfaceInformation = &ClientIf;
    Msg.DataRepresentation = 0x10;
    Msg.BufferLength = REQUEST_SIZE;
    Status = I_RpcGetBuffer(&Msg);
    if (Status == RPC_S_OK)
    {
        for (i = 0; i < REQUEST_SIZE; i++)
            ((BYTE *)Msg.Buffer)[i] = Pattern(i);
        Status = I_RpcSendReceive(&Msg);
        if (Status == RPC_S_OK)
        {
            if (Msg.BufferLength >= sizeof(ULONG))
                *Answer = *(ULONG *)Msg.Buffer;
            I_RpcFreeBuffer(&Msg);
        }
    }
    RpcBindingFree(&Binding);
    return Status;
}

static void Row(USHORT MaxTransmit, USHORT MaxReceive, BOOL Accepted)
{
    SERVER Server;
    struct sockaddr_in Address;
    int Length = sizeof(Address);
    HANDLE Thread;
    RPC_STATUS Status;
    ULONG Answer;

    memset(&Server, 0, sizeof(Server));
    Server.MaxTransmit = MaxTransmit;
    Server.MaxReceive = MaxReceive;
    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Server.Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (bind(Server.Listener, (struct sockaddr *)&Address, sizeof(Address)) || listen(Server.Listener, 1) ||
        getsockname(Server.Listener, (struct sockaddr *)&Address, &Length))
    {
        ok(0, "no socket for the server (%d)\n", WSAGetLastError());
        closesocket(Server.Listener);
        return;
    }
    Thread = CreateThread(NULL, 0, ServerThread, &Server, 0, NULL);
    Status = Call(ntohs(Address.sin_port), &Answer);
    /* an idle connection of the client ends with the wait of the server, at the latest */
    ok(WaitForSingleObject(Thread, 30000) == WAIT_OBJECT_0, "the server did not end\n");
    CloseHandle(Thread);
    closesocket(Server.Listener);

    ok(Server.Offered == OFFERED_SIZE, "the bind offers fragments of %lu\n", Server.Offered);
    if (!Accepted)
    {
        ok(Status == RPC_S_PROTOCOL_ERROR, "sizes %u %u: status %ld\n", MaxTransmit, MaxReceive, (long)Status);
        ok(Server.BytesAfterAck == 0, "sizes %u %u: the client sent %lu bytes more\n", MaxTransmit, MaxReceive,
           Server.BytesAfterAck);
        return;
    }
    ok(Status == RPC_S_OK, "sizes %u %u: status %ld\n", MaxTransmit, MaxReceive, (long)Status);
    ok(Answer == REQUEST_SIZE, "sizes %u %u: the answer is %lu\n", MaxTransmit, MaxReceive, Answer);
    ok(Server.Received == REQUEST_SIZE && Server.DataCorrect && Server.FlagsCorrect,
       "sizes %u %u: %lu bytes received, data %d, flags %d\n", MaxTransmit, MaxReceive, Server.Received,
       Server.DataCorrect, Server.FlagsCorrect);
    ok(Server.Fragments > 1, "sizes %u %u: %lu fragments\n", MaxTransmit, MaxReceive, Server.Fragments);
    ok(Server.Largest <= min(MaxReceive, OFFERED_SIZE), "sizes %u %u: a fragment of %lu bytes\n", MaxTransmit, MaxReceive,
       Server.Largest);
    trace("sizes %u %u: %lu fragments, the largest %lu\n", MaxTransmit, MaxReceive, Server.Fragments, Server.Largest);
}

START_TEST(ClientFragmentSize)
{
    WSADATA Wsa;

    if (WSAStartup(MAKEWORD(2, 2), &Wsa))
    {
        skip("no sockets\n");
        return;
    }
    Row(0, 0, FALSE);
    Row(8, 8, FALSE);
    Row(23, 23, FALSE);
    Row(24, 24, FALSE);
    Row(30, 30, FALSE);
    Row(40, 40, FALSE);
    Row(1431, 1431, FALSE);
    Row(OFFERED_SIZE, 30, FALSE);
    Row(30, OFFERED_SIZE, FALSE);

    Row(1432, 1432, TRUE);
    Row(OFFERED_SIZE, 1432, TRUE);
    Row(1432, OFFERED_SIZE, TRUE);
    Row(4280, 4280, TRUE);
    Row(OFFERED_SIZE, OFFERED_SIZE, TRUE);
    Row(65535, 65535, TRUE);
    WSACleanup();
}
