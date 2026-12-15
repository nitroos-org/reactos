/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     A reset of a connection whose send buffer is full is reported when its receive buffer is full too
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A loopback connection A-B, both non-blocking: B sends A data that A never reads until A's receive buffer is full,
 * A sends until its send buffer is full, and B closes with a zero linger time (a reset). A has no receive outstanding,
 * so only its failed send tells it of the reset. Both ends have 4 KB buffers. Windows 10 22H2 (measured, x64 and x86,
 * with 4 KB and with default buffers): select
 * reports A writable and not in error, at once; WSAEventSelect gives FD_WRITE (no error) and FD_CLOSE with
 * WSAECONNABORTED; WSAPoll gives POLLWRNORM|POLLHUP|POLLERR (the unread data is gone: no POLLRDNORM); SO_ERROR is 0,
 * and the next send and recv fail with WSAECONNRESET. Also measured there: a MSG_PEEK recv fails with WSAECONNRESET,
 * FIONREAD reports 0, an urgent byte held inline (SO_OOBINLINE) is discarded with the rest, and a FIN that came
 * behind the unread data before the reset gives no event of its own.
 */

#include "ws2_32.h"

#ifndef POLLRDNORM
#define POLLRDNORM  0x0100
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

#define WAIT_MS     3000
#define FILL_MS     100     /* between the two sends that show that a buffer stays full */
#define BUFFER_SIZE 4096    /* SO_RCVBUF and SO_SNDBUF of both ends: the fills take a few KB */

static char Big[65536];
static int (WINAPI *pWSAPoll)(WSAPOLLFD *, ULONG, INT);

static BOOL Pair(SOCKET *A, SOCKET *B)
{
    SOCKET Listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in Address;
    int Length = sizeof(Address), Size = BUFFER_SIZE;
    u_long On = 1;

    *A = *B = INVALID_SOCKET;
    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    /* Small buffers on both ends (the accepted socket takes the listener's): a stack that keeps making room on more
     * than one processor would otherwise make the fills long */
    setsockopt(Listener, SOL_SOCKET, SO_RCVBUF, (char *)&Size, sizeof(Size));
    setsockopt(Listener, SOL_SOCKET, SO_SNDBUF, (char *)&Size, sizeof(Size));
    if (Listener == INVALID_SOCKET ||
        bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) != 0 ||
        listen(Listener, 1) != 0 ||
        getsockname(Listener, (struct sockaddr *)&Address, &Length) != 0)
    {
        closesocket(Listener);
        return FALSE;
    }
    *A = socket(AF_INET, SOCK_STREAM, 0);
    if (*A != INVALID_SOCKET)
    {
        setsockopt(*A, SOL_SOCKET, SO_RCVBUF, (char *)&Size, sizeof(Size));
        setsockopt(*A, SOL_SOCKET, SO_SNDBUF, (char *)&Size, sizeof(Size));
    }
    if (*A == INVALID_SOCKET || connect(*A, (struct sockaddr *)&Address, sizeof(Address)) != 0)
    {
        closesocket(Listener);
        return FALSE;
    }
    *B = accept(Listener, NULL, NULL);
    closesocket(Listener);
    if (*B == INVALID_SOCKET)
        return FALSE;
    ioctlsocket(*A, FIONBIO, &On);
    ioctlsocket(*B, FIONBIO, &On);
    return TRUE;
}

/* Sends until a 1-byte send fails twice, FILL_MS apart: the buffers on the way are full */
static BOOL Fill(SOCKET Socket)
{
    static const int Steps[] = { 65536, 4096, 1024, 64, 1 };
    int Stable = 0, Rounds = 0, i;

    while (Stable < 2 && Rounds++ < 20)
    {
        for (i = 0; i < 5; i++)
            while (send(Socket, Big, Steps[i], 0) > 0)
                ;
        Sleep(FILL_MS);
        if (send(Socket, Big, 1, 0) > 0)
            Stable = 0;
        else if (WSAGetLastError() == WSAEWOULDBLOCK)
            Stable++;
        else
            return FALSE;
    }
    return Stable >= 2;
}

typedef struct
{
    SOCKET A;
    int Result, Write, Except;
    DWORD Took;
} SELECT_WAIT;

