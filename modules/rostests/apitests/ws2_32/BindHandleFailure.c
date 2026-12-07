/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test a datagram socket whose bind fails after AFD opened its address file
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Debug builds of AFD cannot open the handle of the address file of a bind to 127.0.0.1 port 47061 (as when the
 * handle table of the process cannot grow); the address file is opened and the socket's receive started before.
 * A thread binds a socket there (the bind fails), binds it to another port and exits; the receives a thread starts
 * are cancelled when it exits. The socket must then receive a datagram. Before the fix the failed bind left its
 * address file open and its receive pending, the second bind started another receive over it, and the first one,
 * cancelled at the thread's exit, reached AFD as a receive it did not know (a kernel stop).
 * Without the hook (Release builds) the first bind succeeds and the rows are skipped.
 */

#include "ws2_32.h"

#define HOOK_PORT 47061
#define ROUNDS 3

typedef struct
{
    SOCKET s;
    int FirstRet, FirstError, SecondRet, SecondError;
} BIND_ROW;

static
DWORD
WINAPI
BindThread(LPVOID Param)
{
    BIND_ROW *Row = Param;
    struct sockaddr_in Addr = { 0 };

    Addr.sin_family = AF_INET;
    Addr.sin_port = htons(HOOK_PORT);
    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Row->FirstRet = bind(Row->s, (struct sockaddr *)&Addr, sizeof(Addr));
    Row->FirstError = WSAGetLastError();
    if (Row->FirstRet == 0)
        return 0;

    Addr.sin_port = 0;
    Row->SecondRet = bind(Row->s, (struct sockaddr *)&Addr, sizeof(Addr));
    Row->SecondError = WSAGetLastError();
    return 0;
}

static
BOOL
RoundTrip(SOCKET Receiver, SOCKET Sender, USHORT Port, ULONG Round)
{
    struct sockaddr_in To = { 0 };
    char Data[32], Got[32];
    fd_set Set;
    struct timeval Timeout = { 5, 0 };
    int Len;

    To.sin_family = AF_INET;
    To.sin_port = Port;
    To.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sprintf(Data, "round %lu", Round);
    if (sendto(Sender, Data, (int)strlen(Data) + 1, 0, (struct sockaddr *)&To, sizeof(To)) == SOCKET_ERROR)
        return FALSE;

    FD_ZERO(&Set);
    FD_SET(Receiver, &Set);
    if (select(0, &Set, NULL, NULL, &Timeout) != 1)
        return FALSE;
    Len = recv(Receiver, Got, sizeof(Got), 0);
    return Len == (int)strlen(Data) + 1 && !strcmp(Got, Data);
}

START_TEST(BindHandleFailure)
{
    WSADATA WsaData;
    SOCKET Sender;
    BIND_ROW Row;
    struct sockaddr_in Addr;
    int AddrLen;
    HANDLE Thread;
    ULONG Round;

    ok(WSAStartup(MAKEWORD(2, 2), &WsaData) == 0, "WSAStartup failed\n");
    Sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(Sender != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());

    for (Round = 0; Round < ROUNDS; Round++)
    {
        ZeroMemory(&Row, sizeof(Row));
        Row.s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        ok(Row.s != INVALID_SOCKET, "round %lu: socket failed: %d\n", Round, WSAGetLastError());
        if (Row.s == INVALID_SOCKET)
            break;

        /* The thread's exit cancels the receives it started */
        Thread = CreateThread(NULL, 0, BindThread, &Row, 0, NULL);
        ok(Thread != NULL, "round %lu: CreateThread failed: %lu\n", Round, GetLastError());
        if (!Thread)
        {
            closesocket(Row.s);
            break;
        }
        ok(WaitForSingleObject(Thread, 30000) == WAIT_OBJECT_0, "round %lu: the thread did not end\n", Round);
        CloseHandle(Thread);

        if (Row.FirstRet == 0)
        {
            skip("The bind to the hook's port worked (no failure injection in this build)\n");
            closesocket(Row.s);
            break;
        }
        trace("round %lu: the bind failed with %d\n", Round, Row.FirstError);
        ok(Row.SecondRet == 0, "round %lu: second bind failed: %d\n", Round, Row.SecondError);

        AddrLen = sizeof(Addr);
        ok(getsockname(Row.s, (struct sockaddr *)&Addr, &AddrLen) == 0, "round %lu: getsockname failed: %d\n",
           Round, WSAGetLastError());
        ok(Addr.sin_port != 0 && Addr.sin_port != htons(HOOK_PORT), "round %lu: bound to port %u\n", Round,
           ntohs(Addr.sin_port));
        ok(RoundTrip(Row.s, Sender, Addr.sin_port, Round), "round %lu: no datagram received\n", Round);

        closesocket(Row.s);
    }

    closesocket(Sender);
    WSACleanup();
}
