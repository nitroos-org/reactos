/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     A ConnectEx through a completion port completes with the connect's result when the thread that issued
 *              it ends while the connect is pending
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The listener has backlog 1 and one connection that is not accepted yet, so the ConnectEx stays pending until the
 * main thread accepts. Windows 10 22H2 (measured, x64 and x86) completes it with success both when the issuing thread
 * waits and when it has ended before the accept; the completion packet arrives on the port in both cases.
 */

#include "ws2_32.h"
#include <mswsock.h>

#define ACCEPT_DELAY 1000
#define PACKET_WAIT  20000

static LPFN_CONNECTEX pConnectEx;

typedef struct _ISSUER
{
    SOCKET Socket;
    struct sockaddr_in To;
    OVERLAPPED Overlapped;
    HANDLE Done;        /* the alive issuer waits for this before it ends; NULL: it ends at once */
    BOOL Result;
    int Error;
} ISSUER;

static DWORD WINAPI IssuerThread(LPVOID Context)
{
    ISSUER *Issuer = Context;
    DWORD Sent = 0;

    Issuer->Result = pConnectEx(Issuer->Socket, (struct sockaddr *)&Issuer->To, sizeof(Issuer->To), NULL, 0, &Sent,
                                &Issuer->Overlapped);
    Issuer->Error = Issuer->Result ? 0 : WSAGetLastError();
    if (Issuer->Done)
        WaitForSingleObjectEx(Issuer->Done, PACKET_WAIT + ACCEPT_DELAY, TRUE);
    return 0;
}

static void RunCell(const char *Row, BOOL Alive)
{
    SOCKET Listener, Filler, First = INVALID_SOCKET, Second = INVALID_SOCKET;
    struct sockaddr_in Address, Local;
    int Length = sizeof(Address);
    HANDLE Port, Thread;
    ISSUER *Issuer;
    DWORD Bytes = 0;
    ULONG_PTR Key = 0;
    LPOVERLAPPED Packet = NULL;
    BOOL Ok;
    DWORD Error = 0;

    Issuer = calloc(1, sizeof(*Issuer));
    Port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
    Listener = socket(AF_INET, SOCK_STREAM, 0);
    Filler = socket(AF_INET, SOCK_STREAM, 0);
    Issuer->Socket = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED);
    ok(Issuer && Port && Listener != INVALID_SOCKET && Filler != INVALID_SOCKET && Issuer->Socket != INVALID_SOCKET,
       "%s: setup failed\n", Row);

    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok(bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) == 0, "%s: bind failed\n", Row);
    ok(getsockname(Listener, (struct sockaddr *)&Address, &Length) == 0, "%s: getsockname failed\n", Row);
    ok(listen(Listener, 1) == 0, "%s: listen failed\n", Row);

    /* The backlog is full: the ConnectEx stays pending until the accept below */
    ok(connect(Filler, (struct sockaddr *)&Address, sizeof(Address)) == 0, "%s: connect failed\n", Row);

    memset(&Local, 0, sizeof(Local));
    Local.sin_family = AF_INET;
    ok(bind(Issuer->Socket, (struct sockaddr *)&Local, sizeof(Local)) == 0, "%s: bind failed\n", Row);
    ok(CreateIoCompletionPort((HANDLE)Issuer->Socket, Port, 1, 0) == Port, "%s: port association failed\n", Row);
    Issuer->To = Address;
    Issuer->Done = Alive ? CreateEventW(NULL, TRUE, FALSE, NULL) : NULL;

    Thread = CreateThread(NULL, 0, IssuerThread, Issuer, 0, NULL);
    ok(Thread != NULL, "%s: CreateThread failed: %lu\n", Row, GetLastError());
    if (!Thread)
        goto Cleanup;
    if (!Alive)
        ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "%s: the issuing thread did not end\n", Row);

    Sleep(ACCEPT_DELAY);
    if (!Alive)
        ok(Issuer->Result == FALSE && Issuer->Error == ERROR_IO_PENDING,
           "%s: ConnectEx returned %d, error %d\n", Row, Issuer->Result, Issuer->Error);

    First = accept(Listener, NULL, NULL);
    Second = accept(Listener, NULL, NULL);
    ok(First != INVALID_SOCKET && Second != INVALID_SOCKET, "%s: accept failed\n", Row);

    Ok = GetQueuedCompletionStatus(Port, &Bytes, &Key, &Packet, PACKET_WAIT);
    if (!Ok)
        Error = GetLastError();
    ok(Packet == &Issuer->Overlapped, "%s: no completion packet for the ConnectEx (error %lu)\n", Row, Error);
    ok(Ok && Error == 0, "%s: the ConnectEx completed with error %lu\n", Row, Error);

    if (Alive)
    {
        SetEvent(Issuer->Done);
        ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "%s: the issuing thread did not end\n", Row);
    }
    CloseHandle(Thread);

Cleanup:
    if (Issuer->Done)
        CloseHandle(Issuer->Done);
    if (First != INVALID_SOCKET)
        closesocket(First);
    if (Second != INVALID_SOCKET)
        closesocket(Second);
    closesocket(Issuer->Socket);
    closesocket(Filler);
    closesocket(Listener);
    CloseHandle(Port);
    /* Left allocated when no packet came: the request may still write to its OVERLAPPED */
    if (Packet)
        free(Issuer);
}

START_TEST(connectexthreadexit)
{
    WSADATA Data;
    GUID Guid = WSAID_CONNECTEX;
    DWORD Returned = 0;
    SOCKET Socket;

    if (WSAStartup(MAKEWORD(2, 2), &Data) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }
    Socket = socket(AF_INET, SOCK_STREAM, 0);
    if (WSAIoctl(Socket, SIO_GET_EXTENSION_FUNCTION_POINTER, &Guid, sizeof(Guid), &pConnectEx, sizeof(pConnectEx),
                 &Returned, NULL, NULL) != 0 || !pConnectEx)
    {
        skip("no ConnectEx\n");
        closesocket(Socket);
        WSACleanup();
        return;
    }
    closesocket(Socket);

    RunCell("issuing thread alive", TRUE);
    RunCell("issuing thread ended", FALSE);

    WSACleanup();
}
