/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     TCP urgent data (MSG_OOB) on loopback stream sockets: the urgent byte is apart from the stream
 *              (recv(MSG_OOB), select exceptions, FD_OOB, SIOCATMARK), or in it with SO_OOBINLINE, also when the
 *              listener has the option and the byte arrives before accept(); a long urgent send, urgent data
 *              behind a full receive window, several urgent bytes in a row, peek, and connections closed with
 *              urgent data in flight. No byte of the stream may be lost or added.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The urgent pointer names the byte after the urgent byte (the BSD reading, RFC 6093). Of these rows only the ones that
 * ws2_32_winetest sock checks too (recv(MSG_OOB) gives the byte, SIOCATMARK FALSE while it waits and TRUE after it is
 * read, the select exception) and the ones marked "Windows, measured" (Windows Server 2022, loopback: several urgent
 * bytes, SO_OOBINLINE after arrival, a blocking recv(MSG_OOB) with no urgent data, a blocking send(MSG_OOB) of more than
 * the buffer, one recv across the mark) are known from a Windows run; the others check that this stack loses no data and
 * stops reporting what cannot be read. The IPv6 rows are the IPv4 rows on ::1 (the Windows rows are IPv4).
 */

#include "ws2_32.h"

#define WAIT_MS 5000

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

static BOOL MakeListener(int Family, SOCKET *Listener, struct sockaddr_storage *Addr, int *AddrLen, BOOL Inline)
{
    BOOL On = TRUE;

    ZeroMemory(Addr, sizeof(*Addr));
    if (Family == AF_INET6)
    {
        struct sockaddr_in6 *A6 = (struct sockaddr_in6 *)Addr;
        A6->sin6_family = AF_INET6;
        A6->sin6_addr.s6_addr[15] = 1; /* ::1 */
        *AddrLen = sizeof(*A6);
    }
    else
    {
        struct sockaddr_in *A4 = (struct sockaddr_in *)Addr;
        A4->sin_family = AF_INET;
        A4->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        *AddrLen = sizeof(*A4);
    }
    *Listener = socket(Family, SOCK_STREAM, 0);
    if (*Listener == INVALID_SOCKET)
        return FALSE;
    if (Inline && setsockopt(*Listener, SOL_SOCKET, SO_OOBINLINE, (char *)&On, sizeof(On)))
        goto fail;
    if (bind(*Listener, (struct sockaddr *)Addr, *AddrLen) || listen(*Listener, 4) ||
        getsockname(*Listener, (struct sockaddr *)Addr, AddrLen))
        goto fail;
    return TRUE;
fail:
    closesocket(*Listener);
    *Listener = INVALID_SOCKET;
    return FALSE;
}

/* MakePairEx: the client also ends its stream before accept() */
static BOOL ShutBeforeAccept;

/* A connected pair; with Pre, the client sends Pre (and Urgent as MSG_OOB when not 0) before accept() */
static BOOL MakePairEx(int Family, SOCKET *Client, SOCKET *Server, BOOL ListenInline, const char *Pre, char Urgent)
{
    SOCKET Listener;
    struct sockaddr_storage Addr;
    int Len;

    *Client = *Server = INVALID_SOCKET;
    if (!MakeListener(Family, &Listener, &Addr, &Len, ListenInline))
        return FALSE;
    *Client = socket(Family, SOCK_STREAM, 0);
    if (*Client == INVALID_SOCKET || connect(*Client, (struct sockaddr *)&Addr, Len))
        goto fail;
    if (Pre)
    {
        if (send(*Client, Pre, (int)strlen(Pre), 0) != (int)strlen(Pre))
            goto fail;
        if (Urgent && send(*Client, &Urgent, 1, MSG_OOB) != 1)
            goto fail;
        if (ShutBeforeAccept)
            shutdown(*Client, SD_SEND);
        /* Everything is in the listener's connection before it is accepted */
        Sleep(300);
    }
    *Server = accept(Listener, NULL, NULL);
    if (*Server == INVALID_SOCKET)
        goto fail;
    closesocket(Listener);
    return TRUE;
fail:
    if (*Client != INVALID_SOCKET)
        closesocket(*Client);
    *Client = INVALID_SOCKET;
    closesocket(Listener);
    return FALSE;
}

static BOOL MakePair(int Family, SOCKET *Client, SOCKET *Server)
{
    return MakePairEx(Family, Client, Server, FALSE, NULL, 0);
}

/* Waits for the exception condition (urgent data) of S: 1 set, 0 not within Ms */
static int WaitException(SOCKET S, DWORD Ms)
{
    fd_set Except;
    struct timeval Tv;

    FD_ZERO(&Except);
    FD_SET(S, &Except);
    Tv.tv_sec = Ms / 1000;
    Tv.tv_usec = (Ms % 1000) * 1000;
    return select(0, NULL, NULL, &Except, &Tv);
}

/* Reads the stream of S until Want bytes or Ms passed (or the end): the count read */
static int RecvStream(SOCKET S, char *Buffer, int Want, DWORD Ms)
{
    DWORD Start = GetTickCount();
    int Got = 0, Count;
    fd_set Read;
    struct timeval Tv = { 0, 50000 };

    while (Got < Want && GetTickCount() - Start < Ms)
    {
        FD_ZERO(&Read);
        FD_SET(S, &Read);
        if (select(0, &Read, NULL, NULL, &Tv) <= 0)
            continue;
        Count = recv(S, Buffer + Got, Want - Got, 0);
        if (Count <= 0)
            break;
        Got += Count;
    }
    return Got;
}

