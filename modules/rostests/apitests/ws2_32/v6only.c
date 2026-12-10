/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     getsockopt and setsockopt(IPPROTO_IPV6, IPV6_V6ONLY) on an IPv4 socket
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows 10 22H2 answers success for an AF_INET UDP socket, bound or not, and writes the first
 * byte of the buffer as 1 (the rest of a larger buffer is left alone). Rust's quinn-udp, which
 * Firefox's HTTP/3 uses, asks every UDP socket for it and gave up on the WSAEINVAL ReactOS used
 * to return ("failed to initialize socket ... os error 10022").
 *
 * setsockopt(IPV6_V6ONLY) on an IPv4 socket that is not bound is not refused either (Windows 10 oracle probe,
 * datagram and stream sockets, neither bound): a DWORD of 0 or 1 is accepted, a request one byte long fails with
 * WSAEFAULT (probed on a stream socket). On a stream socket the value that was set reads back, and once the socket is
 * bound a set fails and the value stays 1 (ws2_32_winetest sock.c, test_ipv6only, which passes on Windows Server 2022).
 * A datagram socket that is bound refuses a set of 0, of 1 and of one byte with WSAEINVAL, and the value still reads
 * back as 1 (Windows 10 22H2 oracle probe). A one byte request on an unbound datagram socket is not measured.
 */

#include "ws2_32.h"

#ifndef IPV6_V6ONLY
#define IPV6_V6ONLY 27
#endif

static void CheckV6Only(SOCKET s, const char *What)
{
    BYTE Value[4];
    int Len = sizeof(Value), Result;

    memset(Value, 0xcc, sizeof(Value));
    Result = getsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (char *)Value, &Len);
    ok(Result == 0, "%s: getsockopt(IPV6_V6ONLY) failed: %d\n", What, WSAGetLastError());
    if (Result != 0)
        return;
    ok(Value[0] == 1, "%s: value %02x, expected 1\n", What, Value[0]);
    ok(Value[1] == 0xcc && Value[2] == 0xcc && Value[3] == 0xcc,
       "%s: wrote past the first byte: %02x %02x %02x\n", What, Value[1], Value[2], Value[3]);
}

static int SetV6Only(SOCKET s, DWORD Value)
{
    return setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&Value, sizeof(Value));
}

static int GetV6Only(SOCKET s)
{
    BYTE Value[4];
    int Len = sizeof(Value);

    memset(Value, 0xcc, sizeof(Value));
    if (getsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (char *)Value, &Len) != 0)
        return -WSAGetLastError();
    return Value[0];
}

/* setsockopt on an IPv4 socket that is not bound: a DWORD of 0 or 1 is accepted */
static void CheckSetV6Only(SOCKET s, const char *What)
{
    int Result;

    Result = SetV6Only(s, 1);
    ok(Result == 0, "%s: setsockopt(IPV6_V6ONLY, 1) failed: %d\n", What, WSAGetLastError());
    Result = SetV6Only(s, 0);
    ok(Result == 0, "%s: setsockopt(IPV6_V6ONLY, 0) failed: %d\n", What, WSAGetLastError());
}

/* a stream socket: the value reads back, one byte is WSAEFAULT, no change after the bind */
static void CheckStreamV6Only(SOCKET s)
{
    struct sockaddr_in Addr;
    BYTE Short = 1;
    int Result;

    CheckSetV6Only(s, "tcp");
    Result = GetV6Only(s);
    ok(Result == 0, "tcp: after setsockopt(0): %d\n", Result);
    Result = SetV6Only(s, 1);
    ok(Result == 0, "tcp: setsockopt(IPV6_V6ONLY, 1) failed: %d\n", WSAGetLastError());
    Result = GetV6Only(s);
    ok(Result == 1, "tcp: after setsockopt(1): %d\n", Result);

    WSASetLastError(0);
    Result = setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&Short, sizeof(Short));
    ok(Result == SOCKET_ERROR && WSAGetLastError() == WSAEFAULT, "tcp: setsockopt(IPV6_V6ONLY, one byte): %d, error %d\n",
       Result, WSAGetLastError());
    Result = GetV6Only(s);
    ok(Result == 1, "tcp: after the one byte request: %d\n", Result);

    memset(&Addr, 0, sizeof(Addr));
    Addr.sin_family = AF_INET;
    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Result = bind(s, (struct sockaddr *)&Addr, sizeof(Addr));
    ok(Result == 0, "tcp: bind failed: %d\n", WSAGetLastError());
    if (Result != 0)
        return;
    Result = SetV6Only(s, 0);
    ok(Result == SOCKET_ERROR, "tcp: setsockopt(IPV6_V6ONLY, 0) after the bind succeeded\n");
    Result = GetV6Only(s);
    ok(Result == 1, "tcp: after the bind: %d\n", Result);
}

START_TEST(v6only)
{
    WSADATA wsaData;
    SOCKET Udp;
    struct sockaddr_in Addr;
    int Result;

    ok(WSAStartup(MAKEWORD(2, 2), &wsaData) == 0, "WSAStartup failed\n");

    Udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(Udp != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());
    if (Udp != INVALID_SOCKET)
    {
        CheckV6Only(Udp, "unbound");

        memset(&Addr, 0, sizeof(Addr));
        Addr.sin_family = AF_INET;
        Result = bind(Udp, (struct sockaddr *)&Addr, sizeof(Addr));
        ok(Result == 0, "bind failed: %d\n", WSAGetLastError());
        CheckV6Only(Udp, "bound");

        /* a bound datagram socket refuses the option, whatever its value; the value reads back as 1 */
        {
            BYTE Short = 1;

            ok(SetV6Only(Udp, 1) == SOCKET_ERROR && WSAGetLastError() == WSAEINVAL,
               "bound udp: setsockopt(IPV6_V6ONLY, 1): error %d\n", WSAGetLastError());
            ok(SetV6Only(Udp, 0) == SOCKET_ERROR && WSAGetLastError() == WSAEINVAL,
               "bound udp: setsockopt(IPV6_V6ONLY, 0): error %d\n", WSAGetLastError());
            Result = setsockopt(Udp, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&Short, sizeof(Short));
            ok(Result == SOCKET_ERROR && WSAGetLastError() == WSAEINVAL,
               "bound udp: setsockopt(IPV6_V6ONLY, one byte): %d, error %d\n", Result, WSAGetLastError());
            ok(GetV6Only(Udp) == 1, "bound udp: value after the refused sets: %d\n", GetV6Only(Udp));
        }
        closesocket(Udp);
    }

    Udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(Udp != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());
    if (Udp != INVALID_SOCKET)
    {
        CheckSetV6Only(Udp, "udp");
        closesocket(Udp);
    }

    {
        SOCKET Tcp = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

        ok(Tcp != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());
        if (Tcp != INVALID_SOCKET)
        {
            CheckStreamV6Only(Tcp);
            closesocket(Tcp);
        }
    }

    WSACleanup();
}
