/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A client's first call to a local endpoint does not fail with RPC_S_SERVER_TOO_BUSY when another client
 *              connects to the endpoint at the same moment. After the first client connected the server has no free
 *              pipe instance for a moment, and a client that finds the endpoint busy waits for the next one.
 *              Two parts:
 *              - all instances of the pipe of an endpoint are taken and stay taken for a while: an ncalrpc call to
 *                the endpoint waits for the default time of the pipe before it gives up (it does not fail at once),
 *                and goes on when an instance is made in that time. The endpoint is written both ways: like a name
 *                (ncalrpc:[name]) and like a pipe name (ncalrpc:[\pipe\name], the form COM uses). An ncacn_np call
 *                waits longer than the default time of the pipe (about 40 s in all, not tested here) and goes on as
 *                soon as an instance is made, after three times the pipe's default wait; a server that reads its
 *                bind and closes the pipe without an answer gives RPC_S_SERVER_UNAVAILABLE,
 *              - two client processes make their first call to a new endpoint at the same moment, many times over,
 *                ncalrpc (both forms of the endpoint) and ncacn_np.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <rpc.h>

#include "primitive_handle_c.h"

RPC_IF_HANDLE prim_handle_server_ifspec(void);

/* The server of this process listens on one wait array per protocol sequence, and that has room for 63 endpoints:
 * a try needs one endpoint each, so the tries are limited to what fits (two forms of ncalrpc endpoints and the
 * warm-up one share an array). */
#define TRIES 24
#define BARRIER_WAIT_MS 20000
#define CLIENT_WAIT_MS 60000
#define PIPE_DEFAULT_WAIT_MS 600

/* ---- the pipe is busy for a while ---- */

static const char *g_BusyProtseq;
static char g_BusyEndpoint[96];

static DWORD
CallOnce(const char *Protseq, const char *Endpoint)
{
    RPC_CSTR String = NULL;
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_STATUS Status;
    DWORD Code = 0;
    int Result;

    Status = RpcStringBindingComposeA(NULL, (RPC_CSTR)Protseq, NULL, (RPC_CSTR)Endpoint, NULL, &String);
    if (Status != RPC_S_OK)
        return Status;
    Status = RpcBindingFromStringBindingA(String, &Binding);
    RpcStringFreeA(&String);
    if (Status != RPC_S_OK)
        return Status;
    RpcTryExcept
    {
        Result = prim_val(Binding, 1, 2);
        if (Result != 3)
            Code = 0xffff;
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Code = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&Binding);
    return Code;
}

/* Param: [0] the call's status, [1] the tick count before the thread was made, then the time the call took from it */
static DWORD WINAPI
BusyCallThread(PVOID Param)
{
    DWORD Code = CallOnce(g_BusyProtseq, g_BusyEndpoint);

    ((DWORD *)Param)[0] = Code;
    ((DWORD *)Param)[1] = GetTickCount() - ((DWORD *)Param)[1];
    return 0;
}

static HANDLE
MakeRawPipe(const char *PipeName)
{
    return CreateNamedPipeA(PipeName, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
                            4096, 4096, PIPE_DEFAULT_WAIT_MS, NULL);
}

