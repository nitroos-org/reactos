/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A recv returns what is queued (up to its buffer), and an echo exchange of a
 *              program that sends 64 KB and then reads what is ready does not fall behind
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows Server 2022 (loopback): with 64 KB queued a recv with a 64 KB buffer returns
 * 64 KB, and a 64 MB echo exchange that sends 64 KB and then does one recv of what is ready
 * finishes in about 0.2 s with at most 256 KB unread. A receive buffer of 8 KB made every recv
 * return 8 KB: the unread data of that exchange grew to tens of MB and it stalled for seconds
 * or never finished.
 */

#include "ws2_32.h"

#define CHUNK       65536
#define EXCHANGE_MB 16

static
BOOL
MakePair(
    _Out_ SOCKET *Client,
    _Out_ SOCKET *Server,
    _In_ INT ReceiveBuffer)
{
    SOCKET Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in Address;
    INT Length = sizeof(Address);

    *Client = *Server = INVALID_SOCKET;
    /* 0: the default, with the receive window that follows the reader */
    if (ReceiveBuffer != 0 && Listener != INVALID_SOCKET)
        setsockopt(Listener, SOL_SOCKET, SO_RCVBUF, (PCHAR)&ReceiveBuffer, sizeof(ReceiveBuffer));
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (Listener == INVALID_SOCKET ||
        bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) != 0 ||
        listen(Listener, 1) != 0 ||
        getsockname(Listener, (struct sockaddr *)&Address, &Length) != 0)
    {
        ok(0, "listener setup failed, error %d\n", WSAGetLastError());
        closesocket(Listener);
        return FALSE;
    }
    *Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ReceiveBuffer != 0)
        setsockopt(*Client, SOL_SOCKET, SO_RCVBUF, (PCHAR)&ReceiveBuffer, sizeof(ReceiveBuffer));
    if (connect(*Client, (struct sockaddr *)&Address, sizeof(Address)) != 0)
    {
        ok(0, "connect failed, error %d\n", WSAGetLastError());
        closesocket(Listener);
        return FALSE;
    }
    *Server = accept(Listener, NULL, NULL);
    closesocket(Listener);
    ok(*Server != INVALID_SOCKET, "accept failed, error %d\n", WSAGetLastError());
    return *Server != INVALID_SOCKET;
}

static
VOID
TestRecvTakesWhatIsQueued(VOID)
{
    static UCHAR Buffer[CHUNK];
    SOCKET Client, Server;
    ULONG Available = 0, Tick, Timeout = 5000;
    INT Sent, Length, Round;

    if (!MakePair(&Client, &Server, 0))
        return;
    setsockopt(Server, SOL_SOCKET, SO_RCVTIMEO, (PCHAR)&Timeout, sizeof(Timeout));
    FillMemory(Buffer, sizeof(Buffer), 0x5A);

    /* From the first recv of a socket on, a recv returns what is queued, up to its buffer (Windows Server 2022) */
    for (Round = 0; Round < 3; Round++)
    {
        Sent = send(Client, (PCHAR)Buffer, CHUNK, 0);
        ok(Sent == CHUNK, "send returned %d, error %d\n", Sent, WSAGetLastError());

        /* Everything arrives on loopback within a moment */
        Tick = GetTickCount();
        Sleep(100);
        while (GetTickCount() - Tick < 3000 &&
               ioctlsocket(Server, FIONREAD, &Available) == 0 && Available < CHUNK)
            Sleep(10);
        Sleep(100);

        ZeroMemory(Buffer, sizeof(Buffer));
        Length = recv(Server, (PCHAR)Buffer, sizeof(Buffer), 0);
        ok(Length > 0, "round %d: recv returned %d, error %d\n", Round, Length, WSAGetLastError());
        ok(Length == CHUNK, "round %d: recv with %d bytes queued returned %d\n", Round, CHUNK, Length);
        if (Length > 0 && Length < CHUNK)
        {
            /* Drains the rest of the chunk */
            while (Length < CHUNK)
            {
                INT More = recv(Server, (PCHAR)Buffer, CHUNK - Length, 0);
                if (More <= 0)
                    break;
                Length += More;
            }
        }
        FillMemory(Buffer, sizeof(Buffer), 0x5A);
    }

    closesocket(Client);
    closesocket(Server);
}

