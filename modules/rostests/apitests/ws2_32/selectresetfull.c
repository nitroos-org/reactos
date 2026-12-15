/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     A stream socket whose send buffer is full is writable when the peer has reset or closed the connection:
 *              select(write), WSAEventSelect(FD_WRITE) and WSAPoll(POLLWRNORM) report it at once, and the send fails
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values are what Windows 10 22H2 does (measured over 127.0.0.1, 64-bit and 32-bit programs, 3 runs each):
 * the sender is non-blocking and sends until a send of one byte fails with WSAEWOULDBLOCK twice, 300 ms apart (a full
 * send buffer is not writable: select waits out its time-out). Then the peer, which never read, ends the connection
 * (closesocket with SO_LINGER 0, or a plain closesocket of a socket with unread data: both reset it). The sender is
 * reported
 * - by select: writable, at once (also when the select was already waiting and the peer ends the connection 200 ms later);
 * - by WSAEventSelect: FD_WRITE and FD_CLOSE together;
 * - by WSAPoll: POLLWRNORM | POLLHUP | POLLERR;
 * and a send then fails with WSAECONNRESET.
 */

#include "ws2_32.h"

#ifndef POLLWRNORM
#define POLLWRNORM  0x0010
#define POLLERR     0x0001
#define POLLHUP     0x0002
typedef struct pollfd
{
    SOCKET fd;
    SHORT events;
    SHORT revents;
} WSAPOLLFD, *PWSAPOLLFD, *LPWSAPOLLFD;
#endif

static int (WINAPI *pWSAPoll)(WSAPOLLFD *, ULONG, INT);

enum { METHOD_SELECT, METHOD_EVENT, METHOD_POLL, METHOD_COUNT };
static const char *const MethodNames[METHOD_COUNT] = { "select", "WSAEventSelect", "WSAPoll" };

#define WAIT_MS       3000
#define LATE_END_MS   200
#define FILL_MS       100   /* between the two sends that show that the buffer stays full */
#define SETTLE_MS     200   /* after the peer closed, before the wait starts */

typedef struct _WAITER
{
    SOCKET Socket;
    WSAEVENT Event;
    int Method;
    int Result;          /* select/WSAPoll result, or 1 when the event was signalled */
    LONG Events;         /* FD_xxx mask of the event, or the WSAPoll revents */
    int CloseError;
    DWORD Elapsed;
    DWORD Finished;      /* GetTickCount() when the wait returned */
} WAITER;

static BOOL MakePair(SOCKET *Sender, SOCKET *Peer)
{
    struct sockaddr_in Address;
    int Length = sizeof(Address);
    SOCKET Listener;
    int BufferSize = 4096;

    *Sender = *Peer = INVALID_SOCKET;
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener == INVALID_SOCKET)
        return FALSE;
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    /* Small buffers on both ends (the listener's one is the peer's): filling the send buffer takes a few KB, not a
     * stack that keeps growing the window */
    setsockopt(Listener, SOL_SOCKET, SO_RCVBUF, (char *)&BufferSize, sizeof(BufferSize));
    if (bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) ||
        listen(Listener, 2) ||
        getsockname(Listener, (struct sockaddr *)&Address, &Length))
    {
        closesocket(Listener);
        return FALSE;
    }
    *Sender = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (*Sender != INVALID_SOCKET)
        setsockopt(*Sender, SOL_SOCKET, SO_SNDBUF, (char *)&BufferSize, sizeof(BufferSize));
    if (*Sender != INVALID_SOCKET && connect(*Sender, (struct sockaddr *)&Address, sizeof(Address)) == 0)
        *Peer = accept(Listener, NULL, NULL);
    closesocket(Listener);
    if (*Peer == INVALID_SOCKET)
    {
        if (*Sender != INVALID_SOCKET)
            closesocket(*Sender);
        *Sender = INVALID_SOCKET;
        return FALSE;
    }
    return TRUE;
}

