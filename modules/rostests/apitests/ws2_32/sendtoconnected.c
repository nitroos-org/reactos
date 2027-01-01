/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     sendto and WSASendTo on a connected datagram socket, with and without an address
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The documented behaviour is that an address given to a connected datagram socket is used for that datagram.
 * What a call without an address does there is NOT MEASURED on Windows; the lines marked so wait for that.
 */

#include "ws2_32.h"

typedef struct
{
    int Family;
    struct sockaddr_storage Addr;
    int AddrLength;
    SOCKET Socket;
} PEER;

static BOOL Receiver(PEER *Peer, int Family)
{
    struct sockaddr_in *In = (struct sockaddr_in *)&Peer->Addr;
    struct sockaddr_in6 *In6 = (struct sockaddr_in6 *)&Peer->Addr;

    memset(&Peer->Addr, 0, sizeof(Peer->Addr));
    Peer->Family = Family;
    Peer->Addr.ss_family = (short)Family;
    if (Family == AF_INET)
    {
        In->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        Peer->AddrLength = sizeof(*In);
    }
    else
    {
        In6->sin6_addr.s6_addr[15] = 1;
        Peer->AddrLength = sizeof(*In6);
    }
    Peer->Socket = socket(Family, SOCK_DGRAM, IPPROTO_UDP);
    if (Peer->Socket == INVALID_SOCKET)
        return FALSE;
    return bind(Peer->Socket, (struct sockaddr *)&Peer->Addr, Peer->AddrLength) == 0 &&
           getsockname(Peer->Socket, (struct sockaddr *)&Peer->Addr, &Peer->AddrLength) == 0;
}

/* The length of the datagram the socket has within a second, or -1 */
static int Arrived(SOCKET s, DWORD Wait)
{
    struct timeval Time;
    fd_set Set;
    char Buffer[64];

    Time.tv_sec = Wait / 1000;
    Time.tv_usec = (Wait % 1000) * 1000;
    FD_ZERO(&Set);
    FD_SET(s, &Set);
    if (select(0, &Set, NULL, NULL, &Time) != 1)
        return -1;
    return recv(s, Buffer, sizeof(Buffer), 0);
}

static DWORD RoutineBytes, RoutineError;
static BOOL RoutineCalled;

static void CALLBACK Routine(DWORD Error, DWORD Bytes, LPWSAOVERLAPPED Overlapped, DWORD Flags)
{
    RoutineCalled = TRUE;
    RoutineError = Error;
    RoutineBytes = Bytes;
}

static void WithoutAddress(SOCKET s, PEER *Peer)
{
    char Data[] = "abc";
    WSABUF Buffer = { sizeof(Data), Data };
    WSAOVERLAPPED Overlapped = { 0 };
    DWORD Bytes, Flags;
    int Ret;

    /* NOT MEASURED on Windows: all of these */
    WSASetLastError(0);
    Ret = sendto(s, Data, sizeof(Data), 0, NULL, 0);
    ok(Ret == sizeof(Data), "sendto NULL, 0: %d, error %d\n", Ret, WSAGetLastError());
    ok(Arrived(Peer->Socket, 1000) == sizeof(Data), "sendto NULL, 0: not at the peer\n");

    Bytes = 0;
    Ret = WSASendTo(s, &Buffer, 1, &Bytes, 0, NULL, 0, NULL, NULL);
    ok(Ret == 0 && Bytes == sizeof(Data), "WSASendTo: %d, %lu bytes, error %d\n", Ret, Bytes, WSAGetLastError());
    ok(Arrived(Peer->Socket, 1000) == sizeof(Data), "WSASendTo: not at the peer\n");

    Overlapped.hEvent = WSACreateEvent();
    Ret = WSASendTo(s, &Buffer, 1, NULL, 0, NULL, 0, &Overlapped, NULL);
    ok(Ret == 0 || WSAGetLastError() == WSA_IO_PENDING, "overlapped: %d, error %d\n", Ret, WSAGetLastError());
    ok(WaitForSingleObject(Overlapped.hEvent, 2000) == WAIT_OBJECT_0, "overlapped: no completion\n");
    Bytes = 0;
    ok(WSAGetOverlappedResult(s, &Overlapped, &Bytes, FALSE, &Flags) && Bytes == sizeof(Data),
       "overlapped: %lu bytes, error %d\n", Bytes, WSAGetLastError());
    ok(Arrived(Peer->Socket, 1000) == sizeof(Data), "overlapped: not at the peer\n");
    WSACloseEvent(Overlapped.hEvent);

    memset(&Overlapped, 0, sizeof(Overlapped));
    RoutineCalled = FALSE;
    Ret = WSASendTo(s, &Buffer, 1, NULL, 0, NULL, 0, &Overlapped, Routine);
    ok(Ret == 0 || WSAGetLastError() == WSA_IO_PENDING, "routine: %d, error %d\n", Ret, WSAGetLastError());
    SleepEx(2000, TRUE);
    ok(RoutineCalled && RoutineError == 0 && RoutineBytes == sizeof(Data), "routine: called %d, error %lu, %lu bytes\n",
       RoutineCalled, RoutineError, RoutineBytes);
    ok(Arrived(Peer->Socket, 1000) == sizeof(Data), "routine: not at the peer\n");
}