/* recv(MSG_OOB) that does not wait: a blocking one without urgent data reads the stream instead */
static int RecvOob(SOCKET S, char *Byte)
{
    u_long NonBlocking = 1, Blocking = 0;
    int Count, Error;
    BOOL Switched = (ioctlsocket(S, FIONBIO, &NonBlocking) == 0);

    Count = recv(S, Byte, 1, MSG_OOB);
    Error = WSAGetLastError();
    if (Switched)
        ioctlsocket(S, FIONBIO, &Blocking);
    WSASetLastError(Error);
    return Count;
}

/* A send of all of Data with MSG_OOB, as an application does it: what a blocking send did not take is sent again
 * with the flag, so the urgent byte is the last one */
static BOOL SendAllOob(SOCKET S, const char *Data, int Length)
{
    int Count;

    while (Length > 0)
    {
        Count = send(S, Data, Length, MSG_OOB);
        if (Count <= 0)
            return FALSE;
        Data += Count;
        Length -= Count;
    }
    return TRUE;
}

static BOOL AtMark(SOCKET S)
{
    u_long Mark = 0xdead;
    ok(ioctlsocket(S, SIOCATMARK, &Mark) == 0, "SIOCATMARK failed with %d\n", WSAGetLastError());
    return Mark != 0;
}

/* The urgent byte is apart from the stream: exception, SIOCATMARK FALSE, recv(MSG_OOB), then at the mark */
static void TestBasic(int Family)
{
    SOCKET Client, Server;
    char Buffer[16], Byte = 0;
    int Count;

    if (!MakePair(Family, &Client, &Server))
    {
        ok(0, "family %d: no connection, error %d\n", Family, WSAGetLastError());
        return;
    }
    ok(AtMark(Server), "family %d: not at the mark before any urgent data\n", Family);
    ok(send(Client, "abc", 3, 0) == 3, "send failed %d\n", WSAGetLastError());
    ok(send(Client, "X", 1, MSG_OOB) == 1, "send(MSG_OOB) failed %d\n", WSAGetLastError());
    ok(WaitException(Server, WAIT_MS) == 1, "family %d: no exception for urgent data\n", Family);
    ok(!AtMark(Server), "family %d: at the mark while urgent data waits\n", Family);

    Count = recv(Server, &Byte, 1, MSG_OOB | MSG_PEEK);
    ok(Count == 1 && Byte == 'X', "family %d: peek of the urgent byte: %d '%c'\n", Family, Count, Byte);
    ok(!AtMark(Server), "family %d: a peek took the urgent byte\n", Family);

    Byte = 0;
    Count = RecvOob(Server, &Byte);
    ok(Count == 1 && Byte == 'X', "family %d: recv(MSG_OOB) %d '%c' (error %d)\n", Family, Count, Byte, WSAGetLastError());
    ok(AtMark(Server), "family %d: not at the mark after the urgent byte was read\n", Family);
    ok(WaitException(Server, 0) == 0, "family %d: exception after the urgent byte was read\n", Family);

    Count = RecvStream(Server, Buffer, 3, WAIT_MS);
    ok(Count == 3 && !memcmp(Buffer, "abc", 3), "family %d: stream %d bytes '%.*s'\n", Family, Count, Count, Buffer);
    /* The urgent byte is not in the stream */
    Count = RecvStream(Server, Buffer, 1, 300);
    ok(Count == 0, "family %d: %d more stream bytes ('%c')\n", Family, Count, Buffer[0]);

    closesocket(Client);
    closesocket(Server);
}

/* SO_OOBINLINE on the accepted socket: the urgent byte is in the stream */
static void TestInline(void)
{
    SOCKET Client, Server;
    BOOL On = TRUE;
    char Buffer[16], Byte;
    int Count;

    if (!MakePair(AF_INET, &Client, &Server))
    {
        ok(0, "no connection, error %d\n", WSAGetLastError());
        return;
    }
    ok(!setsockopt(Server, SOL_SOCKET, SO_OOBINLINE, (char *)&On, sizeof(On)), "SO_OOBINLINE failed\n");
    ok(send(Client, "abc", 3, 0) == 3, "send failed %d\n", WSAGetLastError());
    ok(send(Client, "X", 1, MSG_OOB) == 1, "send(MSG_OOB) failed %d\n", WSAGetLastError());
    Count = RecvStream(Server, Buffer, 4, WAIT_MS);
    ok(Count == 4 && !memcmp(Buffer, "abcX", 4), "inline stream %d bytes '%.*s'\n", Count, Count, Buffer);
    Count = recv(Server, &Byte, sizeof(Byte), MSG_OOB);
    ok(Count == SOCKET_ERROR && WSAGetLastError() == WSAEINVAL, "inline recv(MSG_OOB) %d error %d\n", Count, WSAGetLastError());
    closesocket(Client);
    closesocket(Server);
}

/* A listener with SO_OOBINLINE; the client sends data and an urgent byte before accept(): all of it is in the
 * stream of the accepted socket (it was taken out of the stream before the accepted socket had the option, and
 * lost) */
static void TestListenerInline(int Family)
{
    SOCKET Client, Server;
    char Buffer[16];
    int Count;
    BOOL On = FALSE;
    int Len = sizeof(On);

    if (!MakePairEx(Family, &Client, &Server, TRUE, "abc", 'X'))
    {
        ok(0, "family %d: no connection, error %d\n", Family, WSAGetLastError());
        return;
    }
    ok(!getsockopt(Server, SOL_SOCKET, SO_OOBINLINE, (char *)&On, &Len) && On, "accepted socket not inline\n");
    Count = RecvStream(Server, Buffer, 4, WAIT_MS);
    ok(Count == 4 && !memcmp(Buffer, "abcX", 4), "family %d: listener inline, stream %d bytes '%.*s'\n",
       Family, Count, Count, Buffer);
    ok(WaitException(Server, 0) == 0, "family %d: listener inline, exception reported\n", Family);
    closesocket(Client);
    closesocket(Server);
}

