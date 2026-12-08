/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     A stream socket whose peer does not read is not writable once a send would fail: select() (write set),
 *              WSAPoll(POLLWRNORM) and WSAEventSelect(FD_WRITE) agree with the send. A send that fails with
 *              WSAEWOULDBLOCK leaves the socket not writable, its FD_WRITE is signalled only when the peer has read
 *              what was sent (and with error 0), and then select, WSAPoll and send succeed again. A send never
 *              fails with WSAEWOULDBLOCK right after select() reported the socket writable.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values are what Windows 10 22H2 does (loopback pair, the peer never reads): the amount of data
 * that is taken before the socket is full is not one of them.
 */

#include "ws2_32.h"

#define CHUNK 1024
#define CAP (64L * 1024 * 1024)

#ifndef POLLWRNORM
#define POLLWRNORM  0x0010
typedef struct pollfd
{
    SOCKET fd;
    SHORT events;
    SHORT revents;
} WSAPOLLFD, *PWSAPOLLFD, *LPWSAPOLLFD;
#endif

static int (WINAPI *pWSAPoll)(WSAPOLLFD *, ULONG, INT);

static void MakePair(SOCKET *Client, SOCKET *Server)
{
    SOCKET Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in Address;
    int Length = sizeof(Address), Result;

    *Client = INVALID_SOCKET;
    *Server = INVALID_SOCKET;
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Result = bind(Listener, (struct sockaddr *)&Address, sizeof(Address));
    ok(Result == 0, "bind failed: %d\n", WSAGetLastError());
    Result = listen(Listener, 1);
    ok(Result == 0, "listen failed: %d\n", WSAGetLastError());
    Result = getsockname(Listener, (struct sockaddr *)&Address, &Length);
    ok(Result == 0, "getsockname failed: %d\n", WSAGetLastError());
    *Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Result = connect(*Client, (struct sockaddr *)&Address, sizeof(Address));
    ok(Result == 0, "connect failed: %d\n", WSAGetLastError());
    *Server = accept(Listener, NULL, NULL);
    ok(*Server != INVALID_SOCKET, "accept failed: %d\n", WSAGetLastError());
    closesocket(Listener);
}

static int SelectWrite(SOCKET s, long Seconds)
{
    fd_set Write;
    struct timeval Timeout;

    FD_ZERO(&Write);
    FD_SET(s, &Write);
    Timeout.tv_sec = Seconds;
    Timeout.tv_usec = 0;
    return select(0, NULL, &Write, NULL, &Timeout);
}

static int PollWrite(SOCKET s, int Milliseconds)
{
    WSAPOLLFD Fd;
    int Result;

    if (!pWSAPoll)
        return -1;
    Fd.fd = s;
    Fd.events = POLLWRNORM;
    Fd.revents = 0;
    Result = pWSAPoll(&Fd, 1, Milliseconds);
    return (Result > 0 && (Fd.revents & POLLWRNORM)) ? 1 : 0;
}

/* Sends while select() reports the socket writable: the send never fails, and the loop ends by select */
static void test_SelectDriven(void)
{
    SOCKET Client, Server;
    char Buffer[CHUNK];
    u_long NonBlocking = 1;
    long Bytes = 0;
    int Sends = 0, Result, Failed = 0;

    memset(Buffer, 1, sizeof(Buffer));
    MakePair(&Client, &Server);
    ioctlsocket(Client, FIONBIO, &NonBlocking);
    for (;;)
    {
        Result = SelectWrite(Client, 1);
        if (Result <= 0)
            break;
        Result = send(Client, Buffer, CHUNK, 0);
        if (Result < 0)
        {
            Failed = WSAGetLastError();
            break;
        }
        Sends++;
        Bytes += Result;
        if (Bytes > CAP)
            break;
    }
    ok(Failed == 0, "a send failed with %d after select reported the socket writable (%d sends)\n", Failed, Sends);
    ok(Bytes <= CAP, "the socket was still writable after %ld bytes\n", Bytes);
    ok(Sends > 0, "the socket was never writable\n");
    closesocket(Client);
    closesocket(Server);
}

/* After a send that succeeded (Sent bytes, or -1 for none): sends until the next failure; returns the bytes taken */
static long Reblock(SOCKET Client, const char *Buffer, int Sent)
{
    long Bytes = 0;
    int Result = Sent;

    while (Result >= 0 && Bytes <= CAP)
    {
        Bytes += Result;
        Result = send(Client, Buffer, CHUNK, 0);
    }
    return Bytes;
}

