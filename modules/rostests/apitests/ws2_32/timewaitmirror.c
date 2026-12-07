/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A connect whose ports mirror those of a connection that this machine holds in TIME-WAIT
 *              (the new client uses the old server's port and connects to the old client's port) connects
 *              at once, over IPv4 and over IPv6 alike. The IPv6 part runs only while the stack takes IPv6 sockets
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ws2_32.h"

/* Every operation in this test ends within this time */
#define TIMEOUT_MS 5000

static const UCHAR Loopback6[16] = { 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,1 };

static
void
LoopbackAddress(int Family, USHORT PortN, SOCKADDR_STORAGE *Address, int *Length)
{
    ZeroMemory(Address, sizeof(*Address));
    if (Family == AF_INET6)
    {
        SOCKADDR_IN6_LH *Address6 = (SOCKADDR_IN6_LH *)Address;

        Address6->sin6_family = AF_INET6;
        Address6->sin6_port = PortN;
        CopyMemory(&Address6->sin6_addr, Loopback6, 16);
        *Length = sizeof(*Address6);
    }
    else
    {
        SOCKADDR_IN *Address4 = (SOCKADDR_IN *)Address;

        Address4->sin_family = AF_INET;
        Address4->sin_port = PortN;
        Address4->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        *Length = sizeof(*Address4);
    }
}

/* The port is at the same place in both address forms */
static
USHORT
PortOf(const SOCKADDR_STORAGE *Address)
{
    return ((const SOCKADDR_IN *)Address)->sin_port;
}

static
BOOL
WaitReady(SOCKET Socket, BOOL Write, DWORD Deadline)
{
    fd_set Set;
    struct timeval Timeout;
    LONG Left = (LONG)(Deadline - GetTickCount());

    if (Left <= 0)
        return FALSE;
    Timeout.tv_sec = Left / 1000;
    Timeout.tv_usec = (Left % 1000) * 1000;
    FD_ZERO(&Set);
    FD_SET(Socket, &Set);
    return select(0, Write ? NULL : &Set, Write ? &Set : NULL, NULL, &Timeout) == 1;
}

/* A new stream socket of the family, SO_REUSEADDR (the old ports are in use by connections that end), non-blocking */
static
SOCKET
NewSocket(int Family)
{
    SOCKET Socket = socket(Family, SOCK_STREAM, IPPROTO_TCP);
    BOOL Reuse = TRUE;
    u_long NonBlocking = 1;

    if (Socket == INVALID_SOCKET)
        return INVALID_SOCKET;
    if (setsockopt(Socket, SOL_SOCKET, SO_REUSEADDR, (const char *)&Reuse, sizeof(Reuse)) == SOCKET_ERROR ||
        ioctlsocket(Socket, FIONBIO, &NonBlocking) == SOCKET_ERROR)
    {
        closesocket(Socket);
        return INVALID_SOCKET;
    }
    return Socket;
}

/* Bind to the loopback address and the port (0: any); the port of a connection that is ending may be in
   use for a moment */
static
int
BindLoopback(SOCKET Socket, int Family, USHORT PortN, SOCKADDR_STORAGE *Bound)
{
    SOCKADDR_STORAGE Address;
    int Length, Try, Result = SOCKET_ERROR;

    LoopbackAddress(Family, PortN, &Address, &Length);
    for (Try = 0; Try < 40; Try++)
    {
        Result = bind(Socket, (struct sockaddr *)&Address, Length);
        if (Result == 0 || WSAGetLastError() != WSAEADDRINUSE)
            break;
        Sleep(50);
    }
    if (Result != 0)
        return SOCKET_ERROR;
    Length = sizeof(*Bound);
    return getsockname(Socket, (struct sockaddr *)Bound, &Length);
}

