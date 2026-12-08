/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test of several threads that accept on one listening socket
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "ws2_32.h"

#define THREADS 8
#define ROUNDS  20

typedef struct
{
    SOCKET Listener;
    SOCKET Accepted;
    int Error;
    BYTE Tag;
} ACCEPTOR;

static DWORD WINAPI
AcceptThread(LPVOID Context)
{
    ACCEPTOR *Acceptor = Context;

    Acceptor->Accepted = accept(Acceptor->Listener, NULL, NULL);
    if (Acceptor->Accepted == INVALID_SOCKET)
        Acceptor->Error = WSAGetLastError();
    else if (recv(Acceptor->Accepted, (char *)&Acceptor->Tag, 1, 0) != 1)
        Acceptor->Error = WSAGetLastError() ? WSAGetLastError() : -1;
    return 0;
}

static void
TestRound(int Round)
{
    struct sockaddr_in Addr = { AF_INET };
    SOCKET Listener, Client[THREADS];
    ACCEPTOR Acceptor[THREADS];
    HANDLE Thread[THREADS];
    BOOL Seen[THREADS] = { FALSE };
    int Length = sizeof(Addr), i, Failed = 0, Duplicate = 0;

    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener == INVALID_SOCKET ||
        bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) != 0 ||
        getsockname(Listener, (struct sockaddr *)&Addr, &Length) != 0 ||
        listen(Listener, THREADS) != 0)
    {
        skip("Cannot set up the listener: %d\n", WSAGetLastError());
        return;
    }

    /* Every thread waits in accept() before the first client connects (the first round),
     * or the clients connect first and the threads find the connections queued */
    for (i = 0; i < THREADS; i++)
    {
        Acceptor[i].Listener = Listener;
        Acceptor[i].Accepted = INVALID_SOCKET;
        Acceptor[i].Error = 0;
        Acceptor[i].Tag = 0xFF;
        Client[i] = INVALID_SOCKET;
    }
    if (Round % 2 == 0)
    {
        for (i = 0; i < THREADS; i++)
            Thread[i] = CreateThread(NULL, 0, AcceptThread, &Acceptor[i], 0, NULL);
        Sleep(50);
    }

    for (i = 0; i < THREADS; i++)
    {
        BYTE Id = (BYTE)i;

        Client[i] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        ok(connect(Client[i], (struct sockaddr *)&Addr, sizeof(Addr)) == 0,
           "Round %d: connect %d failed: %d\n", Round, i, WSAGetLastError());
        ok(send(Client[i], (char *)&Id, 1, 0) == 1, "Round %d: send %d failed\n", Round, i);
    }

    if (Round % 2 != 0)
    {
        Sleep(50);
        for (i = 0; i < THREADS; i++)
            Thread[i] = CreateThread(NULL, 0, AcceptThread, &Acceptor[i], 0, NULL);
    }

    for (i = 0; i < THREADS; i++)
    {
        if (WaitForSingleObject(Thread[i], 20000) != WAIT_OBJECT_0)
        {
            ok(0, "Round %d: thread %d did not finish\n", Round, i);
            /* Its accept() stays blocked or the peer is gone: closing the listener ends it */
            closesocket(Listener);
            Listener = INVALID_SOCKET;
            WaitForSingleObject(Thread[i], 5000);
        }
        CloseHandle(Thread[i]);
    }

    for (i = 0; i < THREADS; i++)
    {
        if (Acceptor[i].Error != 0 || Acceptor[i].Accepted == INVALID_SOCKET)
            Failed++;
        else if (Acceptor[i].Tag >= THREADS || Seen[Acceptor[i].Tag])
            Duplicate++;
        else
            Seen[Acceptor[i].Tag] = TRUE;
    }
    ok(Failed == 0, "Round %d: %d of %d accepts failed (first error %d)\n", Round, Failed, THREADS,
       Failed ? Acceptor[0].Error : 0);
    ok(Duplicate == 0, "Round %d: %d accepts returned the same connection twice\n", Round, Duplicate);

    for (i = 0; i < THREADS; i++)
    {
        if (Acceptor[i].Accepted != INVALID_SOCKET)
            closesocket(Acceptor[i].Accepted);
        closesocket(Client[i]);
    }
    if (Listener != INVALID_SOCKET)
        closesocket(Listener);
}

typedef struct
{
    SOCKET Listener;
    SOCKET Accepted;
    int Error;
    DWORD Ms;
} NB_ACCEPTOR;