static void Test(int Family)
{
    PEER Peer, Other;
    char Data[] = "abc";
    SOCKET s;
    int Ret;

    if (!Receiver(&Peer, Family) || !Receiver(&Other, Family))
    {
        skip("no sockets for family %d\n", Family);
        return;
    }

    /* Not connected: there is no peer to send to */
    s = socket(Family, SOCK_DGRAM, IPPROTO_UDP);
    Ret = sendto(s, Data, sizeof(Data), 0, NULL, 0);
    ok(Ret == SOCKET_ERROR, "not connected, NULL, 0: %d\n", Ret);
    trace("family %d, not connected, NULL, 0: error %d\n", Family, WSAGetLastError());
    closesocket(s);

    s = socket(Family, SOCK_DGRAM, IPPROTO_UDP);
    ok(connect(s, (struct sockaddr *)&Peer.Addr, Peer.AddrLength) == 0, "connect: %d\n", WSAGetLastError());

    WithoutAddress(s, &Peer);

    /* An address overrides the peer for this datagram (documented) */
    Ret = sendto(s, Data, sizeof(Data), 0, (struct sockaddr *)&Other.Addr, Other.AddrLength);
    ok(Ret == sizeof(Data), "sendto other: %d, error %d\n", Ret, WSAGetLastError());
    ok(Arrived(Other.Socket, 1000) == sizeof(Data), "sendto other: not there\n");
    ok(Arrived(Peer.Socket, 100) == -1, "sendto other: at the peer\n");

    /* and the peer stays the peer */
    Ret = send(s, Data, sizeof(Data), 0);
    ok(Ret == sizeof(Data), "send: %d, error %d\n", Ret, WSAGetLastError());
    ok(Arrived(Peer.Socket, 1000) == sizeof(Data), "send: not at the peer\n");

    shutdown(s, SD_SEND);
    Ret = sendto(s, Data, sizeof(Data), 0, NULL, 0);
    ok(Ret == SOCKET_ERROR && WSAGetLastError() == WSAESHUTDOWN, /* NOT MEASURED on Windows */
       "after shutdown: %d, error %d\n", Ret, WSAGetLastError());

    closesocket(s);
    closesocket(Peer.Socket);
    closesocket(Other.Socket);
}

/* A length without an address */
static void TestLength(int Family)
{
    PEER Peer;
    char Data[] = "abc";
    SOCKET s;
    int Ret;

    if (!Receiver(&Peer, Family))
    {
        skip("no socket for family %d\n", Family);
        return;
    }

    s = socket(Family, SOCK_DGRAM, IPPROTO_UDP);
    Ret = sendto(s, Data, sizeof(Data), 0, NULL, Peer.AddrLength);
    ok(Ret == SOCKET_ERROR && WSAGetLastError() == WSAEFAULT, /* NOT MEASURED on Windows */
       "not connected, NULL, length: %d, error %d\n", Ret, WSAGetLastError());
    closesocket(s);

    s = socket(Family, SOCK_DGRAM, IPPROTO_UDP);
    ok(connect(s, (struct sockaddr *)&Peer.Addr, Peer.AddrLength) == 0, "connect: %d\n", WSAGetLastError());
    Ret = sendto(s, Data, sizeof(Data), 0, NULL, Peer.AddrLength); /* NOT MEASURED on Windows */
    ok(Ret == sizeof(Data), "sendto NULL, length: %d, error %d\n", Ret, WSAGetLastError());
    ok(Arrived(Peer.Socket, 1000) == sizeof(Data), "sendto NULL, length: not at the peer\n");

    closesocket(s);
    closesocket(Peer.Socket);
}

START_TEST(sendtoconnected)
{
    WSADATA Data;

    ok(WSAStartup(MAKEWORD(2, 2), &Data) == 0, "WSAStartup failed\n");
    Test(AF_INET);
    Test(AF_INET6);
    /* Last: a system that reads the missing address faults here */
    TestLength(AF_INET);
    TestLength(AF_INET6);
    WSACleanup();
}