/* Data, an urgent byte and the end of the stream all come before accept(): the urgent byte is still there
 * (it was lost: no exception, recv(MSG_OOB) WSAEWOULDBLOCK) */
static void TestUrgentThenEnd(int Family)
{
    SOCKET Client, Server;
    char Buffer[16], Byte = 0;
    int Count;

    ShutBeforeAccept = TRUE;
    if (!MakePairEx(Family, &Client, &Server, FALSE, "abc", 'X'))
    {
        ShutBeforeAccept = FALSE;
        ok(0, "family %d: no connection, error %d\n", Family, WSAGetLastError());
        return;
    }
    ShutBeforeAccept = FALSE;
    Count = RecvStream(Server, Buffer, sizeof(Buffer), WAIT_MS);
    ok(Count == 3 && !memcmp(Buffer, "abc", 3), "family %d: stream %d bytes '%.*s'\n", Family, Count, Count, Buffer);
    ok(WaitException(Server, WAIT_MS) == 1, "family %d: no exception for the urgent byte before the end\n", Family);
    Count = RecvOob(Server, &Byte);
    ok(Count == 1 && Byte == 'X', "family %d: recv(MSG_OOB) %d '%c' (error %d)\n", Family, Count, Byte, WSAGetLastError());
    closesocket(Client);
    closesocket(Server);
}

/* Data, an urgent byte and the end of the stream sent at once to an accepted socket that reads with select (read and
 * exception) until the end of the stream: the urgent byte is reported before the end (it could come only after it) */
static void TestUrgentBeforeEof(void)
{
    static char Data[4096];
    int i, Seen = 0, Short = 0;

    for (i = 0; i < 100; i++)
    {
        SOCKET Client, Server;
        int Got = 0, Count, Urgent = 0;
        char Buffer[8192], Byte;

        if (!MakePair(AF_INET, &Client, &Server))
        {
            ok(0, "no connection, error %d\n", WSAGetLastError());
            break;
        }
        send(Client, Data, sizeof(Data), 0);
        send(Client, "U", 1, MSG_OOB);
        shutdown(Client, SD_SEND);
        for (;;)
        {
            fd_set Read, Except;
            struct timeval Tv = { 5, 0 };

            FD_ZERO(&Read);
            FD_ZERO(&Except);
            FD_SET(Server, &Read);
            FD_SET(Server, &Except);
            if (select(0, &Read, NULL, &Except, &Tv) <= 0)
                break;
            if (FD_ISSET(Server, &Except) && RecvOob(Server, &Byte) == 1 && Byte == 'U')
                Urgent = 1;
            if (FD_ISSET(Server, &Read))
            {
                Count = recv(Server, Buffer, sizeof(Buffer), 0);
                if (Count <= 0)
                    break;
                Got += Count;
            }
        }
        Seen += Urgent;
        if (Got != (int)sizeof(Data))
            Short++;
        closesocket(Client);
        closesocket(Server);
    }
    ok(Seen == 100, "urgent byte reported before the end of the stream in %d of 100 connections\n", Seen);
    ok(Short == 0, "%d of 100 streams short\n", Short);
}

/* SO_OOBINLINE switched on while an urgent byte waits out of the stream: it is not reported as an exception
 * while it cannot be read, and is again (and readable) once the option is off */
static void TestInlineSwitch(void)
{
    SOCKET Client, Server;
    BOOL On = TRUE, Off = FALSE;
    char Byte = 0, Buffer[16];
    int Count;

    if (!MakePair(AF_INET, &Client, &Server))
    {
        ok(0, "no connection, error %d\n", WSAGetLastError());
        return;
    }
    ok(send(Client, "ab", 2, 0) == 2, "send failed %d\n", WSAGetLastError());
    ok(send(Client, "Y", 1, MSG_OOB) == 1, "send(MSG_OOB) failed %d\n", WSAGetLastError());
    ok(WaitException(Server, WAIT_MS) == 1, "no exception for urgent data\n");

    ok(!setsockopt(Server, SOL_SOCKET, SO_OOBINLINE, (char *)&On, sizeof(On)), "SO_OOBINLINE on failed\n");
    ok(WaitException(Server, 200) == 0, "exception reported while inline cannot read the urgent byte\n");

    ok(!setsockopt(Server, SOL_SOCKET, SO_OOBINLINE, (char *)&Off, sizeof(Off)), "SO_OOBINLINE off failed\n");
    ok(WaitException(Server, WAIT_MS) == 1, "no exception after SO_OOBINLINE was switched off\n");
    Count = RecvOob(Server, &Byte);
    ok(Count == 1 && Byte == 'Y', "recv(MSG_OOB) after the switch %d '%c' (error %d)\n", Count, Byte, WSAGetLastError());
    Count = RecvStream(Server, Buffer, 2, WAIT_MS);
    ok(Count == 2 && !memcmp(Buffer, "ab", 2), "stream %d bytes '%.*s'\n", Count, Count, Buffer);
    closesocket(Client);
    closesocket(Server);
}