typedef struct
{
    SOCKET Socket;
    volatile LONG Read; /* bytes the echo thread has received so far */
    ULONG LagMs;        /* the echo thread sleeps this long after every 16 chunks (a reader that lags), 0: never */
} ECHO_CONTEXT;

static
DWORD
WINAPI
EchoThread(
    _In_ PVOID Parameter)
{
    ECHO_CONTEXT *Context = Parameter;
    static UCHAR Buffer[CHUNK];
    INT Length, Offset, Written;
    ULONG Count = 0;

    while ((Length = recv(Context->Socket, (PCHAR)Buffer, sizeof(Buffer), 0)) > 0)
    {
        InterlockedExchangeAdd(&Context->Read, Length);
        if (Context->LagMs != 0 && ++Count % 16 == 0)
            Sleep(Context->LagMs);
        for (Offset = 0; Offset < Length; Offset += Written)
        {
            Written = send(Context->Socket, (PCHAR)Buffer + Offset, Length - Offset, 0);
            if (Written <= 0)
                return 1;
        }
    }
    return 0;
}

typedef struct
{
    SOCKET Socket;
    ECHO_CONTEXT *Echo;
    ULONGLONG Total;
    ULONG Lead; /* the sender stays at most this many bytes ahead of the echo thread, 0: it does not wait */
    INT Result;
    ULONGLONG MaxUnread;
    volatile LONG Done;
} EXCHANGE_CONTEXT;

/* With a default socket the receive window of the connection is 2 MB and doubles while the reader is slower
 * than the sender (as on Windows), so how much a sender that does not wait pushes in depends on how long the
 * echo thread is off the CPU: on a loaded 2 CPU system the unread data was 3 to 9 MB although every recv
 * returned what was ready. The exchange on default sockets therefore keeps the sender this far ahead of what
 * the echo thread has received; what is left to measure is the data that came back and that the reading
 * thread has not taken. */
#define EXCHANGE_LEAD (4 * CHUNK)

/* The exchange of a program that sends one chunk and then reads what is ready, once */
static
DWORD
WINAPI
ExchangeThread(
    _In_ PVOID Parameter)
{
    EXCHANGE_CONTEXT *Context = Parameter;
    static UCHAR SendBuffer[CHUNK], RecvBuffer[CHUNK];
    ULONGLONG Sent = 0, Received = 0;

    FillMemory(SendBuffer, sizeof(SendBuffer), 0xA5);
    while (Received < Context->Total)
    {
        fd_set Set;
        struct timeval Timeout = { 0, 0 };
        INT Length;

        if (Sent < Context->Total)
        {
            ULONG Wait = GetTickCount();

            while (Context->Lead != 0 && Sent - (ULONG)Context->Echo->Read > Context->Lead)
            {
                if (GetTickCount() - Wait > 20000)
                    break;
                Sleep(1);
            }
            if (Context->Lead != 0 && Sent - (ULONG)Context->Echo->Read > Context->Lead)
            {
                Context->Result = 4;
                break;
            }
            Length = send(Context->Socket, (PCHAR)SendBuffer, CHUNK, 0);
            if (Length <= 0)
            {
                Context->Result = 1;
                break;
            }
            Sent += Length;
            if (Sent - Received > Context->MaxUnread)
                Context->MaxUnread = Sent - Received;
        }
        /* Once everything is sent the rest of the echo is waited for (it was not before: the last chunk
         * sent was looked for at once and a slow echo thread counted as a stall) */
        if (Sent >= Context->Total)
            Timeout.tv_sec = 20;
        FD_ZERO(&Set);
        FD_SET(Context->Socket, &Set);
        if (select(0, &Set, NULL, NULL, &Timeout) > 0)
        {
            Length = recv(Context->Socket, (PCHAR)RecvBuffer, sizeof(RecvBuffer), 0);
            if (Length <= 0)
            {
                Context->Result = 2;
                break;
            }
            Received += Length;
        }
        else if (Sent >= Context->Total)
        {
            Context->Result = 3;
            break;
        }
    }
    InterlockedExchange(&Context->Done, 1);
    return 0;
}

