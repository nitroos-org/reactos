/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     SO_UPDATE_CONNECT_CONTEXT right after a successful overlapped ConnectEx
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ws2_32.h"
#include <mswsock.h>
#include <iphlpapi.h>

#ifndef SO_UPDATE_CONNECT_CONTEXT
#define SO_UPDATE_CONNECT_CONTEXT 0x7010
#endif

typedef enum { ByEvent, ByOverlappedResult, ByCompletionPort, ByPortThread } CX_MODE;

static LPFN_CONNECTEX pConnectEx;

/* The first IPv4 address of the machine that is not loopback or link-local; 0 when there is none */
static
ULONG
OwnAddress(void)
{
    IP_ADAPTER_INFO *Info, *Adapter;
    IP_ADDR_STRING *Ip;
    ULONG Size = 0, Found = 0, Candidate;

    if (GetAdaptersInfo(NULL, &Size) != ERROR_BUFFER_OVERFLOW)
        return 0;
    Info = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Info)
        return 0;
    if (GetAdaptersInfo(Info, &Size) == ERROR_SUCCESS)
    {
        for (Adapter = Info; Adapter && !Found; Adapter = Adapter->Next)
        {
            for (Ip = &Adapter->IpAddressList; Ip && !Found; Ip = Ip->Next)
            {
                Candidate = inet_addr(Ip->IpAddress.String);
                if (Candidate && Candidate != INADDR_NONE && (ntohl(Candidate) >> 24) != 127 &&
                    (ntohl(Candidate) >> 16) != 0xA9FE)
                    Found = Candidate;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return Found;
}

typedef struct _CX_PORT_ARG
{
    HANDLE Port;
    SOCKET Socket;
    LONG Result;        /* the option's result, or -1 until the thread ran */
    int Error;
    DWORD Status;
} CX_PORT_ARG;

/* The completion thread of ByPortThread: calls the option the moment the completion arrives */
static
DWORD
WINAPI
PortThread(PVOID Param)
{
    CX_PORT_ARG *Arg = Param;
    DWORD Bytes;
    ULONG_PTR Key;
    OVERLAPPED *Ov;

    if (!GetQueuedCompletionStatus(Arg->Port, &Bytes, &Key, &Ov, 10000))
    {
        Arg->Status = GetLastError();
        Arg->Result = -2;
        return 0;
    }
    Arg->Status = 0;
    Arg->Result = setsockopt(Arg->Socket, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, NULL, 0);
    Arg->Error = WSAGetLastError();
    return 0;
}

static
void
OneConnect(const char *What, ULONG Address, CX_MODE Mode, BOOL WithData)
{
    SOCKET Listen, Client, Server;
    struct sockaddr_in Addr, Local, Peer;
    int Len = sizeof(Addr), PeerLen = sizeof(Peer), Result, Error = 0, Got;
    OVERLAPPED Overlapped;
    HANDLE Event = NULL, Port = NULL, Thread = NULL;
    CX_PORT_ARG Arg;
    DWORD Bytes, Wait;
    BOOL Ok;
    char Data[8] = "initial", Buffer[16];
    DWORD Sent = 0;
    fd_set ReadSet;
    struct timeval Timeout;

    Listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ZeroMemory(&Addr, sizeof(Addr));
    Addr.sin_family = AF_INET;
    Addr.sin_addr.s_addr = Address;
    if (Listen == INVALID_SOCKET || bind(Listen, (struct sockaddr *)&Addr, sizeof(Addr)) ||
        listen(Listen, 4) || getsockname(Listen, (struct sockaddr *)&Addr, &Len))
    {
        skip("%s: listener setup failed: %d\n", What, WSAGetLastError());
        if (Listen != INVALID_SOCKET)
            closesocket(Listen);
        return;
    }

    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ZeroMemory(&Local, sizeof(Local));
    Local.sin_family = AF_INET;
    ok(bind(Client, (struct sockaddr *)&Local, sizeof(Local)) == 0, "%s: bind failed %d\n", What, WSAGetLastError());

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    ZeroMemory(&Arg, sizeof(Arg));
    Arg.Result = -1;
    if (Mode == ByEvent || Mode == ByOverlappedResult)
    {
        Event = CreateEventW(NULL, TRUE, FALSE, NULL);
        Overlapped.hEvent = Event;
    }
    else
    {
        Port = CreateIoCompletionPort((HANDLE)Client, NULL, 0, 0);
        ok(Port != NULL, "%s: CreateIoCompletionPort failed %lu\n", What, GetLastError());
        Arg.Port = Port;
        Arg.Socket = Client;
        if (Mode == ByPortThread)
            Thread = CreateThread(NULL, 0, PortThread, &Arg, 0, NULL);
    }

    Ok = pConnectEx(Client, (struct sockaddr *)&Addr, sizeof(Addr), WithData ? Data : NULL,
                    WithData ? sizeof(Data) : 0, &Sent, &Overlapped);
    Error = Ok ? 0 : WSAGetLastError();
    ok(Ok || Error == ERROR_IO_PENDING, "%s: ConnectEx failed %d\n", What, Error);

    switch (Mode)
    {
        case ByEvent:
            Wait = WaitForSingleObject(Event, 10000);
            ok(Wait == WAIT_OBJECT_0, "%s: the event was not signalled: %lu\n", What, Wait);
            Ok = GetOverlappedResult((HANDLE)Client, &Overlapped, &Bytes, FALSE);
            ok(Ok, "%s: GetOverlappedResult failed %lu\n", What, GetLastError());
            break;
        case ByOverlappedResult:
            Ok = GetOverlappedResult((HANDLE)Client, &Overlapped, &Bytes, TRUE);
            ok(Ok, "%s: GetOverlappedResult(wait) failed %lu\n", What, GetLastError());
            break;
        case ByCompletionPort:
        {
            ULONG_PTR Key;
            OVERLAPPED *Ov;

            Ok = GetQueuedCompletionStatus(Port, &Bytes, &Key, &Ov, 10000);
            ok(Ok && Ov == &Overlapped, "%s: completion %d, %p\n", What, Ok, Ov);
            break;
        }
        case ByPortThread:
            Wait = WaitForSingleObject(Thread, 15000);
            ok(Wait == WAIT_OBJECT_0, "%s: the completion thread did not end: %lu\n", What, Wait);
            ok(Arg.Status == 0, "%s: the thread got no completion: %lu\n", What, Arg.Status);
            ok(Arg.Result == 0, "%s: SO_UPDATE_CONNECT_CONTEXT in the completion thread: %ld, error %d\n",
               What, Arg.Result, Arg.Error);
            break;
    }

    if (Mode != ByPortThread)
    {
        Result = setsockopt(Client, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, NULL, 0);
        ok(Result == 0, "%s: SO_UPDATE_CONNECT_CONTEXT after the completion: %d, error %d\n",
           What, Result, WSAGetLastError());
    }

    /* the connection works as a connected socket */
    ZeroMemory(&Peer, sizeof(Peer));
    Result = getpeername(Client, (struct sockaddr *)&Peer, &PeerLen);
    ok(Result == 0, "%s: getpeername failed %d\n", What, WSAGetLastError());
    ok(Peer.sin_addr.s_addr == Addr.sin_addr.s_addr && Peer.sin_port == Addr.sin_port,
       "%s: peer %s:%u\n", What, inet_ntoa(Peer.sin_addr), ntohs(Peer.sin_port));

    FD_ZERO(&ReadSet);
    FD_SET(Listen, &ReadSet);
    Timeout.tv_sec = 5;
    Timeout.tv_usec = 0;
    Server = INVALID_SOCKET;
    if (select(0, &ReadSet, NULL, NULL, &Timeout) == 1)
        Server = accept(Listen, NULL, NULL);
    ok(Server != INVALID_SOCKET, "%s: nothing to accept\n", What);

    Result = send(Client, "hello", 5, 0);
    ok(Result == 5, "%s: send returned %d, error %d\n", What, Result, WSAGetLastError());
    Result = shutdown(Client, SD_SEND);
    ok(Result == 0, "%s: shutdown failed %d\n", What, WSAGetLastError());

    if (Server != INVALID_SOCKET)
    {
        int Total = 0, Expected = 5 + (WithData ? (int)sizeof(Data) : 0);

        ZeroMemory(Buffer, sizeof(Buffer));
        while (Total < Expected)
        {
            DWORD Timeo = 5000;

            setsockopt(Server, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeo, sizeof(Timeo));
            Got = recv(Server, Buffer + Total, sizeof(Buffer) - Total, 0);
            if (Got <= 0)
                break;
            Total += Got;
        }
        ok(Total == Expected, "%s: the server received %d of %d bytes\n", What, Total, Expected);
        ok(memcmp(Buffer + (Total - 5), "hello", 5) == 0, "%s: the data is wrong\n", What);
        Got = recv(Server, Buffer, sizeof(Buffer), 0);
        ok(Got == 0, "%s: the server read %d after the shutdown, expected the end of the stream\n", What, Got);
        closesocket(Server);
    }

    closesocket(Client);
    closesocket(Listen);
    if (Thread)
        CloseHandle(Thread);
    if (Port)
        CloseHandle(Port);
    if (Event)
        CloseHandle(Event);
}

START_TEST(connectexcontext)
{
    WSADATA Data;
    SOCKET Probe;
    GUID Guid = WSAID_CONNECTEX;
    DWORD Bytes;
    ULONG Nic = OwnAddress();
    static const char *ModeNames[] = { "event", "GetOverlappedResult", "port", "port thread" };
    struct { const char *Name; ULONG Address; } Targets[2];
    int i, m, Round, TargetCount = 0;
    char What[96];

    ok(WSAStartup(MAKEWORD(2, 2), &Data) == 0, "WSAStartup failed\n");
    Probe = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Probe == INVALID_SOCKET ||
        WSAIoctl(Probe, SIO_GET_EXTENSION_FUNCTION_POINTER, &Guid, sizeof(Guid), &pConnectEx, sizeof(pConnectEx),
                 &Bytes, NULL, NULL))
    {
        skip("ConnectEx is not available: %d\n", WSAGetLastError());
        return;
    }
    closesocket(Probe);

    Targets[TargetCount].Name = "loopback";
    Targets[TargetCount++].Address = htonl(INADDR_LOOPBACK);
    if (Nic)
    {
        Targets[TargetCount].Name = "nic";
        Targets[TargetCount++].Address = Nic;
    }
    else
        skip("No local IPv4 address for the NIC rows\n");

    for (i = 0; i < TargetCount; i++)
    {
        for (m = ByEvent; m <= ByPortThread; m++)
        {
            for (Round = 0; Round < (m == ByPortThread ? 25 : 1); Round++)
            {
                sprintf(What, "%s/%s/%d", Targets[i].Name, ModeNames[m], Round);
                OneConnect(What, Targets[i].Address, m, FALSE);
            }
            sprintf(What, "%s/%s/data", Targets[i].Name, ModeNames[m]);
            OneConnect(What, Targets[i].Address, m, TRUE);
        }
    }
    WSACleanup();
}