/* One send with MSG_OOB of 200 KB: the last byte is urgent, the stream has every other byte in order */
static void TestLongUrgentSend(void)
{
    SOCKET Client, Server;
    const int Total = 200 * 1024;
    char *Data, *Got, Byte = 0;
    int i, Count, Bad = -1;

    if (!MakePair(AF_INET, &Client, &Server))
    {
        ok(0, "no connection, error %d\n", WSAGetLastError());
        return;
    }
    Data = HeapAlloc(GetProcessHeap(), 0, Total);
    Got = HeapAlloc(GetProcessHeap(), 0, Total);
    for (i = 0; i < Total; i++)
        Data[i] = (char)(i * 7 + (i >> 9));
    Data[Total - 1] = 'U';

    /* (A blocking send with MSG_OOB may return having taken part of it: the application sends the rest) */
    ok(SendAllOob(Client, Data, Total), "long send(MSG_OOB) failed %d\n", WSAGetLastError());
    Count = RecvStream(Server, Got, Total - 1, 20000);
    ok(Count == Total - 1, "stream %d bytes of %d\n", Count, Total - 1);
    for (i = 0; i < Count && Bad < 0; i++)
        if (Got[i] != Data[i])
            Bad = i;
    ok(Bad < 0, "stream differs at %d\n", Bad);
    ok(WaitException(Server, WAIT_MS) == 1, "no exception for the urgent byte of a long send\n");
    Count = RecvOob(Server, &Byte);
    ok(Count == 1 && Byte == 'U', "recv(MSG_OOB) %d '%c' (error %d)\n", Count, Byte, WSAGetLastError());
    Count = RecvStream(Server, Got, 1, 300);
    ok(Count == 0, "%d stream bytes after the urgent byte\n", Count);

    HeapFree(GetProcessHeap(), 0, Data);
    HeapFree(GetProcessHeap(), 0, Got);
    closesocket(Client);
    closesocket(Server);
}

typedef struct _URG_SENDER
{
    SOCKET Socket;
    int Result;
    DWORD Error;
} URG_SENDER;

static DWORD WINAPI BlockedUrgentSend(LPVOID Param)
{
    URG_SENDER *Sender = Param;

    Sender->Result = send(Sender->Socket, "Z", 1, MSG_OOB);
    Sender->Error = WSAGetLastError();
    return 0;
}

/* The peer does not read until the sender's buffers are full; an urgent send waits behind them. Once the peer
 * reads, every byte of the stream comes, and the urgent byte apart from it */
static void TestUrgentBehindFullWindow(void)
{
    SOCKET Client, Server;
    static char Block[8192], Buffer[65536];
    u_long NonBlocking = 1, Blocking = 0;
    LONG64 Sent = 0, Received = 0;
    URG_SENDER Sender;
    HANDLE Thread;
    int Count, i;
    char Byte = 0;
    DWORD Start;
    BOOL Ordered = TRUE;

    if (!MakePair(AF_INET, &Client, &Server))
    {
        ok(0, "no connection, error %d\n", WSAGetLastError());
        return;
    }
    ioctlsocket(Client, FIONBIO, &NonBlocking);
    for (i = 0; i < 4096; i++)
    {
        int k;
        for (k = 0; k < (int)sizeof(Block); k++)
            Block[k] = (char)((Sent + k) % 251);
        Count = send(Client, Block, sizeof(Block), 0);
        if (Count <= 0)
            break;
        Sent += Count;
    }
    ok(Count == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK, "the sender never blocked (%d, %d)\n",
       Count, WSAGetLastError());
    ioctlsocket(Client, FIONBIO, &Blocking);

    Sender.Socket = Client;
    Sender.Result = -2;
    Thread = CreateThread(NULL, 0, BlockedUrgentSend, &Sender, 0, NULL);
    Sleep(300);

    Start = GetTickCount();
    while (Received < Sent && GetTickCount() - Start < 30000)
    {
        Count = RecvStream(Server, Buffer, sizeof(Buffer), 200);
        for (i = 0; i < Count && Ordered; i++)
            if (Buffer[i] != (char)((Received + i) % 251))
                Ordered = FALSE;
        Received += Count;
    }
    ok(WaitForSingleObject(Thread, WAIT_MS) == WAIT_OBJECT_0, "the urgent send did not finish\n");
    CloseHandle(Thread);
    ok(Sender.Result == 1, "urgent send %d error %lu\n", Sender.Result, Sender.Error);
    ok(Received == Sent, "stream %I64d of %I64d bytes\n", Received, Sent);
    ok(Ordered, "stream out of order\n");
    ok(WaitException(Server, WAIT_MS) == 1, "no exception for the urgent byte\n");
    Count = RecvOob(Server, &Byte);
    ok(Count == 1 && Byte == 'Z', "recv(MSG_OOB) %d '%c' (error %d)\n", Count, Byte, WSAGetLastError());
    closesocket(Client);
    closesocket(Server);
}

/* Three urgent bytes before the reader looks: the stream keeps exactly its own bytes, and every urgent byte is read,
 * in order (Windows, measured: oob 'ABC', stream '123') */
