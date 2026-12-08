/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     WSAEventSelect of a socket whose connect was over before the selection: a client socket
 *              reports FD_CONNECT and FD_WRITE, an accepted socket FD_WRITE only (measured on Windows 10)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ws2_32.h"

static
void
SelectAndTrace(SOCKET Socket, const char *What, BOOL ExpectConnect)
{
    WSAEVENT Event = WSACreateEvent();
    WSANETWORKEVENTS Events;
    DWORD Wait;

    ok(Event != WSA_INVALID_EVENT, "WSACreateEvent failed %d\n", WSAGetLastError());
    ok_int(WSAEventSelect(Socket, Event, FD_CONNECT | FD_WRITE | FD_READ | FD_CLOSE), 0);
    Wait = WaitForSingleObject(Event, 2000);
    ok(Wait == WAIT_OBJECT_0, "%s: no event after the selection (wait %lu)\n", What, Wait);
    ZeroMemory(&Events, sizeof(Events));
    ok_int(WSAEnumNetworkEvents(Socket, Event, &Events), 0);
    trace("%s: events 0x%lx (FD_CONNECT %s, FD_WRITE %s), connect error %d\n", What, Events.lNetworkEvents,
          (Events.lNetworkEvents & FD_CONNECT) ? "set" : "not set",
          (Events.lNetworkEvents & FD_WRITE) ? "set" : "not set", Events.iErrorCode[FD_CONNECT_BIT]);
    ok((Events.lNetworkEvents & FD_WRITE) != 0, "%s: FD_WRITE not set, events 0x%lx\n", What, Events.lNetworkEvents);
    /* A socket that connected reports FD_CONNECT with FD_WRITE, an accepted socket FD_WRITE only */
    ok_hex(Events.lNetworkEvents, ExpectConnect ? (FD_CONNECT | FD_WRITE) : FD_WRITE);
    ok_int(Events.iErrorCode[FD_CONNECT_BIT], 0);
    ok_int(WSAEventSelect(Socket, NULL, 0), 0);
    WSACloseEvent(Event);
}

START_TEST(eventselectconnect)
{
    WSADATA WsaData;
    SOCKET Listener, Client, Accepted;
    struct sockaddr_in Address;
    int Length = sizeof(Address);
    ULONG NonBlocking = 1;
    fd_set Writable;
    TIMEVAL Timeout = { 5, 0 };

    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }

    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok_int(bind(Listener, (struct sockaddr *)&Address, sizeof(Address)), 0);
    ok_int(listen(Listener, 4), 0);
    ok_int(getsockname(Listener, (struct sockaddr *)&Address, &Length), 0);

    /* Blocking connect, then the selection */
    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok_int(connect(Client, (struct sockaddr *)&Address, sizeof(Address)), 0);
    Accepted = accept(Listener, NULL, NULL);
    ok(Accepted != INVALID_SOCKET, "accept failed %d\n", WSAGetLastError());
    SelectAndTrace(Client, "blocking connect, then the selection", TRUE);
    SelectAndTrace(Accepted, "accepted socket", FALSE);
    closesocket(Accepted);
    closesocket(Client);

    /* Non-blocking connect, finished (select), then the selection */
    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok_int(ioctlsocket(Client, FIONBIO, &NonBlocking), 0);
    ok_int(connect(Client, (struct sockaddr *)&Address, sizeof(Address)), SOCKET_ERROR);
    ok_int(WSAGetLastError(), WSAEWOULDBLOCK);
    FD_ZERO(&Writable);
    FD_SET(Client, &Writable);
    ok_int(select(0, NULL, &Writable, NULL, &Timeout), 1);
    Accepted = accept(Listener, NULL, NULL);
    ok(Accepted != INVALID_SOCKET, "accept failed %d\n", WSAGetLastError());
    SelectAndTrace(Client, "non-blocking connect finished, then the selection", TRUE);
    closesocket(Accepted);
    closesocket(Client);

    /* Selection first, then a non-blocking connect */
    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok_int(ioctlsocket(Client, FIONBIO, &NonBlocking), 0);
    {
        WSAEVENT Event = WSACreateEvent();
        WSANETWORKEVENTS Events;

        ok_int(WSAEventSelect(Client, Event, FD_CONNECT | FD_WRITE | FD_READ | FD_CLOSE), 0);
        ok_int(connect(Client, (struct sockaddr *)&Address, sizeof(Address)), SOCKET_ERROR);
        ok_int(WSAGetLastError(), WSAEWOULDBLOCK);
        ok(WaitForSingleObject(Event, 5000) == WAIT_OBJECT_0, "no event after the connect\n");
        Accepted = accept(Listener, NULL, NULL);
        ok(Accepted != INVALID_SOCKET, "accept failed %d\n", WSAGetLastError());
        ZeroMemory(&Events, sizeof(Events));
        ok_int(WSAEnumNetworkEvents(Client, Event, &Events), 0);
        ok_hex(Events.lNetworkEvents, FD_CONNECT | FD_WRITE);
        ok_int(Events.iErrorCode[FD_CONNECT_BIT], 0);
        WSACloseEvent(Event);
    }
    closesocket(Accepted);
    closesocket(Client);

    closesocket(Listener);
    WSACleanup();
}