static
VOID
TestEchoExchange(
    _In_ INT ReceiveBuffer,
    _In_ ULONG LagMs,
    _In_ ULONG Lead,
    _In_ ULONGLONG MaxUnreadBound)
{
    SOCKET Client, Server;
    ECHO_CONTEXT Echo;
    EXCHANGE_CONTEXT Exchange;
    HANDLE Threads[2];
    ULONG Start, Elapsed;

    if (!MakePair(&Client, &Server, ReceiveBuffer))
        return;
    if (ReceiveBuffer != 0)
    {
        /* What the buffers of the two connected sockets may hold: for each direction the receive buffer of the
         * reader (the staging area of the socket and the receive window it gives the transport: twice the
         * SO_RCVBUF) and the send buffer of the writer, and the chunk the echo thread holds and the one in hand.
         * The two counters are read a chunk apart in each direction: a blocking send of a chunk is counted as sent
         * once it is accepted whole, and a chunk is counted as received only after the recv that took it returned,
         * so a thread that is off the CPU between the two leaves a chunk uncounted. Measured on a ReactOS guest
         * with 1, 2 and 4 CPUs, idle and with every host core busy: 392 to 568 KB for the 512 KB the buffers
         * add up to, in steps of a chunk. What the bound has to tell apart is a window that grows without
         * limit (3 to 9 MB), so it allows these two chunks and not more */
        INT Receive = 0, Send = 0, Size = sizeof(INT);

        getsockopt(Client, SOL_SOCKET, SO_RCVBUF, (PCHAR)&Receive, &Size);
        getsockopt(Client, SOL_SOCKET, SO_SNDBUF, (PCHAR)&Send, &Size);
        MaxUnreadBound = 2 * (2ULL * Receive + Send) + 4 * CHUNK;
    }
    ZeroMemory(&Echo, sizeof(Echo));
    Echo.Socket = Server;
    Echo.LagMs = LagMs;
    ZeroMemory(&Exchange, sizeof(Exchange));
    Exchange.Socket = Client;
    Exchange.Echo = &Echo;
    Exchange.Lead = Lead;
    Exchange.Total = (ULONGLONG)EXCHANGE_MB << 20;

    Start = GetTickCount();
    Threads[0] = CreateThread(NULL, 0, EchoThread, &Echo, 0, NULL);
    Threads[1] = CreateThread(NULL, 0, ExchangeThread, &Exchange, 0, NULL);
    ok(Threads[0] && Threads[1], "CreateThread failed\n");
    if (Threads[0] && Threads[1])
        WaitForSingleObject(Threads[1], 30000);
    Elapsed = GetTickCount() - Start;

    ok(Exchange.Done, "the %d MB echo exchange did not finish in %lu ms (unread %I64u KB)\n",
       EXCHANGE_MB, Elapsed, Exchange.MaxUnread >> 10);
    if (Exchange.Done)
    {
        ok(Exchange.Result == 0, "exchange result %d\n", Exchange.Result);
        ok(Elapsed < 10000, "the %d MB echo exchange took %lu ms\n", EXCHANGE_MB, Elapsed);
        /* Windows: at most 256 KB unread. A few MB would be a recv that returns less than it was asked for */
        ok(Exchange.MaxUnread <= MaxUnreadBound,
           "receive buffer %d, echo lag %lu ms, lead %lu: unread data grew to %I64u KB (more than %I64u KB)\n",
           ReceiveBuffer, LagMs, Lead, Exchange.MaxUnread >> 10, MaxUnreadBound >> 10);
    }

    /* Unblocks whatever is left of the two threads */
    closesocket(Client);
    closesocket(Server);
    if (Threads[0])
    {
        WaitForSingleObject(Threads[0], 5000);
        CloseHandle(Threads[0]);
    }
    if (Threads[1])
    {
        WaitForSingleObject(Threads[1], 5000);
        CloseHandle(Threads[1]);
    }
}

START_TEST(loopbackecho)
{
    WSADATA wsaData;
    INT Result;

    Result = WSAStartup(MAKEWORD(2, 2), &wsaData);
    ok(Result == 0, "WSAStartup failed, error %d\n", Result);
    if (Result != 0)
        return;

    TestRecvTakesWhatIsQueued();
    /* Default sockets, the sender held 256 KB ahead of the echo thread */
    TestEchoExchange(0, 0, EXCHANGE_LEAD, 2 * 1024 * 1024);
    /* A receive buffer asked for: a sender that does not wait is held back by the buffers however slowly the
     * reader runs, so what is unread is bounded by them (here the reader sleeps 20 ms after every 16 chunks) */
    TestEchoExchange(CHUNK, 20, 0, 0);

    WSACleanup();
}