static void TestSeveralUrgent(int Family)
{
    SOCKET Client, Server;
    char Buffer[16], Byte;
    int Count, Urgent = 0;
    char Oob[8] = "";

    if (!MakePair(Family, &Client, &Server))
    {
        ok(0, "family %d: no connection, error %d\n", Family, WSAGetLastError());
        return;
    }
    send(Client, "1", 1, 0);
    send(Client, "A", 1, MSG_OOB);
    Sleep(50);
    send(Client, "2", 1, 0);
    send(Client, "B", 1, MSG_OOB);
    Sleep(50);
    send(Client, "3", 1, 0);
    send(Client, "C", 1, MSG_OOB);
    Sleep(300);

    while (Urgent < 4)
    {
        Byte = 0;
        Count = RecvOob(Server, &Byte);
        if (Count != 1)
            break;
        Oob[Urgent++] = Byte;
    }
    Oob[Urgent] = 0;
    ok(Urgent == 3 && !strcmp(Oob, "ABC"), "family %d: urgent bytes %d '%s' (error %d)\n", Family, Urgent, Oob,
       WSAGetLastError());
    ok(WaitException(Server, 0) == 0, "family %d: exception after every urgent byte was read\n", Family);
    shutdown(Client, SD_SEND);
    Count = RecvStream(Server, Buffer, sizeof(Buffer), 1000);
    ok(Count == 3 && !memcmp(Buffer, "123", 3), "family %d: stream %d bytes '%.*s'\n", Family, Count, Count, Buffer);
    closesocket(Client);
    closesocket(Server);
}

/* Urgent bytes one after the other, more than the transport keeps for the reader: none is lost, in order */
static void TestManyUrgent(int Family)
{
    SOCKET Client, Server;
    char Byte, Got[64];
    int i, Count, Urgent = 0;
    char Expected[64];

    if (!MakePair(Family, &Client, &Server))
    {
        ok(0, "family %d: no connection, error %d\n", Family, WSAGetLastError());
        return;
    }
    for (i = 0; i < 40; i++)
    {
        char Data = (char)('a' + i % 26), Urgent1 = (char)('A' + i % 26);

        Expected[i] = Urgent1;
        send(Client, &Data, 1, 0);
        send(Client, &Urgent1, 1, MSG_OOB);
        Sleep(20);
    }
    Expected[40] = 0;
    Sleep(300);
    while (Urgent < 60 && (Count = RecvOob(Server, &Byte)) == 1)
        Got[Urgent++] = Byte;
    Got[Urgent] = 0;
    ok(Urgent == 40 && !strcmp(Got, Expected), "family %d: %d urgent bytes of 40: '%s'\n", Family, Urgent, Got);
    closesocket(Client);
    closesocket(Server);
}

/* SO_OOBINLINE switched on after the urgent bytes arrived: they are in the stream where they came (Windows, measured:
 * 'ab' Y 'cd' reads as 'abYcd') */
static void TestInlineAfterArrival(int Family)
{
    static const struct
    {
        const char *Name;
        const char *Parts[6]; /* a part with a leading '!' is sent with MSG_OOB */
        const char *Expected;
    } Rows[] =
    {
        { "middle", { "ab", "!Y", "cd", NULL }, "abYcd" },
        { "end", { "ab", "!Y", NULL }, "abY" },
        { "start", { "!Y", "ab", NULL }, "Yab" },
        { "two", { "a", "!X", "b", "!Z", "c", NULL }, "aXbZc" },
    };
    unsigned int Row;

    for (Row = 0; Row < ARRAY_SIZE(Rows); Row++)
    {
        SOCKET Client, Server;
        BOOL On = TRUE;
        char Buffer[16];
        int Count, Part, Want = (int)strlen(Rows[Row].Expected);

        if (!MakePair(Family, &Client, &Server))
        {
            ok(0, "family %d: no connection, error %d\n", Family, WSAGetLastError());
            return;
        }
        for (Part = 0; Rows[Row].Parts[Part]; Part++)
        {
            const char *Text = Rows[Row].Parts[Part];

            if (Text[0] == '!')
                ok(send(Client, Text + 1, 1, MSG_OOB) == 1, "send(MSG_OOB) failed %d\n", WSAGetLastError());
            else
                ok(send(Client, Text, (int)strlen(Text), 0) == (int)strlen(Text), "send failed %d\n", WSAGetLastError());
            Sleep(50);
        }
        Sleep(300);
        ok(!setsockopt(Server, SOL_SOCKET, SO_OOBINLINE, (char *)&On, sizeof(On)), "SO_OOBINLINE failed\n");
        shutdown(Client, SD_SEND);
        memset(Buffer, 0, sizeof(Buffer));
        Count = RecvStream(Server, Buffer, Want, 2000);
        ok(Count == Want && !memcmp(Buffer, Rows[Row].Expected, Want), "family %d, %s: stream %d bytes '%.*s', want '%s'\n",
           Family, Rows[Row].Name, Count, Count, Buffer, Rows[Row].Expected);
        Count = RecvStream(Server, Buffer, 1, 300);
        ok(Count == 0, "family %d, %s: %d bytes more\n", Family, Rows[Row].Name, Count);
        closesocket(Client);
        closesocket(Server);
    }
}

/* The urgent byte in the middle of a stream much longer than the receive window, SO_OOBINLINE switched on after it was sent
 * (the bytes before it may not have reached the socket's buffer yet): every byte comes in order, whatever the size of the
 * reads */