static DWORD WINAPI
NonBlockingAcceptThread(LPVOID Context)
{
    NB_ACCEPTOR *Acceptor = Context;
    DWORD Start = GetTickCount();

    Acceptor->Accepted = accept(Acceptor->Listener, NULL, NULL);
    Acceptor->Error = Acceptor->Accepted == INVALID_SOCKET ? WSAGetLastError() : 0;
    Acceptor->Ms = GetTickCount() - Start;
    return 0;
}

/* A non-blocking listener, more threads than connections: each accept returns a socket or WSAEWOULDBLOCK, at once. Every
 * queued connection is accepted by one thread (a thread that lost the one it saw looks again, it does not wait) */
static void
TestNonBlocking(int Round)
{
    enum { CONNECTIONS = 3 };
    struct sockaddr_in Addr = { AF_INET };
    SOCKET Listener, Client[CONNECTIONS];
    NB_ACCEPTOR Acceptor[THREADS];
    HANDLE Thread[THREADS];
    u_long NonBlocking = 1;
    int Length = sizeof(Addr), i, Accepted = 0, WouldBlock = 0, Other = 0;
    DWORD Slowest = 0;

    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener == INVALID_SOCKET ||
        bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) != 0 ||
        getsockname(Listener, (struct sockaddr *)&Addr, &Length) != 0 ||
        listen(Listener, THREADS) != 0 ||
        ioctlsocket(Listener, FIONBIO, &NonBlocking) != 0)
    {
        skip("Cannot set up the listener: %d\n", WSAGetLastError());
        return;
    }

    for (i = 0; i < CONNECTIONS; i++)
    {
        Client[i] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        ok(connect(Client[i], (struct sockaddr *)&Addr, sizeof(Addr)) == 0,
           "Round %d: connect %d failed: %d\n", Round, i, WSAGetLastError());
    }
    Sleep(50);

    for (i = 0; i < THREADS; i++)
    {
        Acceptor[i].Listener = Listener;
        Acceptor[i].Accepted = INVALID_SOCKET;
        Acceptor[i].Error = -1;
        Acceptor[i].Ms = 0;
        Thread[i] = CreateThread(NULL, 0, NonBlockingAcceptThread, &Acceptor[i], 0, NULL);
    }

    for (i = 0; i < THREADS; i++)
    {
        if (WaitForSingleObject(Thread[i], 10000) != WAIT_OBJECT_0)
        {
            ok(0, "Round %d: non-blocking accept %d did not return\n", Round, i);
            /* Closing the listener ends a wait that is stuck */
            closesocket(Listener);
            Listener = INVALID_SOCKET;
            WaitForSingleObject(Thread[i], 5000);
        }
        CloseHandle(Thread[i]);
    }

    for (i = 0; i < THREADS; i++)
    {
        if (Acceptor[i].Accepted != INVALID_SOCKET)
            Accepted++;
        else if (Acceptor[i].Error == WSAEWOULDBLOCK)
            WouldBlock++;
        else
            Other++;
        if (Acceptor[i].Ms > Slowest)
            Slowest = Acceptor[i].Ms;
    }
    ok(Other == 0, "Round %d: %d non-blocking accepts failed with another error (first %d)\n", Round, Other,
       Acceptor[0].Error);
    ok(Accepted == CONNECTIONS, "Round %d: %d connections accepted of %d\n", Round, Accepted, CONNECTIONS);
    ok(WouldBlock == THREADS - CONNECTIONS, "Round %d: %d accepts returned WSAEWOULDBLOCK, expected %d\n", Round,
       WouldBlock, THREADS - CONNECTIONS);
    ok(Slowest < 2000, "Round %d: a non-blocking accept took %lu ms\n", Round, Slowest);

    for (i = 0; i < THREADS; i++)
        if (Acceptor[i].Accepted != INVALID_SOCKET)
            closesocket(Acceptor[i].Accepted);
    for (i = 0; i < CONNECTIONS; i++)
        closesocket(Client[i]);
    if (Listener != INVALID_SOCKET)
        closesocket(Listener);
}

static int g_ConditionCalls;

static int CALLBACK
DeferFirstCondition(LPWSABUF CallerId, LPWSABUF CallerData, LPQOS Qos, LPQOS GroupQos, LPWSABUF CalleeId,
                    LPWSABUF CalleeData, GROUP *Group, DWORD_PTR Context)
{
    return g_ConditionCalls++ == 0 ? CF_DEFER : CF_ACCEPT;
}

/* A connection that WSAAccept deferred stays queued: with two connections queued, one deferral and two more
 * accepts, both connections are accepted, none is lost */
