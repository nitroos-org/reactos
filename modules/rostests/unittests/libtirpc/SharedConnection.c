/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls of several threads on one connection
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "client.h"

#define CALLERS     4
#define CALLS       8
#define SLOW        1000000
#define SLOW_TIME   3000

static SOCKET Listener;
static CLIENT *Client;

typedef struct
{
    ULONG First;
    ULONG Count;
    ULONG Failures;
    enum clnt_stat Status;
    ULONG Number;
    DWORD Time;
} CALLER;

static BOOL ReceiveAll(SOCKET Socket, void *Buffer, int Length)
{
    char *Data = Buffer;
    int Got;

    while (Length > 0)
    {
        Got = recv(Socket, Data, Length, 0);
        if (Got <= 0)
            return FALSE;
        Data += Got;
        Length -= Got;
    }
    return TRUE;
}

/* Accepted, no verifier, success, the number of the call plus one; in two parts */
static void Answer(SOCKET Socket, ULONG Xid, ULONG Number)
{
    ULONG Reply[8] = { htonl(0x80000000 | 28), Xid, htonl(1), 0, 0, 0, 0, htonl(Number + 1) };

    send(Socket, (char *)Reply, 14, 0);
    Sleep(5);
    send(Socket, (char *)Reply + 14, sizeof(Reply) - 14, 0);
}

/* Answers each call after 150 ms, the slow one after SLOW_TIME when the others are through */
static DWORD WINAPI Server(LPVOID Parameter)
{
    SOCKET Socket = accept(Listener, NULL, NULL);
    ULONG Mark, Call[250], Number, SlowXid = 0;
    struct timeval Poll;
    DWORD SlowSince = 0;
    BOOL On = TRUE, Slow = FALSE;
    fd_set Set;
    int Ready;

    setsockopt(Socket, IPPROTO_TCP, TCP_NODELAY, (char *)&On, sizeof(On));
    for (;;)
    {
        FD_ZERO(&Set);
        FD_SET(Socket, &Set);
        Poll.tv_sec = 0;
        Poll.tv_usec = 50000;
        Ready = select(0, &Set, NULL, NULL, &Poll);
        if (Ready == SOCKET_ERROR)
            break;
        if (Slow && GetTickCount() - SlowSince >= SLOW_TIME)
        {
            Answer(Socket, SlowXid, SLOW);
            Slow = FALSE;
        }
        if (Ready == 0)
            continue;

        if (!ReceiveAll(Socket, &Mark, sizeof(Mark)))
            break;
        Mark = ntohl(Mark) & 0x7fffffff;
        if (Mark < 11 * sizeof(ULONG) || Mark > sizeof(Call) || !ReceiveAll(Socket, Call, Mark))
            break;

        /* The number follows the header with its two empty credentials */
        Number = ntohl(Call[10]);
        if (Number == SLOW)
        {
            Slow = TRUE;
            SlowXid = Call[0];
            SlowSince = GetTickCount();
            continue;
        }
        Sleep(150);
        Answer(Socket, Call[0], Number);
    }
    closesocket(Socket);
    return 0;
}

static int CallbackXdr(void *Stream, void *Data)
{
    return TRUE;
}

static int Callback(void *Argument, void *Request, void **Result)
{
    return 1;
}

static DWORD WINAPI Caller(LPVOID Parameter)
{
    static struct timeval Limit = { 30, 100 };
    CALLER *Context = Parameter;
    u_int32_t Number, Result;
    enum clnt_stat Status;
    DWORD Start = GetTickCount();
    ULONG i;

    for (i = 0; i < Context->Count; i++)
    {
        Number = Context->First + i;
        Result = 0;
        Status = clnt_call(Client, 1, (xdrproc_t)xdr_u_int32_t, &Number, (xdrproc_t)xdr_u_int32_t, &Result, Limit);
        if (Status != RPC_SUCCESS || Result != Number + 1)
        {
            if (Context->Failures++ == 0)
            {
                Context->Status = Status;
                Context->Number = Result;
            }
        }
    }
    Context->Time = GetTickCount() - Start;
    return 0;
}

static BOOL Run(CALLER *Callers, ULONG Count, const char *Name)
{
    HANDLE Threads[CALLERS];
    DWORD Start = GetTickCount();
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        Threads[i] = CreateThread(NULL, 0, Caller, &Callers[i], 0, NULL);
        if (Callers[i].First == SLOW)
            Sleep(300);
    }
    if (WaitForMultipleObjects(Count, Threads, TRUE, 25000) == WAIT_TIMEOUT)
    {
        ok(0, "%s: a call does not end\n", Name);
        return FALSE;
    }
    for (i = 0; i < Count; i++)
    {
        CloseHandle(Threads[i]);
        ok(Callers[i].Failures == 0, "%s: caller %lu: %lu of %lu calls failed, the first gives %d and the number %lu\n",
           Name, i, Callers[i].Failures, Callers[i].Count, Callers[i].Status, Callers[i].Number);
    }
    trace("%s: %lu ms\n", Name, GetTickCount() - Start);
    return TRUE;
}

START_TEST(SharedConnection)
{
    CALLER Together[CALLERS] = { { 0 } };
    CALLER Behind[2] = { { SLOW, 1 }, { 100, 5 } };
    struct sockaddr_in Address;
    WSADATA Data;
    HANDLE Thread;
    ULONG i;

    ok(!WSAStartup(MAKEWORD(2, 2), &Data), "WSAStartup failed\n");
    Listener = Listen(&Address);
    if (Listener == INVALID_SOCKET)
        return;
    Thread = CreateThread(NULL, 0, Server, NULL, 0, NULL);
    Client = Connect(&Address, CallbackXdr, Callback);
    if (!Client)
        return;

    for (i = 0; i < CALLERS; i++)
    {
        Together[i].First = 1000 * (i + 1);
        Together[i].Count = CALLS;
    }

    /* On a failure the client is still in use: nothing more to test */
    if (!Run(Together, CALLERS, "together"))
        return;
    if (!Run(Behind, 2, "behind a slow call"))
        return;
    ok(Behind[0].Time >= SLOW_TIME - 100, "The slow call took %lu ms\n", Behind[0].Time);
    ok(Behind[1].Time < SLOW_TIME - 400, "The calls behind it took %lu ms\n", Behind[1].Time);

    clnt_destroy(Client);
    ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "The server does not end\n");
    CloseHandle(Thread);
    closesocket(Listener);
    WSACleanup();
}
