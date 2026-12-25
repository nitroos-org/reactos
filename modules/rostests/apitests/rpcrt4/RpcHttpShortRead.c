/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A call through ncacn_http fails when the server's data ends inside a packet
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The status is not measured on Windows: the row asks only that the call fails and the process goes on.
 */

#include <apitest.h>

#include <winsock2.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdce.h>
#include <rpcdcep.h>
#include <rpcndr.h>
#include "pageheap.inc"
#include "http_server.inc"

/* the first packet of the server on the channel for its data: a header of 20 bytes, one item with a time of 120 s */
static const BYTE FirstPacket[28] =
    { 5, 0, 20, 3, 0x10, 0, 0, 0, 28, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 2, 0, 0, 0, 0xc0, 0xd4, 1, 0 };

static ULONG Given;
static volatile LONG Sent;

static BOOL Answer(HTTP_SERVER *Server, SOCKET Socket, const char *Request)
{
    static const char Echo[] = "HTTP/1.1 200 Success\r\nContent-Type: application/rpc\r\nContent-Length: 20\r\n\r\n"
                               "\5\0\24\3\20\0\0\0\24\0\0\0\0\0\0\0\20\0\0\0";
    const char *Length = strstr(Request, "Content-Length: ");
    ULONG Content = Length ? strtoul(Length + 16, NULL, 10) : 0;
    char Head[200];

    if (Content > 1000)
        return TRUE; /* the client's channel: it stays open, without an answer */
    if (!Content)
    {
        send(Socket, Echo, sizeof(Echo) - 1, 0);
        return TRUE;
    }
    sprintf(Head, "HTTP/1.1 200 Success\r\nContent-Type: application/rpc\r\nContent-Length: %lu\r\n\r\n", Given);
    send(Socket, Head, strlen(Head), 0);
    send(Socket, (const char *)FirstPacket, Given, 0);
    InterlockedIncrement(&Sent);
    return TRUE;
}

START_TEST(RpcHttpShortRead)
{
    /* nothing, a part of the common header, that header alone, a part of the item, the whole packet and no other */
    static const ULONG Lengths[] = { 0, 9, 16, 24, 28 };
    HTTP_SERVER Server = { 0 };
    RPC_STATUS Status;
    unsigned i;

    if (RunUnderPageHeap("RpcHttpShortRead"))
        return;

    Server.Raw = Answer;
    for (i = 0; i < ARRAYSIZE(Lengths); i++)
    {
        Given = Lengths[i];
        Sent = 0;
        if (!HttpServerStart(&Server))
        {
            skip("port 80 of 127.0.0.1 is not free\n");
            return;
        }
        Status = HttpCall(0, NULL, NULL);
        HttpServerStop(&Server);
        ok(Status != RPC_S_OK, "%lu bytes: the call succeeded\n", Given);
        if (is_reactos())
            ok(Sent != 0, "%lu bytes: the client did not ask for the data, status %ld\n", Given, Status);
    }
}