static void SelectWait(SELECT_WAIT *Wait)
{
    fd_set WriteSet, ExceptSet;
    struct timeval Timeout = { WAIT_MS / 1000, 0 };
    DWORD Start = GetTickCount();

    FD_ZERO(&WriteSet);
    FD_ZERO(&ExceptSet);
    FD_SET(Wait->A, &WriteSet);
    FD_SET(Wait->A, &ExceptSet);
    Wait->Result = select(0, NULL, &WriteSet, &ExceptSet, &Timeout);
    Wait->Write = FD_ISSET(Wait->A, &WriteSet) ? 1 : 0;
    Wait->Except = FD_ISSET(Wait->A, &ExceptSet) ? 1 : 0;
    Wait->Took = GetTickCount() - Start;
}

static DWORD WINAPI SelectThread(LPVOID Parameter)
{
    SelectWait(Parameter);
    return 0;
}

static void Reset(SOCKET B)
{
    struct linger Linger = { 1, 0 };

    setsockopt(B, SOL_SOCKET, SO_LINGER, (char *)&Linger, sizeof(Linger));
    closesocket(B);
}

/* After the reset: no pending error, and the next send and recv fail with the reset (the unread data is gone) */
static void CheckFailed(SOCKET A, const char *Cell)
{
    char Buffer[64];
    int Error = -1, Length = sizeof(Error), Result;

    ok(getsockopt(A, SOL_SOCKET, SO_ERROR, (char *)&Error, &Length) == 0 && Error == 0,
       "%s: SO_ERROR is %d, expected 0\n", Cell, Error);
    Result = send(A, Big, 1, 0);
    ok(Result == SOCKET_ERROR && WSAGetLastError() == WSAECONNRESET,
       "%s: the next send returned %d error %d, expected WSAECONNRESET\n", Cell, Result,
       Result == SOCKET_ERROR ? WSAGetLastError() : 0);
    Result = recv(A, Buffer, sizeof(Buffer), 0);
    ok(Result == SOCKET_ERROR && WSAGetLastError() == WSAECONNRESET,
       "%s: recv returned %d error %d, expected WSAECONNRESET (the unread data is discarded)\n", Cell, Result,
       Result == SOCKET_ERROR ? WSAGetLastError() : 0);
}

static BOOL Setup(SOCKET *A, SOCKET *B, const char *Cell)
{
    if (!Pair(A, B))
    {
        skip("%s: no loopback connection (%d)\n", Cell, WSAGetLastError());
        closesocket(*A);
        closesocket(*B);
        return FALSE;
    }
    ok(Fill(*B), "%s: the receive buffer of A did not fill\n", Cell);
    ok(Fill(*A), "%s: the send buffer of A did not fill\n", Cell);
    return TRUE;
}

/* select waits on A when the reset comes */
static void SelectDuring(void)
{
    static const char Cell[] = "select during the reset";
    SOCKET A, B;
    SELECT_WAIT Wait;
    HANDLE Thread;

    if (!Setup(&A, &B, Cell))
        return;
    memset(&Wait, 0, sizeof(Wait));
    Wait.A = A;
    Thread = CreateThread(NULL, 0, SelectThread, &Wait, 0, NULL);
    ok(Thread != NULL, "CreateThread failed %lu\n", GetLastError());
    Sleep(200);
    Reset(B);
    if (Thread)
    {
        ok(WaitForSingleObject(Thread, WAIT_MS + 5000) == WAIT_OBJECT_0, "%s: select did not return\n", Cell);
        CloseHandle(Thread);
    }
    ok(Wait.Result == 1 && Wait.Write == 1 && Wait.Except == 0,
       "%s: select returned %d, write %d, except %d after %lu ms; expected writable only\n", Cell, Wait.Result,
       Wait.Write, Wait.Except, Wait.Took);
    CheckFailed(A, Cell);
    closesocket(A);
}

/* select asks after the reset */
static void SelectAfter(void)
{
    static const char Cell[] = "select after the reset";
    SOCKET A, B;
    SELECT_WAIT Wait;

    if (!Setup(&A, &B, Cell))
        return;
    Reset(B);
    Sleep(500);
    memset(&Wait, 0, sizeof(Wait));
    Wait.A = A;
    SelectWait(&Wait);
    ok(Wait.Result == 1 && Wait.Write == 1 && Wait.Except == 0,
       "%s: select returned %d, write %d, except %d after %lu ms; expected writable only\n", Cell, Wait.Result,
       Wait.Write, Wait.Except, Wait.Took);
    CheckFailed(A, Cell);
    closesocket(A);
}