/* Sends until one fails: select, WSAPoll and FD_WRITE say not writable; after the peer has read it all, they say writable */
static void test_FailedSend(void)
{
    SOCKET Client, Server;
    char Buffer[CHUNK], Read[65536];
    u_long NonBlocking = 1;
    long Bytes = 0, Got = 0;
    int Result, Error, Retry, i;
    WSAEVENT Event;
    WSANETWORKEVENTS Network;

    memset(Buffer, 1, sizeof(Buffer));
    MakePair(&Client, &Server);
    ioctlsocket(Client, FIONBIO, &NonBlocking);
    for (;;)
    {
        Result = send(Client, Buffer, CHUNK, 0);
        if (Result < 0)
            break;
        Bytes += Result;
        if (Bytes > CAP)
            break;
    }
    Error = WSAGetLastError();
    ok(Result < 0 && Error == WSAEWOULDBLOCK, "send: %d, error %d, expected WSAEWOULDBLOCK (%ld bytes)\n", Result, Error, Bytes);
    if (Result >= 0)
    {
        closesocket(Client);
        closesocket(Server);
        return;
    }

    /* The peer's window can open on its own while it does not read: a socket reported writable is then writable
     * for real, so the send that follows must succeed */
    for (i = 0; i < 3; i++)
    {
        Result = SelectWrite(Client, 0);
        if (Result != 0)
        {
            Result = send(Client, Buffer, CHUNK, 0);
            ok(Result >= 0, "select(write, 0 s) reported the socket writable, but a send fails (%d)\n", WSAGetLastError());
            Bytes += Reblock(Client, Buffer, Result);
        }
    }
    Result = SelectWrite(Client, 1);
    if (Result != 0)
    {
        Result = send(Client, Buffer, CHUNK, 0);
        ok(Result >= 0, "select(write, 1 s) reported the socket writable, but a send fails (%d)\n", WSAGetLastError());
        Bytes += Reblock(Client, Buffer, Result);
    }
    Result = PollWrite(Client, 0);
    if (Result > 0)
    {
        Result = send(Client, Buffer, CHUNK, 0);
        ok(Result >= 0, "WSAPoll(POLLWRNORM) reported the socket writable, but a send fails (%d)\n", WSAGetLastError());
        Bytes += Reblock(Client, Buffer, Result);
    }
    else
        ok(Result == 0 || (Result == -1 && !pWSAPoll), "WSAPoll(POLLWRNORM) after the failed send: %d\n", Result);
    Result = send(Client, Buffer, CHUNK, 0);
    Error = WSAGetLastError();
    ok(Result < 0 && Error == WSAEWOULDBLOCK, "another send: %d, error %d\n", Result, Error);

    Event = WSACreateEvent();
    Result = WSAEventSelect(Client, Event, FD_WRITE | FD_CLOSE);
    ok(Result == 0, "WSAEventSelect failed: %d\n", WSAGetLastError());
    /* (a first FD_WRITE of the registration, if any, was for a writable socket: not for this one) */
    Result = WSAWaitForMultipleEvents(1, &Event, FALSE, 500, FALSE);
    if (Result != WSA_WAIT_TIMEOUT)
    {
        /* The peer's window can open on its own while it does not read: FD_WRITE is then right if a send succeeds */
        ok(Result == WSA_WAIT_EVENT_0, "wait for FD_WRITE: %d\n", Result);
        Result = send(Client, Buffer, CHUNK, 0);
        ok(Result >= 0, "FD_WRITE signalled while the peer does not read, and a send fails (%d)\n", WSAGetLastError());
        Bytes += Reblock(Client, Buffer, Result);
        WSAResetEvent(Event);
    }

    /* The peer reads everything that was sent */
    ioctlsocket(Server, FIONBIO, &NonBlocking);
    for (Retry = 0; Got < Bytes && Retry < 400; )
    {
        Result = recv(Server, Read, sizeof(Read), 0);
        if (Result > 0)
        {
            Got += Result;
            Retry = 0;
        }
        else
        {
            Sleep(50);
            Retry++;
        }
    }
    ok(Got == Bytes, "the peer read %ld of %ld bytes\n", Got, Bytes);

    Result = WSAWaitForMultipleEvents(1, &Event, FALSE, 5000, FALSE);
    ok(Result == WSA_WAIT_EVENT_0, "FD_WRITE was not signalled after the peer read: %d\n", Result);
    if (Result == WSA_WAIT_EVENT_0)
    {
        ZeroMemory(&Network, sizeof(Network));
        Result = WSAEnumNetworkEvents(Client, Event, &Network);
        ok(Result == 0, "WSAEnumNetworkEvents failed: %d\n", WSAGetLastError());
        ok(Network.lNetworkEvents == FD_WRITE, "events 0x%lx, expected FD_WRITE\n", Network.lNetworkEvents);
        ok(Network.iErrorCode[FD_WRITE_BIT] == 0, "FD_WRITE error %d\n", Network.iErrorCode[FD_WRITE_BIT]);
    }
    WSAEventSelect(Client, Event, 0);
    WSACloseEvent(Event);
    ioctlsocket(Client, FIONBIO, &NonBlocking);

    Result = SelectWrite(Client, 1);
    ok(Result == 1, "select(write) after the peer read: %d\n", Result);
    Result = PollWrite(Client, 0);
    ok(Result == 1 || (Result == -1 && !pWSAPoll), "WSAPoll(POLLWRNORM) after the peer read: %d\n", Result);
    Result = send(Client, Buffer, CHUNK, 0);
    ok(Result == CHUNK, "send after the peer read: %d, error %d\n", Result, WSAGetLastError());

    closesocket(Client);
    closesocket(Server);
}

START_TEST(selectsendfull)
{
    WSADATA WsaData;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }

    pWSAPoll = (void *)GetProcAddress(GetModuleHandleA("ws2_32.dll"), "WSAPoll");
    if (!pWSAPoll)
        skip("WSAPoll is not available\n");

    test_SelectDriven();
    test_FailedSend();

    WSACleanup();
}
