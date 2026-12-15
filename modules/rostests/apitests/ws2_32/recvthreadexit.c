/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     A stream socket keeps receiving, normal and urgent data, after the thread that last read from it, accepted
 *              it or connected it has ended
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values are what Windows 10 22H2 does (measured over 127.0.0.1, 5 rounds each): every case gets all the
 * bytes and the urgent byte.
 * - fill: the peer sends 32 KB, more than the receiver's buffer holds at first, and a thread reads exactly those with
 *   4 KB recvs (blocking, or overlapped WSARecvs it waits for) and ends; 300 ms later the peer sends 64 KB more, and
 *   another thread reads them.
 * - urgent data: the socket is accepted by a thread that ends, or connected by a thread that ends, or a thread that
 *   waits in recv(MSG_OOB) gets one urgent byte and ends, or (a socket connected by the main thread) a thread that
 *   waits in a recv of normal data gets one byte and ends; 300 ms later the peer sends data and an urgent byte
 *   (MSG_OOB): select reports the exception condition and recv(MSG_OOB) returns the byte.
 */

#include "ws2_32.h"

#define FILL_FIRST  32768
#define FILL_MORE   65536
#define PIECE       4096
#define ROUNDS      3

static UCHAR Data[FILL_FIRST + FILL_MORE];

typedef struct _EXIT_READER
{
    SOCKET Socket;
    BOOL Overlapped;
    ULONG Got;
    int Error;
} EXIT_READER;

/* Accepted end (*Receiver) and connected end (*Peer) of a connection over 127.0.0.1 */
static BOOL MakePair(SOCKET *Receiver, SOCKET *Peer)
{
    struct sockaddr_in Address;
    int Length = sizeof(Address);
    SOCKET Listener;

    *Receiver = *Peer = INVALID_SOCKET;
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener == INVALID_SOCKET)
        return FALSE;
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) ||
        listen(Listener, 2) ||
        getsockname(Listener, (struct sockaddr *)&Address, &Length))
    {
        closesocket(Listener);
        return FALSE;
    }
    *Peer = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (*Peer != INVALID_SOCKET && connect(*Peer, (struct sockaddr *)&Address, sizeof(Address)) == 0)
        *Receiver = accept(Listener, NULL, NULL);
    closesocket(Listener);
    if (*Receiver == INVALID_SOCKET)
    {
        if (*Peer != INVALID_SOCKET)
            closesocket(*Peer);
        *Peer = INVALID_SOCKET;
        return FALSE;
    }
    return TRUE;
}

static DWORD WINAPI FirstReader(LPVOID Context)
{
    EXIT_READER *Reader = Context;
    char Buffer[PIECE];

    while (Reader->Got < FILL_FIRST)
    {
        ULONG Want = min(sizeof(Buffer), FILL_FIRST - Reader->Got);
        int Result;

        if (Reader->Overlapped)
        {
            WSAOVERLAPPED Overlapped;
            WSABUF Buf;
            DWORD Got = 0, Flags = 0;

            ZeroMemory(&Overlapped, sizeof(Overlapped));
            Overlapped.hEvent = WSACreateEvent();
            Buf.buf = Buffer;
            Buf.len = Want;
            if (WSARecv(Reader->Socket, &Buf, 1, &Got, &Flags, &Overlapped, NULL) == SOCKET_ERROR)
            {
                if (WSAGetLastError() != WSA_IO_PENDING ||
                    !WSAGetOverlappedResult(Reader->Socket, &Overlapped, &Got, TRUE, &Flags))
                    Got = 0;
            }
            WSACloseEvent(Overlapped.hEvent);
            Result = (int)Got;
        }
        else
        {
            Result = recv(Reader->Socket, Buffer, Want, 0);
        }
        if (Result <= 0)
        {
            Reader->Error = Result == 0 ? -1 : WSAGetLastError();
            break;
        }
        Reader->Got += Result;
    }

    /* The thread ends right after its last read */
    return 0;
}

