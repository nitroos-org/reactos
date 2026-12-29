/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What can be read when a reset comes after the data and the end of the stream
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values are what Windows 10 22H2 does.
 */

#include "ws2_32.h"
#include <iphlpapi.h>

static char Data[64 * 1024];

static
BOOL
MakePair(SOCKET *Client, SOCKET *Server)
{
    SOCKET Listener;
    struct sockaddr_in Addr;
    int Len = sizeof(Addr), Size = 2 * 1024 * 1024;

    *Server = INVALID_SOCKET;
    ZeroMemory(&Addr, sizeof(Addr));
    Addr.sin_family = AF_INET;
    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    *Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener != INVALID_SOCKET && *Client != INVALID_SOCKET &&
        !setsockopt(*Client, SOL_SOCKET, SO_RCVBUF, (const char *)&Size, sizeof(Size)) &&
        !bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) &&
        !listen(Listener, 1) &&
        !getsockname(Listener, (struct sockaddr *)&Addr, &Len) &&
        !connect(*Client, (struct sockaddr *)&Addr, sizeof(Addr)))
    {
        *Server = accept(Listener, NULL, NULL);
    }
    if (*Server == INVALID_SOCKET)
    {
        skip("No connected pair: %d\n", WSAGetLastError());
        if (*Client != INVALID_SOCKET)
            closesocket(*Client);
    }
    if (Listener != INVALID_SOCKET)
        closesocket(Listener);
    return *Server != INVALID_SOCKET;
}

/* The state of the connection of a socket in the TCP table, 0 when the table has no such connection */
static
DWORD
ConnectionState(const struct sockaddr_in *Local, const struct sockaddr_in *Remote)
{
    PMIB_TCPTABLE Table = NULL;
    DWORD Size = 0, State = 0, Error, i;

    /* Connections may open between the size query and the copy */
    while ((Error = GetTcpTable(Table, &Size, FALSE)) == ERROR_INSUFFICIENT_BUFFER)
    {
        if (Table)
            HeapFree(GetProcessHeap(), 0, Table);
        Size += 16 * sizeof(MIB_TCPROW);
        Table = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Table)
            return MAXDWORD;
    }
    if (Error != NO_ERROR)
        State = MAXDWORD;
    for (i = 0; Error == NO_ERROR && i < Table->dwNumEntries; i++)
    {
        if (Table->table[i].dwLocalAddr == Local->sin_addr.s_addr &&
            (USHORT)Table->table[i].dwLocalPort == Local->sin_port &&
            Table->table[i].dwRemoteAddr == Remote->sin_addr.s_addr &&
            (USHORT)Table->table[i].dwRemotePort == Remote->sin_port)
        {
            State = Table->table[i].dwState;
        }
    }
    if (Table)
        HeapFree(GetProcessHeap(), 0, Table);
    return State;
}

/* Wait until the client's side of the connection is in a state, 0: until the reset has removed it */
static
void
WaitForState(const struct sockaddr_in *Local, const struct sockaddr_in *Remote, DWORD Wanted)
{
    DWORD State = MAXDWORD;
    int i;

    for (i = 0; i < 500; i++)
    {
        State = ConnectionState(Local, Remote);
        if (State == Wanted)
            break;
        Sleep(10);
    }
    ok(State == Wanted, "the connection is in state %lu, not %lu\n", State, Wanted);
}

/* The server sends Length bytes and ends its side; the client reads nothing yet. Then the reset comes:
 * Answer FALSE: the server closes with a byte of the client unread, the reset answers nothing
 * Answer TRUE:  the server closes, and the reset answers a byte that the client sends after it
 * Last:         what the client does after the reset, before it reads the rest. LastUrgent: nothing, but the server
 *               has sent an urgent byte in the middle of the data, and the client reads it when it has read the rest */
typedef enum { LastNothing, LastUrgent, LastSend, LastShutdown } LAST;

