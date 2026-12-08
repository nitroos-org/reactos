/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     WSAEventSelect of a socket whose connect was over before the selection: FD_WRITE is set
 *              and the result is traced for FD_CONNECT. What Windows reports for FD_CONNECT here is NOT
 *              measured (WSAAsyncSelect is: FD_WRITE only), so FD_CONNECT is not checked.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ws2_32.h"

static
void
SelectAndTrace(SOCKET Socket, const char *What)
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
    SelectAndTrace(Client, "blocking connect, then the selection");
    SelectAndTrace(Accepted, "accepted socket");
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
    SelectAndTrace(Client, "non-blocking connect finished, then the selection");
    closesocket(Accepted);
    closesocket(Client);

    closesocket(Listener);
    WSACleanup();
}
