/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls whose reply comes in parts, stops in the middle or is for another call
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "client.h"

enum REPLY { Whole, TwoHalves, CutMark, TwoFragments, HalfThenClose, HalfThenSilence, OtherXid };

static SOCKET Listener;
static enum REPLY Kind;
static HANDLE Finished;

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

/* Takes one connection and answers each call on it with the reply of this case */
static DWORD WINAPI Server(LPVOID Parameter)
{
    SOCKET Socket = accept(Listener, NULL, NULL);
    ULONG Mark, Call[250], Reply[9];
    BOOL On = TRUE;

    setsockopt(Socket, IPPROTO_TCP, TCP_NODELAY, (char *)&On, sizeof(On));
    while (ReceiveAll(Socket, &Mark, sizeof(Mark)))
    {
        Mark = ntohl(Mark) & 0x7fffffff;
        if (Mark > sizeof(Call) || !ReceiveAll(Socket, Call, Mark))
            break;

        /* accepted, no verifier, success, one number */
        memset(Reply, 0, sizeof(Reply));
        Reply[0] = htonl(0x80000000 | 28);
        Reply[1] = Call[0];
        Reply[2] = htonl(1);
        Reply[7] = htonl(4711);
        switch (Kind)
        {
        case Whole:
            send(Socket, (char *)Reply, 32, 0);
            break;
        case TwoHalves:
            send(Socket, (char *)Reply, 14, 0);
            Sleep(1500);
            send(Socket, (char *)Reply + 14, 18, 0);
            break;
        case CutMark:
            send(Socket, (char *)Reply, 2, 0);
            Sleep(1500);
            send(Socket, (char *)Reply + 2, 30, 0);
            break;
        case TwoFragments:
            Reply[0] = htonl(12);
            send(Socket, (char *)Reply, 16, 0);
            Sleep(500);
            Reply[3] = htonl(0x80000000 | 16);
            send(Socket, (char *)&Reply[3], 20, 0);
            break;
        case HalfThenClose:
            send(Socket, (char *)Reply, 14, 0);
            closesocket(Socket);
            return 0;
        case HalfThenSilence:
            send(Socket, (char *)Reply, 14, 0);
            WaitForSingleObject(Finished, INFINITE);
            closesocket(Socket);
            return 0;
        case OtherXid:
            Reply[1] ^= 0x01010101;
            send(Socket, (char *)Reply, 32, 0);
            WaitForSingleObject(Finished, INFINITE);
            closesocket(Socket);
            return 0;
        }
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

static DWORD WINAPI Call(LPVOID Parameter)
{
    static struct timeval Limit = { 45, 100 };
    u_int32_t Number = 0;
    enum clnt_stat Status;

    Status = clnt_call((CLIENT *)Parameter, 1, (xdrproc_t)xdr_void, NULL, (xdrproc_t)xdr_u_int32_t, &Number, Limit);
    return Status == RPC_SUCCESS && Number != 4711 ? 1000 : Status;
}

/* One case: what each of the calls gives, and in what time (ms) */
static BOOL Case(enum REPLY Which, const char *Name, BOOL WithCallback, ULONG Calls,
                 enum clnt_stat Expected, DWORD AtLeast, DWORD AtMost)
{
    struct sockaddr_in Address;
    HANDLE Thread, Threads[2];
    DWORD Start, Time, Result, i;
    CLIENT *Client;

    Kind = Which;
    ResetEvent(Finished);
    Listener = Listen(&Address);
    if (Listener == INVALID_SOCKET)
        return FALSE;
    Thread = CreateThread(NULL, 0, Server, NULL, 0, NULL);
    Client = Connect(&Address, WithCallback ? CallbackXdr : NULL, WithCallback ? Callback : NULL);
    if (!Client)
        return FALSE;

    Start = GetTickCount();
    for (i = 0; i < Calls; i++)
        Threads[i] = CreateThread(NULL, 0, Call, Client, 0, NULL);
    if (WaitForMultipleObjects(Calls, Threads, TRUE, 40000) == WAIT_TIMEOUT)
    {
        ok(0, "%s: a call does not end\n", Name);
        /* the client is still in use: nothing more to test */
        return FALSE;
    }
    Time = GetTickCount() - Start;
    for (i = 0; i < Calls; i++)
    {
        GetExitCodeThread(Threads[i], &Result);
        ok(Result == Expected, "%s: call %lu gives %lu, expected %d\n", Name, i, Result, Expected);
        CloseHandle(Threads[i]);
    }
    ok(Time >= AtLeast && Time <= AtMost, "%s: %lu ms\n", Name, Time);
    trace("%s%s: %lu ms\n", Name, WithCallback ? ", with callbacks" : "", Time);

    clnt_destroy(Client);
    SetEvent(Finished);
    ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "%s: the server does not end\n", Name);
    CloseHandle(Thread);
    closesocket(Listener);
    return TRUE;
}

static void Start(void)
{
    WSADATA Data;

    ok(!WSAStartup(MAKEWORD(2, 2), &Data), "WSAStartup failed\n");
    Finished = CreateEventW(NULL, TRUE, FALSE, NULL);
}

static void End(void)
{
    CloseHandle(Finished);
    WSACleanup();
}

START_TEST(CutReply)
{
    Start();
    if (Case(Whole, "whole", FALSE, 1, RPC_SUCCESS, 0, 2000) &&
        Case(Whole, "whole", TRUE, 2, RPC_SUCCESS, 0, 2000) &&
        Case(TwoHalves, "two halves", FALSE, 1, RPC_SUCCESS, 1000, 4000) &&
        Case(TwoHalves, "two halves", TRUE, 2, RPC_SUCCESS, 2000, 7000) &&
        Case(CutMark, "cut in the record mark", TRUE, 1, RPC_SUCCESS, 1000, 4000) &&
        Case(TwoFragments, "two fragments", TRUE, 1, RPC_SUCCESS, 300, 3000) &&
        Case(HalfThenClose, "half, then closed", FALSE, 1, RPC_CANTRECV, 0, 3000) &&
        Case(HalfThenClose, "half, then closed", TRUE, 1, RPC_CANTRECV, 0, 3000))
    {
        End();
    }
}

/* The next two wait for a limit of 20 s each, so each is a test of its own */
START_TEST(SilentReply)
{
    Start();
    if (Case(HalfThenSilence, "half, then nothing", TRUE, 2, RPC_CANTRECV, 19000, 30000))
        End();
}

START_TEST(UnclaimedReply)
{
    Start();
    if (Case(OtherXid, "for no call", TRUE, 1, RPC_CANTRECV, 19000, 30000))
        End();
}