static void EventAfter(void)
{
    static const char Cell[] = "WSAEventSelect after the reset";
    SOCKET A, B;
    WSAEVENT Event;
    WSANETWORKEVENTS Events;
    DWORD Wait;

    if (!Setup(&A, &B, Cell))
        return;
    Event = WSACreateEvent();
    ok(WSAEventSelect(A, Event, FD_READ | FD_WRITE | FD_CLOSE) == 0, "WSAEventSelect failed %d\n", WSAGetLastError());
    memset(&Events, 0, sizeof(Events));
    WSAEnumNetworkEvents(A, Event, &Events);
    ok(Events.lNetworkEvents == FD_READ, "%s: before the reset the events are 0x%lx, expected FD_READ\n", Cell,
       Events.lNetworkEvents);
    Reset(B);
    Sleep(500);
    Wait = WaitForSingleObject(Event, WAIT_MS);
    memset(&Events, 0, sizeof(Events));
    WSAEnumNetworkEvents(A, Event, &Events);
    ok(Wait == WAIT_OBJECT_0 && Events.lNetworkEvents == (FD_WRITE | FD_CLOSE),
       "%s: wait %lu, events 0x%lx, expected FD_WRITE|FD_CLOSE\n", Cell, Wait, Events.lNetworkEvents);
    ok(Events.iErrorCode[FD_WRITE_BIT] == 0, "%s: FD_WRITE error %d, expected 0\n", Cell,
       Events.iErrorCode[FD_WRITE_BIT]);
    ok(Events.iErrorCode[FD_CLOSE_BIT] == WSAECONNABORTED, "%s: FD_CLOSE error %d, expected WSAECONNABORTED\n", Cell,
       Events.iErrorCode[FD_CLOSE_BIT]);
    WSAEventSelect(A, NULL, 0);
    WSACloseEvent(Event);
    CheckFailed(A, Cell);
    closesocket(A);
}

static void PollAfter(void)
{
    static const char Cell[] = "WSAPoll after the reset";
    SOCKET A, B;
    WSAPOLLFD Poll;
    int Result;

    if (!pWSAPoll)
    {
        skip("%s: no WSAPoll\n", Cell);
        return;
    }
    if (!Setup(&A, &B, Cell))
        return;
    Reset(B);
    Sleep(500);
    Poll.fd = A;
    Poll.events = POLLRDNORM | POLLWRNORM;
    Poll.revents = 0;
    Result = pWSAPoll(&Poll, 1, WAIT_MS);
    ok(Result == 1 && Poll.revents == (POLLWRNORM | POLLHUP | POLLERR),
       "%s: WSAPoll returned %d, revents 0x%x, expected POLLWRNORM|POLLHUP|POLLERR\n", Cell, Result, Poll.revents);
    CheckFailed(A, Cell);
    closesocket(A);
}

/* The next send and recv fail with the reset */
static void CheckSendRecv(SOCKET A, const char *Cell)
{
    char Buffer[64];
    int Result;

    Result = send(A, Big, 1, 0);
    ok(Result == SOCKET_ERROR && WSAGetLastError() == WSAECONNRESET,
       "%s: the next send returned %d error %d, expected WSAECONNRESET\n", Cell, Result,
       Result == SOCKET_ERROR ? WSAGetLastError() : 0);
    Result = recv(A, Buffer, sizeof(Buffer), 0);
    ok(Result == SOCKET_ERROR && WSAGetLastError() == WSAECONNRESET,
       "%s: recv returned %d error %d, expected WSAECONNRESET\n", Cell, Result,
       Result == SOCKET_ERROR ? WSAGetLastError() : 0);
}