/* Connect a non-blocking socket; 0 or the error (WSAETIMEDOUT after the timeout) */
static
int
ConnectWithin(SOCKET Socket, int Family, USHORT PortN, DWORD *Elapsed)
{
    SOCKADDR_STORAGE Address;
    fd_set WriteSet, ExceptSet;
    struct timeval Timeout = { TIMEOUT_MS / 1000, (TIMEOUT_MS % 1000) * 1000 };
    int Length, Error, Size = sizeof(Error), Result;
    DWORD Start = GetTickCount();

    LoopbackAddress(Family, PortN, &Address, &Length);
    Result = connect(Socket, (struct sockaddr *)&Address, Length);
    if (Result == 0)
    {
        *Elapsed = GetTickCount() - Start;
        return 0;
    }
    Error = WSAGetLastError();
    if (Error != WSAEWOULDBLOCK)
        return Error;
    FD_ZERO(&WriteSet);
    FD_SET(Socket, &WriteSet);
    FD_ZERO(&ExceptSet);
    FD_SET(Socket, &ExceptSet);
    Result = select(0, NULL, &WriteSet, &ExceptSet, &Timeout);
    *Elapsed = GetTickCount() - Start;
    if (Result == 0)
        return WSAETIMEDOUT;
    if (Result == SOCKET_ERROR)
        return WSAGetLastError();
    Error = 0;
    if (getsockopt(Socket, SOL_SOCKET, SO_ERROR, (char *)&Error, &Size) == SOCKET_ERROR)
        return WSAGetLastError();
    if (Error == 0 && !FD_ISSET(Socket, &WriteSet))
        Error = WSAECONNREFUSED;
    return Error;
}

static
SOCKET
AcceptWithin(SOCKET Listener, SOCKADDR_STORAGE *Peer)
{
    DWORD Deadline = GetTickCount() + TIMEOUT_MS;
    SOCKET Socket;
    int Length;

    while (WaitReady(Listener, FALSE, Deadline))
    {
        Length = sizeof(*Peer);
        Socket = accept(Listener, (struct sockaddr *)Peer, &Length);
        if (Socket != INVALID_SOCKET || WSAGetLastError() != WSAEWOULDBLOCK)
            return Socket;
    }
    return INVALID_SOCKET;
}

/* Wait for the peer's FIN: a recv that returns 0 */
static
BOOL
ReceiveFin(SOCKET Socket)
{
    DWORD Deadline = GetTickCount() + TIMEOUT_MS;
    char Byte;
    int Result;

    while (WaitReady(Socket, FALSE, Deadline))
    {
        Result = recv(Socket, &Byte, 1, 0);
        if (Result == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)
            continue;
        return Result == 0;
    }
    return FALSE;
}

static
BOOL
Exchange(SOCKET From, SOCKET To, char Value)
{
    DWORD Deadline = GetTickCount() + TIMEOUT_MS;
    char Byte = 0;
    int Result;

    if (send(From, &Value, 1, 0) != 1)
        return FALSE;
    while (WaitReady(To, FALSE, Deadline))
    {
        Result = recv(To, &Byte, 1, 0);
        if (Result == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)
            continue;
        return Result == 1 && Byte == Value;
    }
    return FALSE;
}