static void TestInlineLargeStream(int Family)
{
    static const int ReadSizes[] = { 131072, 997 };
    const int Before = 50000, After = 49999, Total = Before + 1 + After;
    unsigned int Row;

    for (Row = 0; Row < ARRAY_SIZE(ReadSizes); Row++)
    {
        SOCKET Client, Server;
        BOOL On = TRUE;
        char *Data, *Got;
        int i, Count, Got_ = 0, Bad = -1;
        DWORD Start;

        if (!MakePair(Family, &Client, &Server))
        {
            ok(0, "family %d: no connection, error %d\n", Family, WSAGetLastError());
            return;
        }
        Data = HeapAlloc(GetProcessHeap(), 0, Total);
        Got = HeapAlloc(GetProcessHeap(), 0, Total + 1);
        for (i = 0; i < Total; i++)
            Data[i] = (char)(i * 13 + (i >> 8));
        Data[Before] = 'Y';

        ok(send(Client, Data, Before, 0) == Before, "send failed %d\n", WSAGetLastError());
        ok(send(Client, "Y", 1, MSG_OOB) == 1, "send(MSG_OOB) failed %d\n", WSAGetLastError());
        ok(send(Client, Data + Before + 1, After, 0) == After, "send failed %d\n", WSAGetLastError());
        shutdown(Client, SD_SEND);
        Sleep(500);
        ok(!setsockopt(Server, SOL_SOCKET, SO_OOBINLINE, (char *)&On, sizeof(On)), "SO_OOBINLINE failed\n");

        Start = GetTickCount();
        while (Got_ < Total + 1 && GetTickCount() - Start < 20000)
        {
            Count = recv(Server, Got + Got_, ReadSizes[Row] < Total + 1 - Got_ ? ReadSizes[Row] : Total + 1 - Got_, 0);
            if (Count <= 0)
                break;
            Got_ += Count;
        }
        for (i = 0; i < Got_ && i < Total && Bad < 0; i++)
            if (Got[i] != Data[i])
                Bad = i;
        ok(Got_ == Total && Bad < 0, "family %d, reads of %d: %d bytes of %d, first difference at %d\n", Family,
           ReadSizes[Row], Got_, Total, Bad);
        HeapFree(GetProcessHeap(), 0, Data);
        HeapFree(GetProcessHeap(), 0, Got);
        closesocket(Client);
        closesocket(Server);
    }
}

/* One recv across the mark returns the stream without the urgent byte (Windows, measured: 'ab' X 'cd' reads 'abcd', not at
 * the mark before or after) */
static void TestRecvAcrossMark(int Family)
{
    SOCKET Client, Server;
    char Buffer[16];
    int Count;

    if (!MakePair(Family, &Client, &Server))
    {
        ok(0, "family %d: no connection, error %d\n", Family, WSAGetLastError());
        return;
    }
    send(Client, "ab", 2, 0);
    send(Client, "X", 1, MSG_OOB);
    send(Client, "cd", 2, 0);
    Sleep(300);
    ok(!AtMark(Server), "family %d: at the mark before the read\n", Family);
    memset(Buffer, 0, sizeof(Buffer));
    Count = recv(Server, Buffer, sizeof(Buffer) - 1, 0);
    ok(Count == 4 && !memcmp(Buffer, "abcd", 4), "family %d: recv %d bytes '%s'\n", Family, Count, Buffer);
    ok(!AtMark(Server), "family %d: at the mark after the read\n", Family);
    closesocket(Client);
    closesocket(Server);
}

typedef struct _URG_LATE_SENDER
{
    SOCKET Socket;
    char Byte;
} URG_LATE_SENDER;

static DWORD WINAPI LateUrgentSend(LPVOID Param)
{
    URG_LATE_SENDER *Sender = Param;

    Sleep(500);
    send(Sender->Socket, &Sender->Byte, 1, MSG_OOB);
    return 0;
}

/* A blocking recv(MSG_OOB) with no urgent data waits for it, and does not read the stream instead (Windows, measured:
 * with 3 normal bytes waiting it blocks the 2 s of the receive timeout and fails with WSAETIMEDOUT, reading nothing) */
static void TestBlockingOobRecv(int Family)
{
    SOCKET Client, Server;
    char Buffer[16];
    DWORD Timeout = 1500, Start, Elapsed;
    int Count, Error;
    URG_LATE_SENDER Sender;
    HANDLE Thread;

    if (!MakePair(Family, &Client, &Server))
    {
        ok(0, "family %d: no connection, error %d\n", Family, WSAGetLastError());
        return;
    }
    send(Client, "abc", 3, 0);
    Sleep(200);
    ok(!setsockopt(Server, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout)), "SO_RCVTIMEO failed\n");
    Start = GetTickCount();
    Count = recv(Server, Buffer, sizeof(Buffer), MSG_OOB);
    Error = WSAGetLastError();
    Elapsed = GetTickCount() - Start;
    ok(Count == SOCKET_ERROR && Error == WSAETIMEDOUT, "family %d: blocking recv(MSG_OOB) %d, error %d, after %lu ms\n",
       Family, Count, Error, Elapsed);
    ok(Elapsed >= 1000, "family %d: it returned after %lu ms\n", Family, Elapsed);
    /* The stream is still there */
    Count = RecvStream(Server, Buffer, 3, WAIT_MS);
    ok(Count == 3 && !memcmp(Buffer, "abc", 3), "family %d: stream %d bytes '%.*s'\n", Family, Count, Count, Buffer);

    /* An urgent byte that comes while it waits ends the wait */
    Timeout = WAIT_MS;
    setsockopt(Server, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    Sender.Socket = Client;
    Sender.Byte = 'U';
    Thread = CreateThread(NULL, 0, LateUrgentSend, &Sender, 0, NULL);
    Start = GetTickCount();
    Buffer[0] = 0;
    Count = recv(Server, Buffer, sizeof(Buffer), MSG_OOB);
    Error = WSAGetLastError();
    Elapsed = GetTickCount() - Start;
    ok(Count == 1 && Buffer[0] == 'U', "family %d: recv(MSG_OOB) %d '%c' (error %d) after %lu ms\n", Family, Count, Buffer[0],
       Error, Elapsed);
    ok(Elapsed < 3000, "family %d: it took %lu ms\n", Family, Elapsed);
    WaitForSingleObject(Thread, WAIT_MS);
    CloseHandle(Thread);
    closesocket(Client);
    closesocket(Server);
}

