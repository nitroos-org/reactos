/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     An RPC client over TCP to a port of this machine
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <apitest.h>
#include <wintirpc.h>
#include <netconfig.h>
#include <rpc/rpc.h>

/* A listener on a free port of 127.0.0.1 */
static inline SOCKET Listen(struct sockaddr_in *Address)
{
    int Length = sizeof(*Address);
    SOCKET Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

    memset(Address, 0, sizeof(*Address));
    Address->sin_family = AF_INET;
    Address->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(Socket, (struct sockaddr *)Address, sizeof(*Address)) ||
        listen(Socket, 5) ||
        getsockname(Socket, (struct sockaddr *)Address, &Length))
    {
        ok(0, "No listener, error %d\n", WSAGetLastError());
        closesocket(Socket);
        return INVALID_SOCKET;
    }
    return Socket;
}

static inline CLIENT *Connect(struct sockaddr_in *Address,
                              int (*CallbackXdr)(void *, void *),
                              int (*Callback)(void *, void *, void **))
{
    static struct netconfig Tcp = { "tcp", NC_TPI_COTS_ORD, NC_VISIBLE, NC_INET, NC_TCP, "-" };
    struct netbuf Server;
    CLIENT *Client;

    Server.maxlen = Server.len = sizeof(*Address);
    Server.buf = Address;
    Client = clnt_tli_create(RPC_ANYFD, &Tcp, &Server, 100003, 4, 0, 0, CallbackXdr, Callback, Callback ? &Tcp : NULL);
    ok(Client != NULL, "No client%s\n", clnt_spcreateerror(""));
    return Client;
}