/* Sends until the send buffer stays full: a send of one byte fails with WSAEWOULDBLOCK twice, FILL_MS apart */
static BOOL FillSender(SOCKET Sender)
{
    static char Buffer[65536];
    static const int Steps[] = { 65536, 4096, 1024, 64, 1 };
    ULONG Stable = 0, Rounds = 0, i;

    while (Stable < 2 && Rounds++ < 20)
    {
        for (i = 0; i < RTL_NUMBER_OF(Steps); i++)
        {
            while (send(Sender, Buffer, Steps[i], 0) > 0)
                ;
        }
        Sleep(FILL_MS);
        if (send(Sender, Buffer, 1, 0) > 0)
            Stable = 0;
        else
            Stable++;
    }
    return Stable >= 2;
}

static DWORD WINAPI WaitThread(LPVOID Context)
{
    WAITER *Waiter = Context;
    DWORD Start = GetTickCount();

    switch (Waiter->Method)
    {
        case METHOD_SELECT:
        {
            fd_set Write;
            struct timeval Timeout = { WAIT_MS / 1000, 0 };

            FD_ZERO(&Write);
            FD_SET(Waiter->Socket, &Write);
            Waiter->Result = select(0, NULL, &Write, NULL, &Timeout);
            Waiter->Events = FD_ISSET(Waiter->Socket, &Write) ? 1 : 0;
            break;
        }
        case METHOD_EVENT:
        {
            WSANETWORKEVENTS Network;

            Waiter->Result = WaitForSingleObject(Waiter->Event, WAIT_MS) == WAIT_OBJECT_0;
            if (Waiter->Result && WSAEnumNetworkEvents(Waiter->Socket, Waiter->Event, &Network) == 0)
            {
                Waiter->Events = Network.lNetworkEvents;
                Waiter->CloseError = Network.iErrorCode[FD_CLOSE_BIT];
            }
            break;
        }
        default:
        {
            WSAPOLLFD Poll;

            Poll.fd = Waiter->Socket;
            Poll.events = POLLWRNORM;
            Poll.revents = 0;
            Waiter->Result = pWSAPoll(&Poll, 1, WAIT_MS);
            Waiter->Events = Poll.revents;
            break;
        }
    }
    Waiter->Finished = GetTickCount();
    Waiter->Elapsed = Waiter->Finished - Start;
    return 0;
}

