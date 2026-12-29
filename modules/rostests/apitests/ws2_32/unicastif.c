/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     IP_UNICAST_IF of an IPv4 datagram socket
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows Server 2022 (build 20348): the option is the interface index in NETWORK byte order, it reads
 * back in host order and 0 by default, 0 takes it back, an index no interface has is WSAEINVAL, and a value whose top
 * byte is set once read in host order (0x01000000 and more: what a host order index looks like) is WSAEADDRNOTAVAIL. A datagram of such a socket
 * leaves by that interface; here only the loopback interface can be told for sure, so the datagram is sent to
 * 127.0.0.1 through it and must still arrive.
 */

#include "ws2_32.h"
#include <iphlpapi.h>

#ifndef IP_UNICAST_IF
#define IP_UNICAST_IF 31
#endif

static void CheckGet(SOCKET s, const char *What, DWORD Expected)
{
    DWORD Value = 0x55555555;
    int Len = sizeof(Value), Result;

    Result = getsockopt(s, IPPROTO_IP, IP_UNICAST_IF, (char *)&Value, &Len);
    ok(Result == 0, "%s: getsockopt failed: %d\n", What, WSAGetLastError());
    if (Result == 0)
    {
        ok(Value == Expected, "%s: got 0x%lx, expected 0x%lx\n", What, Value, Expected);
        ok(Len == sizeof(Value), "%s: length %d\n", What, Len);
    }
}

static void CheckSet(SOCKET s, const char *What, DWORD Value, int Error)
{
    int Result = setsockopt(s, IPPROTO_IP, IP_UNICAST_IF, (char *)&Value, sizeof(Value));

    if (Error == 0)
        ok(Result == 0, "%s: setsockopt failed: %d\n", What, WSAGetLastError());
    else
    {
        ok(Result == SOCKET_ERROR, "%s: setsockopt succeeded, expected error %d\n", What, Error);
        if (Result == SOCKET_ERROR)
            ok(WSAGetLastError() == Error, "%s: error %d, expected %d\n", What, WSAGetLastError(), Error);
    }
}

START_TEST(unicastif)
{
    WSADATA Data;
    SOCKET s, r;
    DWORD LoopIf = 0;
    struct sockaddr_in Addr;
    int Len = sizeof(Addr), Result;
    char Buffer[16];
    fd_set Set;
    struct timeval Timeout = { 5, 0 };

    ok(WSAStartup(MAKEWORD(2, 2), &Data) == 0, "WSAStartup failed\n");

    ok(GetBestInterface(inet_addr("127.0.0.1"), &LoopIf) == NO_ERROR && LoopIf != 0, "no interface for 127.0.0.1\n");

    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(s != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());

    CheckGet(s, "default", 0);

    /* The index is given in network byte order and read back in host order */
    CheckSet(s, "loopback, network order", htonl(LoopIf), 0);
    CheckGet(s, "loopback, network order", LoopIf);

    /* Nothing changes with a rejected value */
    CheckSet(s, "999, network order", htonl(999), WSAEINVAL);
    CheckGet(s, "after 999", LoopIf);
    /* a host order index 999 read as network order: 0xE7030000 */
    CheckSet(s, "top byte set", htonl(0xE7030000), WSAEADDRNOTAVAIL);
    CheckSet(s, "0x00ffffff", htonl(0x00FFFFFF), WSAEINVAL);
    CheckSet(s, "0x01000000", htonl(0x01000000), WSAEADDRNOTAVAIL);
    CheckGet(s, "after top byte", LoopIf);

    /* A datagram through the loopback interface arrives */
    r = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(r != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());
    memset(&Addr, 0, sizeof(Addr));
    Addr.sin_family = AF_INET;
    Addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    ok(bind(r, (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(getsockname(r, (struct sockaddr *)&Addr, &Len) == 0, "getsockname failed\n");
    Result = sendto(s, "unicastif", 9, 0, (struct sockaddr *)&Addr, sizeof(Addr));
    ok(Result == 9, "sendto returned %d, error %d\n", Result, WSAGetLastError());
    FD_ZERO(&Set);
    FD_SET(r, &Set);
    Result = select(0, &Set, NULL, NULL, &Timeout);
    ok(Result == 1, "the datagram did not arrive: select %d\n", Result);
    if (Result == 1)
    {
        Result = recv(r, Buffer, sizeof(Buffer), 0);
        ok(Result == 9, "recv returned %d\n", Result);
    }

    /* 0 takes the option back */
    CheckSet(s, "none", 0, 0);
    CheckGet(s, "none", 0);

    closesocket(r);
    closesocket(s);
    WSACleanup();
}
