/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     w32time: a query of the time server closes its socket and does not spin on receive errors
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Builds the client of the service (base/services/w32time/ntpclient.c) into this test, with its socket calls going
 * through the functions below. Nothing is sent and no clock is set.
 */

#include <winsock2.h>
#include <apitest.h>

static enum { NO_ANSWER, RECEIVE_ERROR, ERROR_THEN_ANSWER } g_Mode;
static LONG g_Opened, g_Closed, g_Received;
static BOOL g_SendFails;

static SOCKET Test_socket(int af, int type, int protocol);
static int Test_closesocket(SOCKET s);
static int Test_sendto(SOCKET s, const char *buf, int len, int flags, const struct sockaddr *to, int tolen);
static int Test_select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds, const struct timeval *timeout);
static int Test_recvfrom(SOCKET s, char *buf, int len, int flags, struct sockaddr *from, int *fromlen);

#define socket Test_socket
#define closesocket Test_closesocket
#define sendto Test_sendto
#define select Test_select
#define recvfrom Test_recvfrom
#include "ntpclient.c"
#undef socket
#undef closesocket
#undef sendto
#undef select
#undef recvfrom

static NTPPACKET g_Request;
static struct sockaddr_in g_Server;

static SOCKET Test_socket(int af, int type, int protocol)
{
    SOCKET s = socket(af, type, protocol);
    if (s != INVALID_SOCKET)
        ++g_Opened;
    return s;
}

static int Test_closesocket(SOCKET s)
{
    ++g_Closed;
    return closesocket(s);
}

static int Test_sendto(SOCKET s, const char *buf, int len, int flags, const struct sockaddr *to, int tolen)
{
    if (g_SendFails)
    {
        WSASetLastError(WSAENETUNREACH);
        return SOCKET_ERROR;
    }
    CopyMemory(&g_Request, buf, sizeof(g_Request));
    CopyMemory(&g_Server, to, sizeof(g_Server));
    return len;
}

static int Test_select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds, const struct timeval *timeout)
{
    return g_Mode == NO_ANSWER ? 0 : 1;
}

static int Test_recvfrom(SOCKET s, char *buf, int len, int flags, struct sockaddr *from, int *fromlen)
{
    NTPPACKET Reply;

    if (++g_Received <= 3 || g_Mode == RECEIVE_ERROR)
    {
        WSASetLastError(WSAECONNRESET);
        return SOCKET_ERROR;
    }

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.LiVnMode = (0 << 6) | (3 << 3) | 4;
    Reply.Stratum = 2;
    Reply.OriginateTimestamp = g_Request.TransmitTimestamp;
    Reply.ReceiveTimestamp.dwInteger = htonl(0xED000000);
    Reply.TransmitTimestamp.dwInteger = htonl(0xED000001);
    CopyMemory(buf, &Reply, sizeof(Reply));
    CopyMemory(from, &g_Server, sizeof(g_Server));
    *fromlen = sizeof(g_Server);
    return sizeof(Reply);
}

static ULONG Query(void)
{
    WCHAR Address[] = L"127.0.0.1";

    g_Opened = g_Closed = g_Received = 0;
    return GetServerTime(Address);
}

START_TEST(NtpClient)
{
    WSADATA Data;
    DWORD Start, Elapsed;
    ULONG Time;

    ok(WSAStartup(MAKEWORD(2, 2), &Data) == 0, "WSAStartup failed\n");

    g_Mode = NO_ANSWER;
    Time = Query();
    ok(Time == 0, "no answer: %lx\n", Time);
    ok(g_Opened == 1 && g_Closed == 1, "no answer: %ld sockets opened, %ld closed\n", g_Opened, g_Closed);

    g_SendFails = TRUE;
    Time = Query();
    g_SendFails = FALSE;
    ok(Time == 0, "nothing sent: %lx\n", Time);
    ok(g_Opened == 1 && g_Closed == 1, "nothing sent: %ld sockets opened, %ld closed\n", g_Opened, g_Closed);

    g_Mode = ERROR_THEN_ANSWER;
    Time = Query();
    ok(Time == 0xED000001, "an answer after errors: %lx\n", Time);
    ok(g_Received == 4, "an answer after errors: %ld receives\n", g_Received);
    ok(g_Opened == 1 && g_Closed == 1, "an answer: %ld sockets opened, %ld closed\n", g_Opened, g_Closed);

    /* An error that stays: the query ends at its time limit and tries some hundred times at most */
    g_Mode = RECEIVE_ERROR;
    Start = GetTickCount();
    Time = Query();
    Elapsed = GetTickCount() - Start;
    ok(Time == 0, "errors only: %lx\n", Time);
    ok(Elapsed >= TIMEOUT - 100 && Elapsed < TIMEOUT + 4000, "errors only: %lu ms\n", Elapsed);
    ok(g_Received > 3 && g_Received <= 1000, "errors only: %ld receives\n", g_Received);
    ok(g_Opened == 1 && g_Closed == 1, "errors only: %ld sockets opened, %ld closed\n", g_Opened, g_Closed);

    WSACleanup();
}
