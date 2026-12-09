/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     AcceptEx address buffer lengths on an IPv6 listener, the callee id WSAAccept hands the condition function
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows 10 22H2 oracle probe: AcceptEx on an IPv6 listener with address areas of 31/31, 15/16, 27/27 and 28/28 bytes
 * fails with WSAEFAULT (reported through the overlapped result there; either way is accepted here), 44/44 (a
 * SOCKADDR_IN6 and 16 bytes) works. The condition function of WSAAccept gets a callee id of family AF_INET and
 * 0.0.0.0 for an IPv4 wildcard listener and of family AF_INET6 for a wildcard listener of an IPv6 socket.
 */

#include "ws2_32.h"
#include <mswsock.h>

static LPFN_ACCEPTEX pAcceptEx;
static int CalleeFamily = -1;
static ULONG CalleeAddress = 0xFFFFFFFF;

static
int
CALLBACK
Condition(LPWSABUF CallerId, LPWSABUF CallerData, LPQOS Qos, LPQOS GroupQos, LPWSABUF CalleeId, LPWSABUF CalleeData,
          GROUP *Group, DWORD_PTR Context)
{
    SOCKADDR *Callee = (SOCKADDR *)CalleeId->buf;

    CalleeFamily = Callee->sa_family;
    if (Callee->sa_family == AF_INET)
        CalleeAddress = ((SOCKADDR_IN *)Callee)->sin_addr.s_addr;
    return CF_ACCEPT;
}

/* 0: the accept worked, otherwise the error of the call or of the overlapped result */
static
int
TryAcceptEx(DWORD Local, DWORD Remote)
{
    SOCKET Listener, Accepted, Client;
    SOCKADDR_IN6 Addr;
    int Len = sizeof(Addr), Error = 0;
    OVERLAPPED Overlapped;
    char Buffer[256];
    DWORD Got = 0, Bytes;
    BOOL Ok;

    Listener = socket(AF_INET6, SOCK_STREAM, 0);
    ZeroMemory(&Addr, sizeof(Addr));
    Addr.sin6_family = AF_INET6;
    Addr.sin6_addr.u.Byte[15] = 1;
    if (Listener == INVALID_SOCKET || bind(Listener, (SOCKADDR *)&Addr, sizeof(Addr)) || listen(Listener, 4) ||
        getsockname(Listener, (SOCKADDR *)&Addr, &Len))
        return -1;
    Accepted = socket(AF_INET6, SOCK_STREAM, 0);
    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Ok = pAcceptEx(Listener, Accepted, Buffer, 0, Local, Remote, &Got, &Overlapped);
    if (!Ok)
    {
        Error = WSAGetLastError();
        if (Error == ERROR_IO_PENDING)
        {
            Error = 0;
            Client = socket(AF_INET6, SOCK_STREAM, 0);
            connect(Client, (SOCKADDR *)&Addr, sizeof(Addr));
            WaitForSingleObject(Overlapped.hEvent, 3000);
            if (!GetOverlappedResult((HANDLE)Listener, &Overlapped, &Bytes, FALSE))
                Error = GetLastError();
            closesocket(Client);
        }
    }
    closesocket(Accepted);
    closesocket(Listener);
    CloseHandle(Overlapped.hEvent);
    return Error;
}