static void
TestDeferNotLost(void)
{
    struct sockaddr_in Addr = { AF_INET };
    SOCKET Listener, Client[2], Accepted[2] = { INVALID_SOCKET, INVALID_SOCKET };
    int Length = sizeof(Addr), i, Error;
    BYTE Tag[2] = { 0xFF, 0xFF };

    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener == INVALID_SOCKET ||
        bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) != 0 ||
        getsockname(Listener, (struct sockaddr *)&Addr, &Length) != 0 ||
        listen(Listener, 4) != 0)
    {
        skip("Cannot set up the listener: %d\n", WSAGetLastError());
        return;
    }
    for (i = 0; i < 2; i++)
    {
        BYTE Id = (BYTE)i;

        Client[i] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        ok(connect(Client[i], (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "connect %d failed\n", i);
        ok(send(Client[i], (char *)&Id, 1, 0) == 1, "send %d failed\n", i);
    }
    Sleep(50);

    g_ConditionCalls = 0;
    SetLastError(0);
    Accepted[0] = WSAAccept(Listener, NULL, NULL, DeferFirstCondition, 0);
    Error = WSAGetLastError();
    ok(Accepted[0] == INVALID_SOCKET && Error == WSATRY_AGAIN, "deferred WSAAccept returned %Iu, error %d\n",
       (SIZE_T)Accepted[0], Error);
    for (i = 0; i < 2; i++)
    {
        Accepted[i] = WSAAccept(Listener, NULL, NULL, DeferFirstCondition, 0);
        ok(Accepted[i] != INVALID_SOCKET, "accept %d after the deferral failed: %d\n", i, WSAGetLastError());
        if (Accepted[i] != INVALID_SOCKET)
            ok(recv(Accepted[i], (char *)&Tag[i], 1, 0) == 1, "recv %d failed\n", i);
    }
    ok(Tag[0] < 2 && Tag[1] < 2 && Tag[0] != Tag[1], "the two accepted connections are %u and %u\n", Tag[0], Tag[1]);

    for (i = 0; i < 2; i++)
    {
        if (Accepted[i] != INVALID_SOCKET)
            closesocket(Accepted[i]);
        closesocket(Client[i]);
    }
    closesocket(Listener);
}

typedef struct
{
    SOCKET Listener;
    HANDLE Deferred; /* set when the deferring thread has its answer */
    HANDLE Release;  /* the deferring thread lives until this is set */
    int Error;
    SOCKET Result;
} DEFER_THREAD;

static DWORD WINAPI
DeferThread(LPVOID Context)
{
    DEFER_THREAD *Defer = Context;

    g_ConditionCalls = 0;
    Defer->Result = WSAAccept(Defer->Listener, NULL, NULL, DeferFirstCondition, 0);
    Defer->Error = WSAGetLastError();
    SetEvent(Defer->Deferred);
    WaitForSingleObject(Defer->Release, 20000);
    return 0;
}

/* A thread that defers the only queued connection and stays alive does not keep it from another thread: that
 * thread's accept returns the connection while the first thread still lives */
static void
TestDeferGivenToAnotherThread(void)
{
    struct sockaddr_in Addr = { AF_INET };
    SOCKET Listener, Client;
    DEFER_THREAD Defer;
    ACCEPTOR Acceptor;
    HANDLE Thread[2];
    int Length = sizeof(Addr);
    BYTE Id = 7;

    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener == INVALID_SOCKET ||
        bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) != 0 ||
        getsockname(Listener, (struct sockaddr *)&Addr, &Length) != 0 ||
        listen(Listener, 4) != 0)
    {
        skip("Cannot set up the listener: %d\n", WSAGetLastError());
        return;
    }
    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(connect(Client, (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "connect failed\n");
    ok(send(Client, (char *)&Id, 1, 0) == 1, "send failed\n");
    Sleep(50);

    Defer.Listener = Listener;
    Defer.Deferred = CreateEventW(NULL, TRUE, FALSE, NULL);
    Defer.Release = CreateEventW(NULL, TRUE, FALSE, NULL);
    Defer.Error = 0;
    Defer.Result = 0;
    Thread[0] = CreateThread(NULL, 0, DeferThread, &Defer, 0, NULL);
    ok(WaitForSingleObject(Defer.Deferred, 10000) == WAIT_OBJECT_0, "the deferring thread did not answer\n");
    ok(Defer.Result == INVALID_SOCKET && Defer.Error == WSATRY_AGAIN, "deferred WSAAccept returned %Iu, error %d\n",
       (SIZE_T)Defer.Result, Defer.Error);

    Acceptor.Listener = Listener;
    Acceptor.Accepted = INVALID_SOCKET;
    Acceptor.Error = 0;
    Acceptor.Tag = 0xFF;
    Thread[1] = CreateThread(NULL, 0, AcceptThread, &Acceptor, 0, NULL);
    if (WaitForSingleObject(Thread[1], 10000) != WAIT_OBJECT_0)
    {
        ok(0, "the accept of another thread did not get the deferred connection\n");
        closesocket(Listener);
        Listener = INVALID_SOCKET;
        WaitForSingleObject(Thread[1], 5000);
    }
    else
    {
        ok(Acceptor.Accepted != INVALID_SOCKET && Acceptor.Error == 0 && Acceptor.Tag == 7,
           "the other thread got socket %Iu, error %d, tag %u\n", (SIZE_T)Acceptor.Accepted, Acceptor.Error,
           Acceptor.Tag);
    }

    SetEvent(Defer.Release);
    WaitForSingleObject(Thread[0], 5000);
    CloseHandle(Thread[0]);
    CloseHandle(Thread[1]);
    CloseHandle(Defer.Deferred);
    CloseHandle(Defer.Release);
    if (Acceptor.Accepted != INVALID_SOCKET)
        closesocket(Acceptor.Accepted);
    closesocket(Client);
    if (Listener != INVALID_SOCKET)
        closesocket(Listener);
}

static LONG g_OnceCalls;

static int CALLBACK
SlowCountingCondition(LPWSABUF CallerId, LPWSABUF CallerData, LPQOS Qos, LPQOS GroupQos, LPWSABUF CalleeId,
                      LPWSABUF CalleeData, GROUP *Group, DWORD_PTR Context)
{
    InterlockedIncrement(&g_OnceCalls);
    /* Long enough that threads that start now are offered connections while this call runs */
    Sleep(150);
    return CF_ACCEPT;
}

static DWORD WINAPI
ConditionAcceptThread(LPVOID Context)
{
    ACCEPTOR *Acceptor = Context;

    Acceptor->Accepted = WSAAccept(Acceptor->Listener, NULL, NULL, SlowCountingCondition, 0);
    if (Acceptor->Accepted == INVALID_SOCKET)
        Acceptor->Error = WSAGetLastError();
    else if (recv(Acceptor->Accepted, (char *)&Acceptor->Tag, 1, 0) != 1)
        Acceptor->Error = WSAGetLastError() ? WSAGetLastError() : -1;
    return 0;
}

/* The condition function runs once for each connection (Windows: exactly once), also when more threads accept than
 * connections are queued: two connections are queued, four threads accept with a slow condition function, and two more
 * connections come while it runs. Every connection is accepted once and the function ran four times */
static void
TestConditionOncePerConnection(int Round)
{
    enum { COUNT = 4 };
    struct sockaddr_in Addr = { AF_INET };
    SOCKET Listener, Client[COUNT];
    ACCEPTOR Acceptor[COUNT];
    HANDLE Thread[COUNT];
    BOOL Seen[COUNT] = { FALSE };
    int Length = sizeof(Addr), i, Failed = 0, Duplicate = 0;

    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener == INVALID_SOCKET ||
        bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) != 0 ||
        getsockname(Listener, (struct sockaddr *)&Addr, &Length) != 0 ||
        listen(Listener, COUNT) != 0)
    {
        skip("Cannot set up the listener: %d\n", WSAGetLastError());
        return;
    }

    g_OnceCalls = 0;
    for (i = 0; i < COUNT; i++)
    {
        BYTE Id = (BYTE)i;

        Client[i] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (i == 2)
        {
            int t;

            /* The first two connections are queued: start the threads, then let the other two come */
            Sleep(50);
            for (t = 0; t < COUNT; t++)
            {
                Acceptor[t].Listener = Listener;
                Acceptor[t].Accepted = INVALID_SOCKET;
                Acceptor[t].Error = 0;
                Acceptor[t].Tag = 0xFF;
                Thread[t] = CreateThread(NULL, 0, ConditionAcceptThread, &Acceptor[t], 0, NULL);
            }
            Sleep(50);
        }
        ok(connect(Client[i], (struct sockaddr *)&Addr, sizeof(Addr)) == 0,
           "Round %d: connect %d failed: %d\n", Round, i, WSAGetLastError());
        ok(send(Client[i], (char *)&Id, 1, 0) == 1, "Round %d: send %d failed\n", Round, i);
    }

    for (i = 0; i < COUNT; i++)
    {
        if (WaitForSingleObject(Thread[i], 20000) != WAIT_OBJECT_0)
        {
            ok(0, "Round %d: thread %d did not finish\n", Round, i);
            closesocket(Listener);
            Listener = INVALID_SOCKET;
            WaitForSingleObject(Thread[i], 5000);
        }
        CloseHandle(Thread[i]);
    }

    for (i = 0; i < COUNT; i++)
    {
        if (Acceptor[i].Error != 0 || Acceptor[i].Accepted == INVALID_SOCKET)
            Failed++;
        else if (Acceptor[i].Tag >= COUNT || Seen[Acceptor[i].Tag])
            Duplicate++;
        else
            Seen[Acceptor[i].Tag] = TRUE;
    }
    ok(Failed == 0, "Round %d: %d of %d accepts failed (first error %d)\n", Round, Failed, COUNT,
       Failed ? Acceptor[0].Error : 0);
    ok(Duplicate == 0, "Round %d: %d accepts returned the same connection twice\n", Round, Duplicate);
    ok(g_OnceCalls == COUNT, "Round %d: the condition function ran %ld times for %d connections\n", Round,
       g_OnceCalls, COUNT);

    for (i = 0; i < COUNT; i++)
    {
        if (Acceptor[i].Accepted != INVALID_SOCKET)
            closesocket(Acceptor[i].Accepted);
        closesocket(Client[i]);
    }
    if (Listener != INVALID_SOCKET)
        closesocket(Listener);
}