static
void
Test_MirroredPorts(int Family)
{
    const char *Name = Family == AF_INET6 ? "IPv6" : "IPv4";
    SOCKET Listener1 = INVALID_SOCKET, Listener2 = INVALID_SOCKET, Client1 = INVALID_SOCKET;
    SOCKET Client2 = INVALID_SOCKET, Server1 = INVALID_SOCKET, Server2 = INVALID_SOCKET;
    SOCKADDR_STORAGE ServerAddress1, ClientAddress1, Peer;
    SOCKADDR_STORAGE Bound;
    USHORT ServerPortN, ClientPortN;
    DWORD Elapsed = 0;
    int Result, Try;

    Listener1 = NewSocket(Family);
    Client1 = NewSocket(Family);
    if (Listener1 == INVALID_SOCKET || Client1 == INVALID_SOCKET ||
        BindLoopback(Listener1, Family, 0, &ServerAddress1) == SOCKET_ERROR ||
        listen(Listener1, 5) == SOCKET_ERROR ||
        BindLoopback(Client1, Family, 0, &ClientAddress1) == SOCKET_ERROR)
    {
        skip("%s: setup failed: %d\n", Name, WSAGetLastError());
        goto Cleanup;
    }
    ServerPortN = PortOf(&ServerAddress1);
    ClientPortN = PortOf(&ClientAddress1);

    /* The first connection: client port X to server port Y. The client closes first, so its end goes to
       TIME-WAIT; the server closes after it and its port is free again */
    Result = ConnectWithin(Client1, Family, ServerPortN, &Elapsed);
    if (Result != 0 || (Server1 = AcceptWithin(Listener1, &Peer)) == INVALID_SOCKET)
    {
        skip("%s: the first connection failed: connect %d, accept %d\n", Name, Result, WSAGetLastError());
        goto Cleanup;
    }
    Result = closesocket(Client1);
    Client1 = INVALID_SOCKET;
    ok(Result == 0, "%s: closesocket failed: %d\n", Name, WSAGetLastError());
    if (!ReceiveFin(Server1))
    {
        ok(0, "%s: the server did not see the client's FIN\n", Name);
        goto Cleanup;
    }
    closesocket(Server1);
    Server1 = INVALID_SOCKET;
    closesocket(Listener1);
    Listener1 = INVALID_SOCKET;

    /* The mirror image: a new listener on X, and a new client from Y that connects to X. The SYN meets the
       TIME-WAIT of the old client's end with these very ports */
    Listener2 = NewSocket(Family);
    Client2 = NewSocket(Family);
    if (Listener2 == INVALID_SOCKET || Client2 == INVALID_SOCKET ||
        BindLoopback(Listener2, Family, ClientPortN, &Bound) == SOCKET_ERROR ||
        listen(Listener2, 5) == SOCKET_ERROR)
    {
        skip("%s: the listener on the old client port failed: %d\n", Name, WSAGetLastError());
        goto Cleanup;
    }
    /* The new connection has the 4-tuple of the old server end too: while that end has not left LAST-ACK (a loaded
       machine acknowledges late) the connect answers WSAEADDRINUSE, as it does for any 4-tuple in use. Try again
       with a new socket for a moment */
    for (Try = 0; Try < 40; Try++)
    {
        Result = BindLoopback(Client2, Family, ServerPortN, &Bound);
        ok(Result == 0, "%s: bind to the old server port failed: %d\n", Name, WSAGetLastError());
        if (Result != 0)
            goto Cleanup;

        Result = ConnectWithin(Client2, Family, ClientPortN, &Elapsed);
        if (Result != WSAEADDRINUSE)
            break;
        closesocket(Client2);
        Sleep(50);
        Client2 = NewSocket(Family);
        if (Client2 == INVALID_SOCKET)
            goto Cleanup;
    }
    ok(Result == 0, "%s: the connect with the mirrored ports failed: %d after %lu ms\n", Name, Result, Elapsed);
    if (Result != 0)
        goto Cleanup;
    Server2 = AcceptWithin(Listener2, &Peer);
    ok(Server2 != INVALID_SOCKET, "%s: accept failed: %d\n", Name, WSAGetLastError());
    if (Server2 == INVALID_SOCKET)
        goto Cleanup;
    ok(PortOf(&Peer) == ServerPortN, "%s: accepted peer port %u, expected %u\n", Name,
       ntohs(PortOf(&Peer)), ntohs(ServerPortN));

    /* The new connection carries data both ways */
    ok(Exchange(Server2, Client2, 's'), "%s: the client did not receive the server's byte\n", Name);
    ok(Exchange(Client2, Server2, 'c'), "%s: the server did not receive the client's byte\n", Name);

Cleanup:
    if (Server2 != INVALID_SOCKET)
        closesocket(Server2);
    if (Server1 != INVALID_SOCKET)
        closesocket(Server1);
    if (Client2 != INVALID_SOCKET)
        closesocket(Client2);
    if (Client1 != INVALID_SOCKET)
        closesocket(Client1);
    if (Listener2 != INVALID_SOCKET)
        closesocket(Listener2);
    if (Listener1 != INVALID_SOCKET)
        closesocket(Listener1);
}

START_TEST(timewaitmirror)
{
    WSADATA WsaData;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }

    Test_MirroredPorts(AF_INET);
    if (Ipv6SocketsOn())
        Test_MirroredPorts(AF_INET6);
    else
        skip("The stack takes no IPv6 sockets\n");

    WSACleanup();
}