static
void
Test_ResetAfterEnd(int Length, BOOL Answer, LAST Last)
{
    static char Buffer[16 * 1024];
    SOCKET Client, Server;
    struct sockaddr_in Local, Remote;
    int Sent, Received = 0, Result, Error, LocalLength = sizeof(Local), RemoteLength = sizeof(Remote), i;
    DWORD Timeout = 5000;
    u_long Unread = 0;
    int ErrorLength = sizeof(Error);

    if (!MakePair(&Client, &Server))
        return;

    ok(!getsockname(Client, (struct sockaddr *)&Local, &LocalLength), "getsockname failed: %d\n", WSAGetLastError());
    ok(!getpeername(Client, (struct sockaddr *)&Remote, &RemoteLength), "getpeername failed: %d\n", WSAGetLastError());
    /* Every call that can wait ends after this time: the client does not read while the server sends */
    ok(!setsockopt(Client, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout)), "setsockopt failed: %d\n", WSAGetLastError());
    ok(!setsockopt(Client, SOL_SOCKET, SO_SNDTIMEO, (const char *)&Timeout, sizeof(Timeout)), "setsockopt failed: %d\n", WSAGetLastError());
    ok(!setsockopt(Server, SOL_SOCKET, SO_SNDTIMEO, (const char *)&Timeout, sizeof(Timeout)), "setsockopt failed: %d\n", WSAGetLastError());
    if (!Answer)
    {
        ok(send(Client, "u", 1, 0) == 1, "send failed: %d\n", WSAGetLastError());
        /* What the server sends from here on acknowledges the byte */
        for (i = 0; i < 500 && !ioctlsocket(Server, FIONREAD, &Unread) && Unread == 0; i++)
            Sleep(10);
        ok(Unread == 1, "the server has %lu bytes to read\n", Unread);
    }
    Sent = 0;
    if (Last == LastUrgent)
    {
        Sent = send(Server, Data, Length / 2, 0);
        ok(Sent == Length / 2, "sent %d of %d bytes: %d\n", Sent, Length / 2, WSAGetLastError());
        if (Sent < 0)
            Sent = 0;
        ok(send(Server, "!", 1, MSG_OOB) == 1, "send failed: %d\n", WSAGetLastError());
    }
    for (; Sent < Length; Sent += Result)
    {
        Result = send(Server, Data, min((int)sizeof(Data), Length - Sent), 0);
        if (Result <= 0)
            break;
    }
    ok(Sent == Length, "sent %d of %d bytes: %d\n", Sent, Length, WSAGetLastError());
    ok(!shutdown(Server, SD_SEND), "shutdown failed: %d\n", WSAGetLastError());
    WaitForState(&Local, &Remote, MIB_TCP_STATE_CLOSE_WAIT);
    ok(!closesocket(Server), "closesocket failed: %d\n", WSAGetLastError());
    if (Answer)
        ok(send(Client, "x", 1, 0) == 1, "send failed: %d\n", WSAGetLastError());
    WaitForState(&Local, &Remote, 0);
    if (Last == LastSend || Last == LastShutdown)
    {
        ok(recv(Client, Buffer, 10, 0) == 10, "%d bytes: recv failed: %d\n", Length, WSAGetLastError());
        Result = Last == LastSend ? send(Client, "x", 1, 0) : shutdown(Client, SD_SEND);
        Error = Result == SOCKET_ERROR ? WSAGetLastError() : 0;
        ok(Result == SOCKET_ERROR, "%d bytes: %s returned %d\n", Length, Last == LastSend ? "send" : "shutdown", Result);
        ok(Error == (Last == LastSend ? WSAECONNABORTED : WSAECONNRESET), "%d bytes: %s gave error %d\n",
           Length, Last == LastSend ? "send" : "shutdown", Error);
        Error = -1;
        ok(!getsockopt(Client, SOL_SOCKET, SO_ERROR, (char *)&Error, &ErrorLength), "getsockopt failed: %d\n", WSAGetLastError());
        ok(Error == 0, "%d bytes: SO_ERROR after %s is %d\n", Length, Last == LastSend ? "send" : "shutdown", Error);
    }

    while ((Result = recv(Client, Buffer, sizeof(Buffer), 0)) > 0)
        Received += Result;
    Error = Result ? WSAGetLastError() : 0;
    if (Answer || Last == LastSend || Last == LastShutdown)
    {
        ok(Result == SOCKET_ERROR && Error == WSAECONNABORTED, "%d bytes: the last receive returned %d, error %d\n",
           Length, Result, Error);
        ok(Received == 0, "%d bytes: read %d\n", Length, Received);
    }
    else
    {
        ok(Result == 0, "%d bytes: the last receive returned %d, error %d\n", Length, Result, Error);
        ok(Received == Length, "%d bytes: read %d\n", Length, Received);
        Result = recv(Client, Buffer, sizeof(Buffer), 0);
        ok(Result == 0, "%d bytes: one more receive returned %d, error %d\n", Length, Result, WSAGetLastError());
    }
    if (Last == LastUrgent)
    {
        Buffer[0] = 0;
        Result = recv(Client, Buffer, 1, MSG_OOB);
        ok(Result == 1 && Buffer[0] == '!', "the urgent receive returned %d, byte 0x%x, error %d\n",
           Result, Buffer[0], WSAGetLastError());
    }
    closesocket(Client);
}

START_TEST(resetafterend)
{
    WSADATA WsaData;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData))
    {
        skip("WSAStartup failed\n");
        return;
    }

    Test_ResetAfterEnd(1000, FALSE, LastNothing);
    Test_ResetAfterEnd(1024 * 1024, FALSE, LastNothing);
    Test_ResetAfterEnd(2000, FALSE, LastUrgent);
    Test_ResetAfterEnd(1000, TRUE, LastNothing);
    Test_ResetAfterEnd(1000, FALSE, LastSend);
    Test_ResetAfterEnd(1024 * 1024, FALSE, LastSend);
    Test_ResetAfterEnd(1000, FALSE, LastShutdown);
    Test_ResetAfterEnd(1024 * 1024, FALSE, LastShutdown);

    WSACleanup();
}