static void RunFill(const char *Row, BOOL Overlapped, ULONG Round)
{
    static UCHAR Buffer[8192];
    SOCKET Receiver, Peer;
    EXIT_READER Reader;
    HANDLE Thread;
    DWORD Timeout = 10000;
    ULONG Got = 0, Mismatch = MAXULONG, k;
    int Error = 0;

    if (!MakePair(&Receiver, &Peer))
    {
        skip("%s %lu: no connection\n", Row, Round);
        return;
    }
    ok(send(Peer, (char *)Data, FILL_FIRST, 0) == FILL_FIRST, "%s %lu: first send failed\n", Row, Round);
    Sleep(100);

    ZeroMemory(&Reader, sizeof(Reader));
    Reader.Socket = Receiver;
    Reader.Overlapped = Overlapped;
    Thread = CreateThread(NULL, 0, FirstReader, &Reader, 0, NULL);
    ok(Thread != NULL, "%s %lu: CreateThread failed with %lu\n", Row, Round, GetLastError());
    if (Thread)
    {
        WaitForSingleObject(Thread, INFINITE);
        CloseHandle(Thread);
    }
    ok(Reader.Got == FILL_FIRST, "%s %lu: the first reader got %lu bytes, error %d\n", Row, Round, Reader.Got,
       Reader.Error);

    /* The reader is gone: what comes now must still be received */
    Sleep(300);
    ok(send(Peer, (char *)Data + FILL_FIRST, FILL_MORE, 0) == FILL_MORE, "%s %lu: second send failed\n", Row, Round);
    setsockopt(Receiver, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    while (Got < FILL_MORE)
    {
        int Result = recv(Receiver, (char *)Buffer, sizeof(Buffer), 0);

        if (Result <= 0)
        {
            Error = Result == 0 ? -1 : WSAGetLastError();
            break;
        }
        for (k = 0; k < (ULONG)Result && Mismatch == MAXULONG; k++)
        {
            if (Buffer[k] != Data[FILL_FIRST + Got + k])
                Mismatch = Got + k;
        }
        Got += Result;
    }
    ok(Got == FILL_MORE, "%s %lu: got %lu of %u bytes after the reader ended, error %d\n", Row, Round, Got,
       FILL_MORE, Error);
    ok(Mismatch == MAXULONG, "%s %lu: byte %lu is not what was sent\n", Row, Round, Mismatch);

    closesocket(Receiver);
    closesocket(Peer);
}

enum { URGENT_ACCEPT, URGENT_CONNECT, URGENT_READ, URGENT_READ_DATA };

typedef struct _URGENT_THREAD
{
    int How;
    SOCKET Listener;
    SOCKET Socket;
    USHORT Port;
    BOOL GotFirst;
} URGENT_THREAD;

static DWORD WINAPI UrgentThread(LPVOID Context)
{
    URGENT_THREAD *Arm = Context;
    struct sockaddr_in Address;
    char Byte;

    switch (Arm->How)
    {
        case URGENT_ACCEPT:
            Arm->Socket = accept(Arm->Listener, NULL, NULL);
            break;
        case URGENT_CONNECT:
            Arm->Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            ZeroMemory(&Address, sizeof(Address));
            Address.sin_family = AF_INET;
            Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            Address.sin_port = Arm->Port;
            if (connect(Arm->Socket, (struct sockaddr *)&Address, sizeof(Address)))
            {
                closesocket(Arm->Socket);
                Arm->Socket = INVALID_SOCKET;
            }
            break;
        case URGENT_READ:
            Arm->GotFirst = (recv(Arm->Socket, &Byte, 1, MSG_OOB) == 1 && Byte == '1');
            break;
        case URGENT_READ_DATA:
            Arm->GotFirst = (recv(Arm->Socket, &Byte, 1, 0) == 1 && Byte == 'x');
            break;
    }

    /* The thread ends here */
    return 0;
}

static void RunUrgent(const char *Row, int How, ULONG Round)
{
    URGENT_THREAD Arm;
    struct sockaddr_in Address;
    int Length = sizeof(Address), Selected, Result, Error = 0;
    SOCKET Peer = INVALID_SOCKET;
    struct timeval Wait = { 3, 0 };
    fd_set Except;
    u_long On = 1;
    HANDLE Thread;
    char Byte = 0;

    ZeroMemory(&Arm, sizeof(Arm));
    Arm.How = How;
    Arm.Socket = INVALID_SOCKET;
    Arm.Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (Arm.Listener == INVALID_SOCKET ||
        bind(Arm.Listener, (struct sockaddr *)&Address, sizeof(Address)) ||
        listen(Arm.Listener, 2) ||
        getsockname(Arm.Listener, (struct sockaddr *)&Address, &Length))
    {
        skip("%s %lu: no listener\n", Row, Round);
        if (Arm.Listener != INVALID_SOCKET)
            closesocket(Arm.Listener);
        return;
    }
    Arm.Port = Address.sin_port;

    switch (How)
    {
        case URGENT_ACCEPT:
            Thread = CreateThread(NULL, 0, UrgentThread, &Arm, 0, NULL);
            Peer = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            connect(Peer, (struct sockaddr *)&Address, sizeof(Address));
            if (Thread)
            {
                WaitForSingleObject(Thread, 10000);
                CloseHandle(Thread);
            }
            break;
        case URGENT_CONNECT:
            Thread = CreateThread(NULL, 0, UrgentThread, &Arm, 0, NULL);
            Peer = accept(Arm.Listener, NULL, NULL);
            if (Thread)
            {
                WaitForSingleObject(Thread, 10000);
                CloseHandle(Thread);
            }
            break;
        case URGENT_READ_DATA:
            /* The socket under test is the connecting end here, connected by this thread */
            Arm.Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (Arm.Socket != INVALID_SOCKET && connect(Arm.Socket, (struct sockaddr *)&Address, sizeof(Address)))
            {
                closesocket(Arm.Socket);
                Arm.Socket = INVALID_SOCKET;
            }
            Peer = accept(Arm.Listener, NULL, NULL);
            if (Arm.Socket == INVALID_SOCKET || Peer == INVALID_SOCKET)
                break;
            Thread = CreateThread(NULL, 0, UrgentThread, &Arm, 0, NULL);
            Sleep(200);
            send(Peer, "x", 1, 0);
            if (Thread)
            {
                ok(WaitForSingleObject(Thread, 5000) == WAIT_OBJECT_0, "%s %lu: the reader did not return\n", Row,
                   Round);
                CloseHandle(Thread);
            }
            ok(Arm.GotFirst, "%s %lu: the first byte did not come\n", Row, Round);
            break;
        default:
            Peer = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            connect(Peer, (struct sockaddr *)&Address, sizeof(Address));
            Arm.Socket = accept(Arm.Listener, NULL, NULL);
            Thread = CreateThread(NULL, 0, UrgentThread, &Arm, 0, NULL);
            Sleep(200);
            send(Peer, "1", 1, MSG_OOB);
            if (Thread)
            {
                ok(WaitForSingleObject(Thread, 5000) == WAIT_OBJECT_0, "%s %lu: the reader did not return\n", Row,
                   Round);
                CloseHandle(Thread);
            }
            ok(Arm.GotFirst, "%s %lu: the first urgent byte did not come\n", Row, Round);
            break;
    }
    closesocket(Arm.Listener);
    if (Arm.Socket == INVALID_SOCKET || Peer == INVALID_SOCKET)
    {
        ok(0, "%s %lu: no connection\n", Row, Round);
        if (Arm.Socket != INVALID_SOCKET)
            closesocket(Arm.Socket);
        if (Peer != INVALID_SOCKET)
            closesocket(Peer);
        return;
    }

    /* The thread is gone: urgent data that comes now must still be received */
    Sleep(300);
    ok(send(Peer, "data", 4, 0) == 4, "%s %lu: send failed\n", Row, Round);
    ok(send(Peer, "U", 1, MSG_OOB) == 1, "%s %lu: send(MSG_OOB) failed\n", Row, Round);
    FD_ZERO(&Except);
    FD_SET(Arm.Socket, &Except);
    Selected = select(0, NULL, NULL, &Except, &Wait);
    ok(Selected == 1, "%s %lu: select returned %d\n", Row, Round, Selected);
    ioctlsocket(Arm.Socket, FIONBIO, &On);
    Result = recv(Arm.Socket, &Byte, 1, MSG_OOB);
    if (Result != 1)
        Error = WSAGetLastError();
    ok(Result == 1 && Byte == 'U', "%s %lu: recv(MSG_OOB) returned %d, byte 0x%x, error %d\n", Row, Round, Result,
       (UCHAR)Byte, Error);

    closesocket(Arm.Socket);
    closesocket(Peer);
}

START_TEST(recvthreadexit)
{
    WSADATA WsaData;
    ULONG Round, i;

    ok(WSAStartup(MAKEWORD(2, 2), &WsaData) == 0, "WSAStartup failed\n");
    for (i = 0; i < sizeof(Data); i++)
        Data[i] = (UCHAR)(i % 251);

    for (Round = 0; Round < ROUNDS; Round++)
    {
        RunFill("fill", FALSE, Round);
        RunFill("fill overlapped", TRUE, Round);
        RunUrgent("urgent, accepting thread ended", URGENT_ACCEPT, Round);
        RunUrgent("urgent, connecting thread ended", URGENT_CONNECT, Round);
        RunUrgent("urgent, thread that read urgent data ended", URGENT_READ, Round);
        RunUrgent("urgent, connected socket, thread that read data ended", URGENT_READ_DATA, Round);
    }

    WSACleanup();
}
