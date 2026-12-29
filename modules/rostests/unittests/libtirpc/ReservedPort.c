/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The port a TCP client connects from
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "client.h"

#define FIRST 665
#define LAST  1023

/* Connects, gives the client's port as the server sees it */
static CLIENT *ConnectFrom(SOCKET Listener, struct sockaddr_in *Address, SOCKET *Server, USHORT *Port)
{
    struct sockaddr_in Peer;
    int Length = sizeof(Peer);
    CLIENT *Client = Connect(Address, NULL, NULL);

    *Port = 0;
    *Server = INVALID_SOCKET;
    if (!Client)
        return NULL;
    *Server = accept(Listener, (struct sockaddr *)&Peer, &Length);
    ok(*Server != INVALID_SOCKET, "accept failed, error %d\n", WSAGetLastError());
    *Port = ntohs(Peer.sin_port);
    return Client;
}

START_TEST(ReservedPort)
{
    static SOCKET Taken[LAST - FIRST + 1];
    static USHORT Seen[LAST + 1];
    struct sockaddr_in Address, Any;
    SOCKET Listener, Server, Server2;
    CLIENT *Client, *Client2;
    USHORT Port, Port2;
    WSADATA Data;
    ULONG i, Count = 0, Free = 100;

    ok(!WSAStartup(MAKEWORD(2, 2), &Data), "WSAStartup failed\n");
    Listener = Listen(&Address);
    if (Listener == INVALID_SOCKET)
        return;

    /* Two connections at the same time */
    Client = ConnectFrom(Listener, &Address, &Server, &Port);
    Client2 = ConnectFrom(Listener, &Address, &Server2, &Port2);
    ok(Port >= FIRST && Port <= LAST, "Port %u\n", Port);
    ok(Port2 >= FIRST && Port2 <= LAST, "Port %u\n", Port2);
    ok(Port != Port2, "Both from port %u\n", Port);
    if (Port <= LAST)
        Seen[Port] = 1;
    if (Port2 <= LAST)
        Seen[Port2] = 1;
    if (Client2)
        clnt_destroy(Client2);
    closesocket(Server2);
    if (Client)
        clnt_destroy(Client);
    closesocket(Server);

    /* A connection again and again: another port than the ones before */
    for (i = 0; i < 20; i++)
    {
        Client = ConnectFrom(Listener, &Address, &Server, &Port);
        ok(Port >= FIRST && Port <= LAST, "%lu: port %u\n", i, Port);
        if (Port <= LAST)
        {
            ok(!Seen[Port], "%lu: port %u again\n", i, Port);
            Seen[Port] = 1;
        }
        if (Client)
            clnt_destroy(Client);
        closesocket(Server);
    }

    /* All ports taken but one, then all of them. Not one from above: it can still wait for the end of its connection */
    while (Seen[FIRST + Free])
        Free++;
    memset(&Any, 0, sizeof(Any));
    Any.sin_family = AF_INET;
    for (i = 0; i < _countof(Taken); i++)
    {
        Taken[i] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        Any.sin_port = htons((USHORT)(FIRST + i));
        if (!bind(Taken[i], (struct sockaddr *)&Any, sizeof(Any)))
            Count++;
    }
    trace("%lu of %u ports taken here\n", Count, (UINT)_countof(Taken));
    closesocket(Taken[Free]);
    Client = ConnectFrom(Listener, &Address, &Server, &Port);
    ok(Port == FIRST + Free, "Port %u, expected %lu\n", Port, FIRST + Free);
    Client2 = ConnectFrom(Listener, &Address, &Server2, &Port2);
    ok(Port2 > LAST, "Port %u with no low one free\n", Port2);
    if (Client2)
        clnt_destroy(Client2);
    closesocket(Server2);
    if (Client)
        clnt_destroy(Client);
    closesocket(Server);

    for (i = 0; i < _countof(Taken); i++)
        if (i != Free)
            closesocket(Taken[i]);
    closesocket(Listener);
    WSACleanup();
}