/* Windows 10 22H2 (measured, x64 and x86): a MSG_PEEK recv after the reset fails with WSAECONNRESET too */
static void PeekAfter(void)
{
    static const char Cell[] = "MSG_PEEK after the reset";
    SOCKET A, B;
    char Buffer[64];
    int Result;

    if (!Setup(&A, &B, Cell))
        return;
    Result = recv(A, Buffer, 4, MSG_PEEK);
    ok(Result == 4, "%s: before the reset MSG_PEEK returned %d error %d, expected 4\n", Cell, Result,
       Result == SOCKET_ERROR ? WSAGetLastError() : 0);
    Reset(B);
    Sleep(500);
    Result = recv(A, Buffer, sizeof(Buffer), MSG_PEEK);
    ok(Result == SOCKET_ERROR && WSAGetLastError() == WSAECONNRESET,
       "%s: MSG_PEEK returned %d error %d, expected WSAECONNRESET\n", Cell, Result,
       Result == SOCKET_ERROR ? WSAGetLastError() : 0);
    CheckSendRecv(A, Cell);
    closesocket(A);
}

/* Windows 10 22H2 (measured): FIONREAD succeeds and reports 0 after the reset */
static void FionreadAfter(void)
{
    static const char Cell[] = "FIONREAD after the reset";
    SOCKET A, B;
    u_long Count = 0;
    int Result;

    if (!Setup(&A, &B, Cell))
        return;
    Result = ioctlsocket(A, FIONREAD, &Count);
    ok(Result == 0 && Count > 0, "%s: before the reset FIONREAD returned %d, %lu bytes\n", Cell, Result, Count);
    Reset(B);
    Sleep(500);
    Count = 0xdead;
    Result = ioctlsocket(A, FIONREAD, &Count);
    ok(Result == 0 && Count == 0, "%s: FIONREAD returned %d error %d, %lu bytes, expected 0 bytes\n", Cell, Result,
       Result ? WSAGetLastError() : 0, Count);
    CheckSendRecv(A, Cell);
    closesocket(A);
}

/* Windows 10 22H2 (measured): with SO_OOBINLINE and an urgent byte sent before the fill, the reset gives FD_WRITE and
 * FD_CLOSE (WSAECONNABORTED), select reports A readable and not in exception, and SIOCATMARK still succeeds with 1 */
static void OobInlineAfter(void)
{
    static const char Cell[] = "SO_OOBINLINE with an urgent byte";
    SOCKET A, B;
    BOOL On = TRUE;
    u_long Mark;
    WSAEVENT Event;
    WSANETWORKEVENTS Events;
    fd_set ReadSet, ExceptSet;
    struct timeval Timeout = { 1, 0 };
    int Result;

    if (!Pair(&A, &B))
    {
        skip("%s: no loopback connection (%d)\n", Cell, WSAGetLastError());
        closesocket(A);
        closesocket(B);
        return;
    }
    setsockopt(A, SOL_SOCKET, SO_OOBINLINE, (char *)&On, sizeof(On));
    ok(send(B, "U", 1, MSG_OOB) == 1, "%s: the urgent send failed %d\n", Cell, WSAGetLastError());
    ok(Fill(B), "%s: the receive buffer of A did not fill\n", Cell);
    ok(Fill(A), "%s: the send buffer of A did not fill\n", Cell);
    Event = WSACreateEvent();
    WSAEventSelect(A, Event, FD_READ | FD_WRITE | FD_OOB | FD_CLOSE);
    memset(&Events, 0, sizeof(Events));
    WSAEnumNetworkEvents(A, Event, &Events);
    Reset(B);
    Sleep(500);
    memset(&Events, 0, sizeof(Events));
    WSAEnumNetworkEvents(A, Event, &Events);
    ok(Events.lNetworkEvents == (FD_WRITE | FD_CLOSE), "%s: events 0x%lx, expected FD_WRITE|FD_CLOSE\n", Cell,
       Events.lNetworkEvents);
    ok(Events.iErrorCode[FD_CLOSE_BIT] == WSAECONNABORTED, "%s: FD_CLOSE error %d, expected WSAECONNABORTED\n", Cell,
       Events.iErrorCode[FD_CLOSE_BIT]);
    WSAEventSelect(A, NULL, 0);
    WSACloseEvent(Event);
    FD_ZERO(&ReadSet);
    FD_ZERO(&ExceptSet);
    FD_SET(A, &ReadSet);
    FD_SET(A, &ExceptSet);
    Result = select(0, &ReadSet, NULL, &ExceptSet, &Timeout);
    ok(Result == 1 && FD_ISSET(A, &ReadSet) && !FD_ISSET(A, &ExceptSet),
       "%s: select returned %d, read %d, except %d; expected readable only\n", Cell, Result,
       FD_ISSET(A, &ReadSet) ? 1 : 0, FD_ISSET(A, &ExceptSet) ? 1 : 0);
    Mark = 0xdead;
    Result = ioctlsocket(A, SIOCATMARK, &Mark);
    ok(Result == 0 && Mark == 1, "%s: SIOCATMARK returned %d error %d, mark %lu, expected 1\n", Cell, Result,
       Result ? WSAGetLastError() : 0, Mark);
    CheckSendRecv(A, Cell);
    closesocket(A);
}