/* Abortive: the peer closes with SO_LINGER 0. Orderly: the peer closes with data it never read (and no linger option) */
static BOOL TryCell(const char *Row, int Method, BOOL Abortive, BOOL During)
{
    SOCKET Sender, Peer;
    WAITER Waiter;
    HANDLE Thread;
    DWORD EndTick = 0;
    u_long On = 1;
    int Result, Error;
    char Byte = 'x';

    if (Method == METHOD_POLL && !pWSAPoll)
    {
        skip("%s: no WSAPoll\n", Row);
        return TRUE;
    }
    if (!MakePair(&Sender, &Peer))
    {
        skip("%s: no connection pair\n", Row);
        return TRUE;
    }
    ZeroMemory(&Waiter, sizeof(Waiter));
    Waiter.Socket = Sender;
    Waiter.Method = Method;
    ioctlsocket(Sender, FIONBIO, &On);
    if (Method == METHOD_EVENT)
    {
        WSANETWORKEVENTS Network;

        Waiter.Event = WSACreateEvent();
        WSAEventSelect(Sender, Waiter.Event, FD_WRITE | FD_CLOSE | FD_READ);
        Sleep(50);
        WSAEnumNetworkEvents(Sender, Waiter.Event, &Network);
    }
    if (!FillSender(Sender))
    {
        skip("%s: the send buffer did not stay full\n", Row);
        goto Done;
    }
    if (Method == METHOD_EVENT)
    {
        WSANETWORKEVENTS Network;

        WSAEnumNetworkEvents(Sender, Waiter.Event, &Network);   /* what the fill left over is not the question */
        WSAResetEvent(Waiter.Event);
    }

    if (!During)
    {
        if (Abortive)
        {
            struct linger Linger = { 1, 0 };
            setsockopt(Peer, SOL_SOCKET, SO_LINGER, (char *)&Linger, sizeof(Linger));
        }
        closesocket(Peer);
        Peer = INVALID_SOCKET;
        Sleep(SETTLE_MS);
    }
    Thread = CreateThread(NULL, 0, WaitThread, &Waiter, 0, NULL);
    if (During)
    {
        Sleep(LATE_END_MS);
        if (Abortive)
        {
            struct linger Linger = { 1, 0 };
            setsockopt(Peer, SOL_SOCKET, SO_LINGER, (char *)&Linger, sizeof(Linger));
        }
        closesocket(Peer);
        EndTick = GetTickCount();
        Peer = INVALID_SOCKET;
    }
    WaitForSingleObject(Thread, WAIT_MS + 10000);
    CloseHandle(Thread);
    if (During && Waiter.Finished + 15 < EndTick)
    {
        /* The wait ended before the peer did anything: the stack made room in the send buffer meanwhile (the window
         * of the peer grew). That is not what this cell is about: start again with a new connection */
        closesocket(Sender);
        if (Waiter.Event)
            WSACloseEvent(Waiter.Event);
        return FALSE;
    }

    switch (Method)
    {
        case METHOD_SELECT:
            ok(Waiter.Result == 1 && Waiter.Events == 1, "%s: select(write) returned %d, writable %ld, after %lu ms\n",
               Row, Waiter.Result, Waiter.Events, Waiter.Elapsed);
            break;
        case METHOD_EVENT:
            ok(Waiter.Result == 1 && (Waiter.Events & (FD_WRITE | FD_CLOSE)) == (FD_WRITE | FD_CLOSE),
               "%s: the event was %s, network events 0x%lx (FD_WRITE|FD_CLOSE expected), after %lu ms\n",
               Row, Waiter.Result ? "signalled" : "not signalled", Waiter.Events, Waiter.Elapsed);
            trace("%s: FD_CLOSE error %d\n", Row, Waiter.CloseError);
            break;
        default:
            ok(Waiter.Result == 1 && (Waiter.Events & (POLLWRNORM | POLLHUP | POLLERR)) == (POLLWRNORM | POLLHUP | POLLERR),
               "%s: WSAPoll returned %d, revents 0x%lx (POLLWRNORM|POLLHUP|POLLERR expected), after %lu ms\n",
               Row, Waiter.Result, Waiter.Events, Waiter.Elapsed);
            break;
    }
    ok(Waiter.Elapsed < 1000 + (During ? LATE_END_MS : 0) + 500, "%s: the wait took %lu ms\n", Row, Waiter.Elapsed);

    Result = send(Sender, &Byte, 1, 0);
    Error = Result < 0 ? WSAGetLastError() : 0;
    ok(Result == SOCKET_ERROR && Error == WSAECONNRESET, "%s: send returned %d, error %d\n", Row, Result, Error);

Done:
    if (Peer != INVALID_SOCKET)
        closesocket(Peer);
    closesocket(Sender);
    if (Waiter.Event)
        WSACloseEvent(Waiter.Event);
    return TRUE;
}

static void RunCell(const char *Row, int Method, BOOL Abortive, BOOL During)
{
    ULONG Try;

    for (Try = 0; Try < 4; Try++)
    {
        if (TryCell(Row, Method, Abortive, During))
            return;
    }
    skip("%s: the send buffer kept making room\n", Row);
}

START_TEST(selectresetfull)
{
    WSADATA WsaData;
    int Method;
    char Row[96];

    ok(WSAStartup(MAKEWORD(2, 2), &WsaData) == 0, "WSAStartup failed\n");
    pWSAPoll = (void *)GetProcAddress(GetModuleHandleW(L"ws2_32.dll"), "WSAPoll");
    for (Method = 0; Method < METHOD_COUNT; Method++)
    {
        sprintf(Row, "%s, peer abortive close", MethodNames[Method]);
        RunCell(Row, Method, TRUE, FALSE);
        sprintf(Row, "%s, peer close with unread data", MethodNames[Method]);
        RunCell(Row, Method, FALSE, FALSE);
        sprintf(Row, "%s, already waiting when the peer resets", MethodNames[Method]);
        RunCell(Row, Method, TRUE, TRUE);
    }
    WSACleanup();
}