/* An overlapped WSASend with MSG_OOB of more than the send buffer completes with all of it (the peer reads while it
 * is pending), the last byte is urgent */
static void TestOverlappedOobSend(int Family)
{
    SOCKET Client, Server;
    const int Total = 200 * 1024;
    char *Data, *Got, Byte = 0;
    WSAOVERLAPPED Overlapped;
    WSABUF Buffer;
    DWORD Sent = 0, Flags = 0;
    int Count, i, Bad = -1, Result;

    if (!MakePair(Family, &Client, &Server))
    {
        ok(0, "family %d: no connection, error %d\n", Family, WSAGetLastError());
        return;
    }
    Data = HeapAlloc(GetProcessHeap(), 0, Total);
    Got = HeapAlloc(GetProcessHeap(), 0, Total);
    for (i = 0; i < Total; i++)
        Data[i] = (char)(i * 11 + (i >> 8));
    Data[Total - 1] = 'U';

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = WSACreateEvent();
    Buffer.buf = Data;
    Buffer.len = Total;
    Result = WSASend(Client, &Buffer, 1, &Sent, MSG_OOB, &Overlapped, NULL);
    ok(Result == 0 || WSAGetLastError() == WSA_IO_PENDING, "family %d: WSASend(MSG_OOB) failed %d\n", Family,
       WSAGetLastError());
    Count = RecvStream(Server, Got, Total - 1, 20000);
    ok(Count == Total - 1, "family %d: stream %d bytes of %d\n", Family, Count, Total - 1);
    for (i = 0; i < Count && Bad < 0; i++)
        if (Got[i] != Data[i])
            Bad = i;
    ok(Bad < 0, "family %d: stream differs at %d\n", Family, Bad);
    ok(WSAGetOverlappedResult(Client, &Overlapped, &Sent, TRUE, &Flags) && Sent == (DWORD)Total,
       "family %d: overlapped send completed with %lu of %d bytes (error %d)\n", Family, Sent, Total, WSAGetLastError());
    ok(WaitException(Server, WAIT_MS) == 1, "family %d: no exception for the urgent byte\n", Family);
    Count = RecvOob(Server, &Byte);
    ok(Count == 1 && Byte == 'U', "family %d: recv(MSG_OOB) %d '%c' (error %d)\n", Family, Count, Byte, WSAGetLastError());
    Count = RecvStream(Server, Got, 1, 300);
    ok(Count == 0, "family %d: %d stream bytes after the urgent byte\n", Family, Count);

    WSACloseEvent(Overlapped.hEvent);
    HeapFree(GetProcessHeap(), 0, Data);
    HeapFree(GetProcessHeap(), 0, Got);
    closesocket(Client);
    closesocket(Server);
}

/* A blocking send(MSG_OOB) of more than the send buffer, the peer not reading: it takes all of it (Windows, measured:
 * 204800 of 204800) and the last byte is the urgent one */
static void TestBlockingOobSend(int Family)
{
    SOCKET Client, Server;
    const int Total = 200 * 1024;
    char *Data, *Got, Byte = 0;
    DWORD Timeout = 10000;
    int Count, Sent, i, Bad = -1;

    if (!MakePair(Family, &Client, &Server))
    {
        ok(0, "family %d: no connection, error %d\n", Family, WSAGetLastError());
        return;
    }
    Data = HeapAlloc(GetProcessHeap(), 0, Total);
    Got = HeapAlloc(GetProcessHeap(), 0, Total);
    for (i = 0; i < Total; i++)
        Data[i] = (char)(i * 7 + (i >> 9));
    Data[Total - 1] = 'U';
    setsockopt(Client, SOL_SOCKET, SO_SNDTIMEO, (char *)&Timeout, sizeof(Timeout));
    Sent = send(Client, Data, Total, MSG_OOB);
    ok(Sent == Total, "family %d: send(%d, MSG_OOB) returned %d (error %d)\n", Family, Total, Sent, WSAGetLastError());
    if (Sent > 0)
    {
        Count = RecvStream(Server, Got, Sent - 1, 20000);
        ok(Count == Sent - 1, "family %d: stream %d bytes of %d\n", Family, Count, Sent - 1);
        for (i = 0; i < Count && Bad < 0; i++)
            if (Got[i] != Data[i])
                Bad = i;
        ok(Bad < 0, "family %d: stream differs at %d\n", Family, Bad);
        Count = RecvOob(Server, &Byte);
        ok(Count == 1 && Byte == 'U', "family %d: recv(MSG_OOB) %d '%c' (error %d)\n", Family, Count, Byte, WSAGetLastError());
    }
    HeapFree(GetProcessHeap(), 0, Data);
    HeapFree(GetProcessHeap(), 0, Got);
    closesocket(Client);
    closesocket(Server);
}