/* The pipe of an endpoint as the runtime names it: the one instance there is, taken by a client (raw pipe handles) */
static void
BusyEndpointCase(const char *Protseq, const char *Endpoint, const char *PipeName, DWORD InstanceLaterMs)
{
    BOOL MakeInstanceLater = InstanceLaterMs != 0, NamedPipe = !strcmp(Protseq, "ncacn_np");
    HANDLE Server, Client, Second, Thread;
    DWORD Out[2] = { 0xdead, 0 };
    char Name[160];

    sprintf(Name, "%s [%s]%s: ", Protseq, Endpoint, MakeInstanceLater ? " instance made later" : "");
    if (MakeInstanceLater)
        sprintf(Name + strlen(Name) - 2, " (%lu ms): ", InstanceLaterMs);

    Server = MakeRawPipe(PipeName);
    ok(Server != INVALID_HANDLE_VALUE, "%scannot make the pipe: %lu\n", Name, GetLastError());
    if (Server == INVALID_HANDLE_VALUE)
        return;
    Client = CreateFileA(PipeName, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(Client != INVALID_HANDLE_VALUE, "%scannot connect to the pipe: %lu\n", Name, GetLastError());
    if (Client == INVALID_HANDLE_VALUE)
    {
        CloseHandle(Server);
        return;
    }
    /* now every instance of the pipe is connected */
    SetLastError(0);
    Second = CreateFileA(PipeName, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(Second == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY, "%sthe pipe is not busy (%lu)\n", Name,
       GetLastError());
    if (Second != INVALID_HANDLE_VALUE)
        CloseHandle(Second);

    g_BusyProtseq = Protseq;
    strcpy(g_BusyEndpoint, Endpoint);
    Out[1] = GetTickCount();
    Thread = CreateThread(NULL, 0, BusyCallThread, Out, 0, NULL);
    ok(Thread != NULL, "%sthread\n", Name);
    if (Thread)
    {
        if (MakeInstanceLater)
        {
            HANDLE Next;

            Sleep(InstanceLaterMs);
            /* the next instance: a client that waited is let in (there is no RPC server on it, the pipe is closed
             * after the client connected to it) */
            Next = MakeRawPipe(PipeName);
            ok(Next != INVALID_HANDLE_VALUE, "%scannot make the next instance: %lu\n", Name, GetLastError());
            if (Next != INVALID_HANDLE_VALUE)
            {
                OVERLAPPED Ov = { 0 };
                DWORD Wait = WAIT_OBJECT_0;

                Ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
                if (!ConnectNamedPipe(Next, &Ov) && GetLastError() == ERROR_IO_PENDING)
                    Wait = WaitForSingleObject(Ov.hEvent, 5000);
                ok(Wait == WAIT_OBJECT_0, "%sthe client that waited did not connect to the next instance\n", Name);
                if (Wait == WAIT_OBJECT_0 && NamedPipe)
                {
                    /* ncacn_np: the bind of the client is read before the pipe is closed */
                    BYTE Packet[4096];
                    DWORD Got = 0;

                    ResetEvent(Ov.hEvent);
                    if (!ReadFile(Next, Packet, sizeof(Packet), NULL, &Ov) && GetLastError() == ERROR_IO_PENDING &&
                        WaitForSingleObject(Ov.hEvent, 5000) != WAIT_OBJECT_0)
                        CancelIo(Next);
                    if (!GetOverlappedResult(Next, &Ov, &Got, TRUE))
                        Got = 0;
                    ok(Got > 2 && Packet[2] == 11, "%sno bind read from the client (%lu bytes)\n", Name, Got);
                }
                CloseHandle(Next);
                CloseHandle(Ov.hEvent);
            }
        }
        ok(WaitForSingleObject(Thread, 20000) == WAIT_OBJECT_0, "%sthe call did not return\n", Name);
        CloseHandle(Thread);

        if (MakeInstanceLater)
        {
            ok(Out[0] != RPC_S_SERVER_TOO_BUSY, "%sthe call that waited for an instance failed with SERVER_TOO_BUSY\n", Name);
            /* ncacn_np: the server closed the pipe after it read the bind: the server is unavailable */
            if (NamedPipe)
                ok(Out[0] == RPC_S_SERVER_UNAVAILABLE, "%sthe call whose bind went unanswered returned %lu\n", Name,
                   Out[0]);
            /* less a tick of the clock */
            ok(Out[1] >= InstanceLaterMs - 20, "%sthe call returned after %lu ms, before the instance was made\n",
               Name, Out[1]);
        }
        else
        {
            /* nothing frees an instance: the call waits for the default time of the pipe, then it is told that the
             * server is too busy */
            ok(Out[0] == RPC_S_SERVER_TOO_BUSY, "%sthe call returned %lu\n", Name, Out[0]);
            ok(Out[1] >= PIPE_DEFAULT_WAIT_MS - 150, "%sthe call gave up after %lu ms, the pipe's default wait is %d ms\n",
               Name, Out[1], PIPE_DEFAULT_WAIT_MS);
        }
    }
    CloseHandle(Client);
    CloseHandle(Server);
}

static void
BusyEndpointWait(void)
{
    char Endpoint[96], Pipe[160];
    DWORD Pid = GetCurrentProcessId();
    int Round;

    for (Round = 0; Round < 2; Round++)
    {
        const char *Tag = Round ? "L" : "E";
        BOOL Later = Round == 1;

        /* ncalrpc:[name] and ncalrpc:[\pipe\name] are the pipes \\.\pipe\lrpc\name and \\.\pipe\lrpc\pipe\name */
        sprintf(Endpoint, "BusyEndpointWait%s_%lu", Tag, Pid);
        sprintf(Pipe, "\\\\.\\pipe\\lrpc\\BusyEndpointWait%s_%lu", Tag, Pid);
        BusyEndpointCase("ncalrpc", Endpoint, Pipe, Later ? PIPE_DEFAULT_WAIT_MS / 4 : 0);

        sprintf(Endpoint, "\\pipe\\BusyEndpointWaitLike%s_%lu", Tag, Pid);
        sprintf(Pipe, "\\\\.\\pipe\\lrpc\\pipe\\BusyEndpointWaitLike%s_%lu", Tag, Pid);
        BusyEndpointCase("ncalrpc", Endpoint, Pipe, Later ? PIPE_DEFAULT_WAIT_MS / 4 : 0);

        /* ncacn_np does not give up after the pipe's default wait: the instance comes after three times that */
        sprintf(Endpoint, "\\pipe\\BusyEndpointWaitNp%s_%lu", Tag, Pid);
        sprintf(Pipe, "\\\\.\\pipe\\BusyEndpointWaitNp%s_%lu", Tag, Pid);
        BusyEndpointCase("ncacn_np", Endpoint, Pipe, Later ? PIPE_DEFAULT_WAIT_MS / 4 : PIPE_DEFAULT_WAIT_MS * 3);
    }
}

/* ---- two clients, first call, same moment ---- */

static HANDLE
BarrierEvent(const char *Prefix, const char *Side, BOOL Manual)
{
    char Name[128];

    sprintf(Name, "Local\\%s_%s", Prefix, Side);
    return CreateEventA(NULL, Manual, FALSE, Name);
}

/* Both sides call this; it returns when the other side has called it too. The event of a side is set before the
 * wait on the other one's, and a side cannot set its event again before the other has taken it (the second barrier
 * of a try). */
static BOOL
Meet(HANDLE Mine, HANDLE Other)
{
    SetEvent(Mine);
    return WaitForSingleObject(Other, BARRIER_WAIT_MS) == WAIT_OBJECT_0;
}

/* a client process: exit code = the number of calls that failed (or 100 + n if the barrier broke) */
static int
RunClient(const char *Protseq, const char *Endpoint, const char *Prefix, const char *Side)
{
    HANDLE Mine, Other, MineEnd, OtherEnd;
    char OtherSide[2], SideEnd[16], OtherEndName[16];
    int Failures = 0, Try;

    sprintf(OtherSide, "%s", strcmp(Side, "a") ? "a" : "b");
    sprintf(SideEnd, "%s_end", Side);
    sprintf(OtherEndName, "%s_end", OtherSide);
    Mine = BarrierEvent(Prefix, Side, FALSE);
    Other = BarrierEvent(Prefix, OtherSide, FALSE);
    MineEnd = BarrierEvent(Prefix, SideEnd, FALSE);
    OtherEnd = BarrierEvent(Prefix, OtherEndName, FALSE);

    for (Try = 0; Try < TRIES; Try++)
    {
        char TryEndpoint[96], Name[32];
        HANDLE Event;
        DWORD Code;

        /* the server has made the endpoint of this try */
        sprintf(Name, "rdy_%d", Try);
        Event = BarrierEvent(Prefix, Name, TRUE);
        if (!Event || WaitForSingleObject(Event, BARRIER_WAIT_MS) != WAIT_OBJECT_0)
        {
            printf("FirstConnectBusy %s %s: try %d: no endpoint\n", Protseq, Side, Try);
            return 100 + Failures;
        }
        CloseHandle(Event);

        if (!Meet(Mine, Other))
        {
            printf("FirstConnectBusy %s %s: try %d: the other client did not come\n", Protseq, Side, Try);
            return 100 + Failures;
        }

        sprintf(TryEndpoint, "%s_%d", Endpoint, Try);
        Code = CallOnce(Protseq, TryEndpoint);
        if (Code != 0)
        {
            Failures++;
            printf("FirstConnectBusy %s %s: try %d: call status %lu (0x%lx)\n", Protseq, Side, Try, Code, Code);
        }

        sprintf(Name, "dn_%d_%s", Try, Side);
        Event = BarrierEvent(Prefix, Name, TRUE);
        if (Event)
        {
            SetEvent(Event);
            CloseHandle(Event);
        }

        if (!Meet(MineEnd, OtherEnd))
        {
            printf("FirstConnectBusy %s %s: try %d: the other client did not finish\n", Protseq, Side, Try);
            return 100 + Failures;
        }
    }
    return Failures;
}

static BOOL
StartClient(const char *Protseq, const char *Endpoint, const char *Prefix, const char *Side, HANDLE *Process)
{
    char Exe[MAX_PATH], Cmd[512];
    STARTUPINFOA Si;
    PROCESS_INFORMATION Pi;

    GetModuleFileNameA(NULL, Exe, ARRAYSIZE(Exe));
    sprintf(Cmd, "\"%s\" FirstConnectBusy client %s %s %s %s", Exe, Protseq, Endpoint, Prefix, Side);
    memset(&Si, 0, sizeof(Si));
    Si.cb = sizeof(Si);
    if (!CreateProcessA(NULL, Cmd, NULL, NULL, TRUE, 0, NULL, NULL, &Si, &Pi))
        return FALSE;
    CloseHandle(Pi.hThread);
    *Process = Pi.hProcess;
    return TRUE;
}

static void
RunProtseq(const char *Protseq, const char *Endpoint)
{
    char Prefix[64];
    HANDLE Process[2];
    DWORD Exit[2] = { 0xdead, 0xdead };
    DWORD Wait, Start = GetTickCount();
    int i;

    sprintf(Prefix, "fcb_%lu_%s_%lu", GetCurrentProcessId(), Protseq, Start);
    if (!StartClient(Protseq, Endpoint, Prefix, "a", &Process[0]) ||
        !StartClient(Protseq, Endpoint, Prefix, "b", &Process[1]))
    {
        skip("cannot start the client processes (%lu)\n", GetLastError());
        return;
    }

    for (i = 0; i < TRIES; i++)
    {
        char Name[160], Event[32];
        HANDLE Ready, Done[2];
        RPC_STATUS Status;
        int j;

        /* the endpoint of this try is made while the server is listening */
        sprintf(Name, "%s_%d", Endpoint, i);
        Status = RpcServerUseProtseqEpA((RPC_CSTR)Protseq, RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Name, NULL);
        if (Status != RPC_S_OK)
        {
            ok(0, "%s: endpoint %s: %ld\n", Protseq, Name, Status);
            break;
        }
        /* the events of the clients exist before the clients go on: a client closes its handle after it set the event,
         * and with the last handle the event is gone */
        for (j = 0; j < 2; j++)
        {
            sprintf(Event, "dn_%d_%c", i, 'a' + j);
            Done[j] = BarrierEvent(Prefix, Event, TRUE);
        }
        sprintf(Event, "rdy_%d", i);
        Ready = BarrierEvent(Prefix, Event, TRUE);
        SetEvent(Ready);
        Wait = WaitForMultipleObjects(2, Done, TRUE, BARRIER_WAIT_MS);
        CloseHandle(Done[0]);
        CloseHandle(Done[1]);
        CloseHandle(Ready);
        if (Wait != WAIT_OBJECT_0)
            break;
    }

    Wait = WaitForMultipleObjects(2, Process, TRUE, CLIENT_WAIT_MS);
    if (Wait != WAIT_OBJECT_0)
    {
        ok(0, "%s: the clients did not finish in time\n", Protseq);
        for (i = 0; i < 2; i++)
            TerminateProcess(Process[i], 1);
        WaitForMultipleObjects(2, Process, TRUE, 5000);
    }
    for (i = 0; i < 2; i++)
    {
        GetExitCodeProcess(Process[i], &Exit[i]);
        CloseHandle(Process[i]);
        ok(Exit[i] == 0, "%s [%s]: client %c: %lu of %d first calls failed (exit code %lu)\n",
           Protseq, Endpoint, 'a' + i, Exit[i], TRIES, Exit[i]);
    }
    trace("%s [%s]: %d tries took %lu ms\n", Protseq, Endpoint, TRIES, GetTickCount() - Start);
}

START_TEST(FirstConnectBusy)
{
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);
    char Endpoint[96];
    DWORD Pid = GetCurrentProcessId();
    RPC_IF_HANDLE IfSpec = prim_handle_server_ifspec();
    RPC_STATUS Status;

    if (Argc >= 7 && !strcmp(Argv[2], "client"))
    {
        ExitProcess(RunClient(Argv[3], Argv[4], Argv[5], Argv[6]));
        return;
    }

    BusyEndpointWait();

    /* the server is listening before the first endpoint of a try is made */
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)"FirstConnectBusyWarmup", NULL);
    ok(Status == RPC_S_OK, "warm-up endpoint: %ld\n", Status);
    Status = RpcServerRegisterIf2(IfSpec, NULL, NULL, RPC_IF_AUTOLISTEN, RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1, NULL);
    ok(Status == RPC_S_OK, "RpcServerRegisterIf2: %ld\n", Status);
    if (Status != RPC_S_OK)
        return;

    /* the endpoint of an ncalrpc server written like a pipe name, as COM does */
    sprintf(Endpoint, "\\pipe\\FirstConnectBusy_%lu", Pid);
    RunProtseq("ncalrpc", Endpoint);
    sprintf(Endpoint, "FirstConnectBusyPlain_%lu", Pid);
    RunProtseq("ncalrpc", Endpoint);
    sprintf(Endpoint, "\\pipe\\FirstConnectBusyNp_%lu", Pid);
    RunProtseq("ncacn_np", Endpoint);

    Status = RpcServerUnregisterIf(IfSpec, NULL, TRUE);
    ok(Status == RPC_S_OK, "RpcServerUnregisterIf: %ld\n", Status);
}