static
void
TestCalleeId(int Family, DWORD V6Only, BOOL ConnectV4, const char *What)
{
    SOCKET Listener = socket(Family, SOCK_STREAM, 0), Client, Accepted;
    SOCKADDR_STORAGE Addr;
    int Len;

    ZeroMemory(&Addr, sizeof(Addr));
    if (Family == AF_INET)
    {
        ((SOCKADDR_IN *)&Addr)->sin_family = AF_INET;
        Len = sizeof(SOCKADDR_IN);
    }
    else
    {
        setsockopt(Listener, IPPROTO_IPV6, IPV6_V6ONLY, (char *)&V6Only, sizeof(V6Only));
        ((SOCKADDR_IN6 *)&Addr)->sin6_family = AF_INET6;
        Len = sizeof(SOCKADDR_IN6);
    }
    ok(bind(Listener, (SOCKADDR *)&Addr, Len) == 0, "%s: bind failed %d\n", What, WSAGetLastError());
    ok(listen(Listener, 4) == 0, "%s: listen failed %d\n", What, WSAGetLastError());
    getsockname(Listener, (SOCKADDR *)&Addr, &Len);

    if (ConnectV4)
    {
        SOCKADDR_IN To;

        ZeroMemory(&To, sizeof(To));
        To.sin_family = AF_INET;
        To.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        To.sin_port = ((SOCKADDR_IN *)&Addr)->sin_family == AF_INET ? ((SOCKADDR_IN *)&Addr)->sin_port :
                      ((SOCKADDR_IN6 *)&Addr)->sin6_port;
        Client = socket(AF_INET, SOCK_STREAM, 0);
        connect(Client, (SOCKADDR *)&To, sizeof(To));
    }
    else
    {
        SOCKADDR_IN6 To = *(SOCKADDR_IN6 *)&Addr;

        To.sin6_addr.u.Byte[15] = 1;
        Client = socket(AF_INET6, SOCK_STREAM, 0);
        connect(Client, (SOCKADDR *)&To, sizeof(To));
    }

    CalleeFamily = -1;
    CalleeAddress = 0xFFFFFFFF;
    Accepted = WSAAccept(Listener, NULL, NULL, Condition, 0);
    ok(Accepted != INVALID_SOCKET, "%s: WSAAccept failed %d\n", What, WSAGetLastError());
    ok(CalleeFamily == Family, "%s: callee id family %d, expected %d\n", What, CalleeFamily, Family);
    if (Family == AF_INET)
        ok(CalleeAddress == 0, "%s: callee id address %08lx, expected 0.0.0.0\n", What, CalleeAddress);

    if (Accepted != INVALID_SOCKET)
        closesocket(Accepted);
    closesocket(Client);
    closesocket(Listener);
}

START_TEST(acceptv6id)
{
    WSADATA Data;
    SOCKET Probe;
    GUID Guid = WSAID_ACCEPTEX;
    DWORD Bytes;
    static const struct { DWORD Local, Remote; } Short[] = { { 31, 31 }, { 15, 16 }, { 27, 27 }, { 28, 28 } };
    int i, Error;

    ok(WSAStartup(MAKEWORD(2, 2), &Data) == 0, "WSAStartup failed\n");

    Probe = socket(AF_INET6, SOCK_STREAM, 0);
    if (Probe == INVALID_SOCKET)
    {
        skip("No IPv6: %d\n", WSAGetLastError());
        return;
    }
    if (WSAIoctl(Probe, SIO_GET_EXTENSION_FUNCTION_POINTER, &Guid, sizeof(Guid), &pAcceptEx, sizeof(pAcceptEx),
                 &Bytes, NULL, NULL))
    {
        skip("AcceptEx is not available\n");
        closesocket(Probe);
        return;
    }
    closesocket(Probe);

    for (i = 0; i < (int)(sizeof(Short) / sizeof(Short[0])); i++)
    {
        Error = TryAcceptEx(Short[i].Local, Short[i].Remote);
        ok(Error == WSAEFAULT, "AcceptEx v6 %lu/%lu: error %d, expected WSAEFAULT\n", Short[i].Local, Short[i].Remote, Error);
    }
    Error = TryAcceptEx(sizeof(SOCKADDR_IN6) + 16, sizeof(SOCKADDR_IN6) + 16);
    ok(Error == 0, "AcceptEx v6 44/44: error %d\n", Error);

    TestCalleeId(AF_INET, 0, TRUE, "IPv4 wildcard listener");
    TestCalleeId(AF_INET6, 0, TRUE, "dual-stack, IPv4 client");
    TestCalleeId(AF_INET6, 0, FALSE, "dual-stack, IPv6 client");
    TestCalleeId(AF_INET6, 1, FALSE, "V6ONLY");
    WSACleanup();
}