static LONG g_RejectCalls;

static int CALLBACK
RejectFirstCondition(LPWSABUF CallerId, LPWSABUF CallerData, LPQOS Qos, LPQOS GroupQos, LPWSABUF CalleeId,
                     LPWSABUF CalleeData, GROUP *Group, DWORD_PTR Context)
{
    return InterlockedIncrement(&g_RejectCalls) == 1 ? CF_REJECT : CF_ACCEPT;
}

/* A connection that the condition function refuses is removed and reset: the condition function runs once for it,
 * the peer sees the reset, and the next accept is shown the next connection */
static void
TestRejectedConnection(void)
{
    struct sockaddr_in Addr = { AF_INET };
    SOCKET Listener, Client[2], Accepted, Second;
    int Length = sizeof(Addr), i, Error, Count;
    DWORD Timeout = 5000;
    BYTE Id, Tag = 0xFF;

    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener == INVALID_SOCKET ||
        bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) != 0 ||
        getsockname(Listener, (struct sockaddr *)&Addr, &Length) != 0 ||
        listen(Listener, 4) != 0)
    {
        skip("Cannot set up the listener: %d\n", WSAGetLastError());
        return;
    }
    for (i = 0; i < 2; i++)
    {
        Id = (BYTE)i;
        Client[i] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        setsockopt(Client[i], SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
        ok(connect(Client[i], (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "connect %d failed\n", i);
        ok(send(Client[i], (char *)&Id, 1, 0) == 1, "send %d failed\n", i);
    }
    Sleep(50);

    g_RejectCalls = 0;
    SetLastError(0);
    Accepted = WSAAccept(Listener, NULL, NULL, RejectFirstCondition, 0);
    Error = WSAGetLastError();
    ok(Accepted == INVALID_SOCKET && Error == WSAECONNREFUSED, "refused WSAAccept returned %Iu, error %d\n",
       (SIZE_T)Accepted, Error);

    /* The peer of the refused connection sees a reset */
    Count = recv(Client[0], (char *)&Tag, 1, 0);
    Error = WSAGetLastError();
    ok(Count == SOCKET_ERROR && Error == WSAECONNRESET, "recv of the refused connection returned %d, error %d\n", Count,
       Error);

    /* The next accept is shown the other connection, not the refused one again */
    Second = WSAAccept(Listener, NULL, NULL, RejectFirstCondition, 0);
    ok(Second != INVALID_SOCKET, "accept after the refusal failed: %d\n", WSAGetLastError());
    if (Second != INVALID_SOCKET)
    {
        setsockopt(Second, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
        Tag = 0xFF;
        ok(recv(Second, (char *)&Tag, 1, 0) == 1, "recv on the accepted connection failed: %d\n", WSAGetLastError());
        ok(Tag == 1, "the accepted connection is %u, expected 1\n", Tag);
        closesocket(Second);
    }
    ok(g_RejectCalls == 2, "the condition function ran %ld times for 2 connections\n", g_RejectCalls);

    for (i = 0; i < 2; i++)
        closesocket(Client[i]);
    closesocket(Listener);
}

START_TEST(acceptthreads)
{
    WSADATA WsaData;
    int Round;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }

    for (Round = 0; Round < ROUNDS; Round++)
    {
        TestRound(Round);
        TestNonBlocking(Round);
    }
    TestDeferNotLost();
    TestDeferGivenToAnotherThread();
    TestRejectedConnection();
    for (Round = 0; Round < 3; Round++)
        TestConditionOncePerConnection(Round);

    WSACleanup();
}