/* Windows 10 22H2 (measured): a FIN behind the unread data gives no event; the reset after it is reported as above */
static void FinThenReset(void)
{
    static const char Cell[] = "FIN then reset";
    SOCKET A, B;
    WSAEVENT Event;
    WSANETWORKEVENTS Events;
    SELECT_WAIT Wait;
    WSAPOLLFD Poll;
    int Result;

    if (!Setup(&A, &B, Cell))
        return;
    Event = WSACreateEvent();
    WSAEventSelect(A, Event, FD_READ | FD_WRITE | FD_CLOSE);
    memset(&Events, 0, sizeof(Events));
    WSAEnumNetworkEvents(A, Event, &Events);
    ok(shutdown(B, SD_SEND) == 0, "%s: shutdown failed %d\n", Cell, WSAGetLastError());
    Sleep(300);
    memset(&Events, 0, sizeof(Events));
    WSAEnumNetworkEvents(A, Event, &Events);
    ok(Events.lNetworkEvents == 0, "%s: after the FIN the events are 0x%lx, expected none\n", Cell,
       Events.lNetworkEvents);
    Reset(B);
    Sleep(500);
    memset(&Events, 0, sizeof(Events));
    WSAEnumNetworkEvents(A, Event, &Events);
    ok(Events.lNetworkEvents == (FD_WRITE | FD_CLOSE), "%s: events 0x%lx, expected FD_WRITE|FD_CLOSE\n", Cell,
       Events.lNetworkEvents);
    ok(Events.iErrorCode[FD_WRITE_BIT] == 0, "%s: FD_WRITE error %d, expected 0\n", Cell,
       Events.iErrorCode[FD_WRITE_BIT]);
    ok(Events.iErrorCode[FD_CLOSE_BIT] == WSAECONNABORTED, "%s: FD_CLOSE error %d, expected WSAECONNABORTED\n", Cell,
       Events.iErrorCode[FD_CLOSE_BIT]);
    WSAEventSelect(A, NULL, 0);
    WSACloseEvent(Event);
    memset(&Wait, 0, sizeof(Wait));
    Wait.A = A;
    SelectWait(&Wait);
    ok(Wait.Result == 1 && Wait.Write == 1 && Wait.Except == 0,
       "%s: select returned %d, write %d, except %d; expected writable only\n", Cell, Wait.Result, Wait.Write,
       Wait.Except);
    if (pWSAPoll)
    {
        Poll.fd = A;
        Poll.events = POLLRDNORM | POLLWRNORM;
        Poll.revents = 0;
        Result = pWSAPoll(&Poll, 1, WAIT_MS);
        ok(Result == 1 && Poll.revents == (POLLWRNORM | POLLHUP | POLLERR),
           "%s: WSAPoll returned %d, revents 0x%x, expected POLLWRNORM|POLLHUP|POLLERR\n", Cell, Result, Poll.revents);
    }
    CheckSendRecv(A, Cell);
    closesocket(A);
}

START_TEST(failedwindowsend)
{
    WSADATA Data;

    if (WSAStartup(MAKEWORD(2, 2), &Data) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }
    pWSAPoll = (void *)GetProcAddress(GetModuleHandleA("ws2_32.dll"), "WSAPoll");
    SelectDuring();
    SelectAfter();
    EventAfter();
    PollAfter();
    PeekAfter();
    FionreadAfter();
    OobInlineAfter();
    FinThenReset();
    WSACleanup();
}