/* FD_OOB through WSAEventSelect */
static void TestEventOob(void)
{
    SOCKET Client, Server;
    WSANETWORKEVENTS Events;
    WSAEVENT Event;
    char Byte = 0;

    if (!MakePair(AF_INET, &Client, &Server))
    {
        ok(0, "no connection, error %d\n", WSAGetLastError());
        return;
    }
    Event = WSACreateEvent();
    ok(!WSAEventSelect(Server, Event, FD_OOB | FD_READ), "WSAEventSelect failed %d\n", WSAGetLastError());
    send(Client, "Q", 1, MSG_OOB);
    ok(WaitForSingleObject(Event, WAIT_MS) == WAIT_OBJECT_0, "no event for urgent data\n");
    ZeroMemory(&Events, sizeof(Events));
    ok(!WSAEnumNetworkEvents(Server, Event, &Events), "WSAEnumNetworkEvents failed %d\n", WSAGetLastError());
    ok(Events.lNetworkEvents & FD_OOB, "events %lx without FD_OOB\n", Events.lNetworkEvents);
    ok(RecvOob(Server, &Byte) == 1 && Byte == 'Q', "recv(MSG_OOB) '%c' (error %d)\n", Byte, WSAGetLastError());
    WSAEventSelect(Server, NULL, 0);
    WSACloseEvent(Event);
    closesocket(Client);
    closesocket(Server);
}

/* Connections closed with urgent data in flight, by either side */
static void TestCloseWithUrgent(void)
{
    SOCKET Client, Server;
    char Buffer[64];
    int i, Failed = 0;
    BOOL V6 = Ipv6SocketsOn();

    for (i = 0; i < 200; i++)
    {
        if (!MakePair(((i & 1) && V6) ? AF_INET6 : AF_INET, &Client, &Server))
        {
            Failed++;
            continue;
        }
        send(Client, "data", 4, 0);
        send(Client, "!", 1, MSG_OOB);
        if (i % 3 == 0)
        {
            closesocket(Client);
            RecvStream(Server, Buffer, sizeof(Buffer), 50);
            closesocket(Server);
        }
        else if (i % 3 == 1)
        {
            closesocket(Server);
            send(Client, "?", 1, MSG_OOB);
            closesocket(Client);
        }
        else
        {
            closesocket(Server);
            closesocket(Client);
        }
    }
    ok(Failed == 0, "%d of 200 connections failed\n", Failed);
}

/* A reset discards the stream that was not read; with SO_OOBINLINE switched on after an urgent byte arrived, that byte is
 * part of the stream and goes with it: the next recv reports the reset (this stack's rule for the unread stream, not a
 * Windows row) */
static void TestInlineThenReset(int Family)
{
    SOCKET Client, Server;
    struct linger Linger = { 1, 0 };
    BOOL On = TRUE;
    DWORD Timeout = 2000;
    u_long Unread = 12345;
    char Buffer[16];
    int Count, Error;

    if (!MakePair(Family, &Client, &Server))
    {
        ok(0, "family %d: no connection, error %d\n", Family, WSAGetLastError());
        return;
    }
    send(Client, "ab", 2, 0);
    Sleep(50);
    send(Client, "Y", 1, MSG_OOB);
    Sleep(50);
    send(Client, "cd", 2, 0);
    Sleep(300);
    ok(!setsockopt(Server, SOL_SOCKET, SO_OOBINLINE, (char *)&On, sizeof(On)), "SO_OOBINLINE failed\n");
    setsockopt(Client, SOL_SOCKET, SO_LINGER, (char *)&Linger, sizeof(Linger));
    closesocket(Client);
    Sleep(500);
    ok(!ioctlsocket(Server, FIONREAD, &Unread) && Unread == 0, "family %d: FIONREAD %lu after the reset\n", Family, Unread);
    setsockopt(Server, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    memset(Buffer, 0, sizeof(Buffer));
    Count = recv(Server, Buffer, sizeof(Buffer) - 1, 0);
    Error = WSAGetLastError();
    ok(Count == SOCKET_ERROR && Error == WSAECONNRESET, "family %d: recv after the reset %d '%s', error %d\n", Family, Count,
       Count > 0 ? Buffer : "", Error);
    closesocket(Server);
}

START_TEST(urgent)
{
    WSADATA Wsa;

    ok(!WSAStartup(MAKEWORD(2, 2), &Wsa), "WSAStartup failed\n");

    TestBasic(AF_INET);
    if (Ipv6SocketsOn())
        TestBasic(AF_INET6);
    else
        skip("no IPv6 sockets\n");
    TestInline();
    TestListenerInline(AF_INET);
    if (Ipv6SocketsOn())
        TestListenerInline(AF_INET6);
    TestUrgentThenEnd(AF_INET);
    if (Ipv6SocketsOn())
        TestUrgentThenEnd(AF_INET6);
    TestUrgentBeforeEof();
    TestInlineSwitch();
    TestLongUrgentSend();
    TestUrgentBehindFullWindow();
    TestSeveralUrgent(AF_INET);
    TestManyUrgent(AF_INET);
    TestInlineAfterArrival(AF_INET);
    TestInlineLargeStream(AF_INET);
    TestRecvAcrossMark(AF_INET);
    TestBlockingOobRecv(AF_INET);
    TestBlockingOobSend(AF_INET);
    TestOverlappedOobSend(AF_INET);
    TestInlineThenReset(AF_INET);
    if (Ipv6SocketsOn())
    {
        TestInlineThenReset(AF_INET6);
        TestSeveralUrgent(AF_INET6);
        TestManyUrgent(AF_INET6);
        TestInlineAfterArrival(AF_INET6);
        TestInlineLargeStream(AF_INET6);
        TestRecvAcrossMark(AF_INET6);
        TestBlockingOobRecv(AF_INET6);
        TestBlockingOobSend(AF_INET6);
        TestOverlappedOobSend(AF_INET6);
    }
    TestEventOob();
    TestCloseWithUrgent();

    WSACleanup();
}
