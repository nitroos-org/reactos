/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Data and end of the stream arrived, the peer no longer has the connection: the data can still be read
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ws2_32.h"

/* The closing side forgets a connection whose other side stays open. After that every packet for it
 * is answered with a reset, so the reader must be able to take its data without sending one */
#define PEER_GONE_MS    25000

/* No system takes more than this from a sender while the other side does not read */
#define MAX_FILL        (64 * 1024 * 1024)

typedef struct _PAIR
{
    int ReceiveBuffer;  /* SO_RCVBUF of the reader, 0: left alone */
    SOCKET Client;
    SOCKET Server;
    int Sent;
    int Received;
} PAIR;

static char Data[64 * 1024];

static
BOOL
MakePair(PAIR *Pair)
{
    SOCKET Listener;
    struct sockaddr_in Addr;
    int Len = sizeof(Addr);
    BOOL Ret = FALSE;

    Pair->Server = INVALID_SOCKET;
    ZeroMemory(&Addr, sizeof(Addr));
    Addr.sin_family = AF_INET;
    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Pair->Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener != INVALID_SOCKET && Pair->Client != INVALID_SOCKET &&
        (!Pair->ReceiveBuffer ||
         !setsockopt(Pair->Client, SOL_SOCKET, SO_RCVBUF, (const char *)&Pair->ReceiveBuffer, sizeof(int))) &&
        !bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) &&
        !listen(Listener, 1) &&
        !getsockname(Listener, (struct sockaddr *)&Addr, &Len) &&
        !connect(Pair->Client, (struct sockaddr *)&Addr, sizeof(Addr)))
    {
        Pair->Server = accept(Listener, NULL, NULL);
        Ret = Pair->Server != INVALID_SOCKET;
    }
    if (!Ret)
        skip("Buffer %d: no connected pair: %d\n", Pair->ReceiveBuffer, WSAGetLastError());
    if (Listener != INVALID_SOCKET)
        closesocket(Listener);
    return Ret;
}

/* Sends until nothing more is taken for a while: the reader's window is shut then */
static
void
FillAndClose(PAIR *Pair)
{
    u_long NonBlocking = 1;
    int Result, Idle = 0;

    ok(!ioctlsocket(Pair->Server, FIONBIO, &NonBlocking), "FIONBIO failed: %d\n", WSAGetLastError());
    while (Idle < 5 && Pair->Sent < MAX_FILL)
    {
        Result = send(Pair->Server, Data, sizeof(Data), 0);
        if (Result > 0)
        {
            Pair->Sent += Result;
            Idle = 0;
        }
        else if (WSAGetLastError() == WSAEWOULDBLOCK)
        {
            Sleep(50);
            Idle++;
        }
        else
        {
            break;
        }
    }
    ok(Idle == 5, "Buffer %d: the connection did not fill: %d bytes, error %d\n",
       Pair->ReceiveBuffer, Pair->Sent, WSAGetLastError());
    ok(!closesocket(Pair->Server), "closesocket failed: %d\n", WSAGetLastError());
}

/* Reads up to a total of Limit bytes; the result of the last receive */
static
int
Read(PAIR *Pair, int Limit)
{
    static char Buffer[16 * 1024];
    int Result = 1;

    while (Pair->Received < Limit)
    {
        Result = recv(Pair->Client, Buffer, sizeof(Buffer), 0);
        if (Result <= 0)
            break;
        Pair->Received += Result;
        /* The answer to a packet that this read made comes before the next read */
        if (!(Pair->Received % (8 * sizeof(Buffer))))
            Sleep(10);
    }
    return Result;
}

START_TEST(readafterpeergone)
{
    PAIR Pairs[] = { { 0 }, { 256 * 1024 } };
    DWORD Timeout = 5000;
    WSADATA WsaData;
    int Result;
    UINT i;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData))
    {
        skip("WSAStartup failed\n");
        return;
    }

    for (i = 0; i < _countof(Pairs); i++)
    {
        if (!MakePair(&Pairs[i]))
            continue;
        FillAndClose(&Pairs[i]);
        ok(!setsockopt(Pairs[i].Client, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout)),
           "SO_RCVTIMEO failed: %d\n", WSAGetLastError());

        /* What the sender still held and its end arrive as soon as there is room */
        Result = Read(&Pairs[i], Pairs[i].Sent / 2);
        ok(Result > 0, "Buffer %d: receive returned %d, error %d after %d of %d bytes\n",
           Pairs[i].ReceiveBuffer, Result, WSAGetLastError(), Pairs[i].Received, Pairs[i].Sent);
    }

    Sleep(PEER_GONE_MS);

    for (i = 0; i < _countof(Pairs); i++)
    {
        if (Pairs[i].Server == INVALID_SOCKET)
            continue;
        Result = Read(&Pairs[i], MAX_FILL + 1);
        ok(Result == 0, "Buffer %d: the last receive returned %d, error %d\n",
           Pairs[i].ReceiveBuffer, Result, Result ? WSAGetLastError() : 0);
        ok(Pairs[i].Received == Pairs[i].Sent, "Buffer %d: read %d of %d bytes\n",
           Pairs[i].ReceiveBuffer, Pairs[i].Received, Pairs[i].Sent);
    }

    for (i = 0; i < _countof(Pairs); i++)
    {
        if (Pairs[i].Client != INVALID_SOCKET)
            closesocket(Pairs[i].Client);
    }
    WSACleanup();
}
