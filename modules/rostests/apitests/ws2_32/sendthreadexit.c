/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     The bytes a send has taken are delivered also when the thread that sent them ends right after its last
 *              send, with the socket still open or closed by that thread; the peer reads them only after the thread is
 *              gone. SO_LINGER with a zero time-out resets the connection at the close, and with a time-out the close
 *              waits for it and then resets. A socket whose peer resets is given back once the reset is in.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values are what Windows 10 22H2 does (measured over 127.0.0.1): every byte arrives in each case where
 * the thread ends; a zero linger time-out makes the peer's recv fail with WSAECONNRESET at once and
 * receive none of the bytes it had not read; a 5 s time-out with a peer that reads nothing makes closesocket return 0
 * after 5 s, and then the peer's recv fails with WSAECONNRESET.
 */

#include "closehold.h"

#define CHUNK       65536
#define OV_TOTAL    (2u * 1024 * 1024)
#define READ_WAIT   30000

typedef struct _EXIT_SENDER
{
    SOCKET Socket;
    BOOL Overlapped;    /* 64 KB overlapped sends, each waited for; else non-blocking sends until one would block */
    BOOL Close;         /* closesocket right after the last send */
    int Linger;         /* -1: default; else SO_LINGER on with this time-out, set before the close */
    ULONG Total;
    ULONG Sent;
    int Error;
    int CloseResult;
    int CloseError;
    ULONG CloseMs;
} EXIT_SENDER;

static UCHAR Data[OV_TOTAL];

static ULONG SendOverlapped(SOCKET Socket, ULONG Total, int *Error)
{
    WSAOVERLAPPED Overlapped;
    ULONG Offset = 0;

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = WSACreateEvent();
    *Error = 0;
    while (Offset < Total)
    {
        WSABUF Buffer;
        DWORD Sent = 0, Flags = 0;

        Buffer.len = min(CHUNK, Total - Offset);
        Buffer.buf = (char *)Data + Offset;
        WSAResetEvent(Overlapped.hEvent);
        if (WSASend(Socket, &Buffer, 1, &Sent, 0, &Overlapped, NULL) == SOCKET_ERROR)
        {
            if (WSAGetLastError() != WSA_IO_PENDING ||
                !WSAGetOverlappedResult(Socket, &Overlapped, &Sent, TRUE, &Flags))
            {
                *Error = WSAGetLastError();
                break;
            }
        }
        if (Sent == 0)
        {
            *Error = -1;
            break;
        }
        Offset += Sent;
    }
    WSACloseEvent(Overlapped.hEvent);
    return Offset;
}

/* Non-blocking sends until they would block for half a second: the peer reads nothing, so the window, the transport's
 * queue and the peer's buffers are full (a send can would-block for a moment while the bytes move on) */
static ULONG SendUntilFull(SOCKET Socket, int *Error)
{
    ULONG Offset = 0;
    u_long On = 1, Off = 0;
    int Blocked = 0;

    *Error = 0;
    ioctlsocket(Socket, FIONBIO, &On);
    for (;;)
    {
        /* Data[i] is i % 251: starting at Offset % 251 continues the pattern */
        int Result = send(Socket, (char *)Data + (Offset % 251), CHUNK, 0);

        if (Result == SOCKET_ERROR)
        {
            if (WSAGetLastError() != WSAEWOULDBLOCK)
            {
                *Error = WSAGetLastError();
                break;
            }
            if (++Blocked == 5)
                break;
            Sleep(100);
            continue;
        }
        Blocked = 0;
        Offset += Result;
        if (Offset >= 64u * 1024 * 1024)
            break;
    }
    ioctlsocket(Socket, FIONBIO, &Off);
    return Offset;
}

static DWORD WINAPI SenderThread(LPVOID Context)
{
    EXIT_SENDER *Sender = Context;

    if (Sender->Overlapped)
        Sender->Sent = SendOverlapped(Sender->Socket, Sender->Total, &Sender->Error);
    else
        Sender->Sent = SendUntilFull(Sender->Socket, &Sender->Error);

    if (Sender->Linger >= 0)
    {
        struct linger Linger;

        Linger.l_onoff = 1;
        Linger.l_linger = (u_short)Sender->Linger;
        setsockopt(Sender->Socket, SOL_SOCKET, SO_LINGER, (char *)&Linger, sizeof(Linger));
    }
    if (Sender->Close)
    {
        ULONG Start = GetTickCount();

        Sender->CloseResult = closesocket(Sender->Socket);
        Sender->CloseError = Sender->CloseResult ? WSAGetLastError() : 0;
        Sender->CloseMs = GetTickCount() - Start;
    }

    /* The thread ends here, right after its last send (or its close) */
    return 0;
}

/* Byte i of the stream is i % 251, which both senders send. Expect bytes, then the orderly end if the sender is closed
 * (else the peer stops when it has them) */
static void CheckStream(const char *Row, SOCKET Peer, ULONG Expect, BOOL Closed)
{
    static UCHAR Buffer[CHUNK];
    ULONG Received = 0, Mismatch = MAXULONG;
    DWORD Timeout = READ_WAIT;
    int End = -2;

    setsockopt(Peer, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    for (;;)
    {
        int Result, i;

        if (!Closed && Received >= Expect)
            break;
        Result = recv(Peer, (char *)Buffer, sizeof(Buffer), 0);
        if (Result == 0)
        {
            End = 0;
            break;
        }
        if (Result < 0)
        {
            End = WSAGetLastError();
            break;
        }
        for (i = 0; i < Result && Mismatch == MAXULONG; i++)
        {
            if (Buffer[i] != (UCHAR)((Received + i) % 251))
                Mismatch = Received + i;
        }
        Received += Result;
    }

    ok(Received == Expect, "%s: the peer got %lu of %lu bytes\n", Row, Received, Expect);
    ok(Mismatch == MAXULONG, "%s: byte %lu is not what was sent\n", Row, Mismatch);
    if (Closed)
        ok(End == 0, "%s: the stream did not end in order, error %d\n", Row, End);
}

/* A thread sends and ends; the peer reads only after it is gone */
static void RunThreadExit(const char *Row, BOOL Overlapped, BOOL Close)
{
    SOCKET Sender, Peer;
    EXIT_SENDER Context;
    HANDLE Thread;

    if (!HoldPair(&Sender, &Peer))
    {
        skip("%s: no connection\n", Row);
        return;
    }
    ZeroMemory(&Context, sizeof(Context));
    Context.Socket = Sender;
    Context.Overlapped = Overlapped;
    Context.Close = Close;
    Context.Linger = -1;
    Context.Total = OV_TOTAL - CHUNK;

    Thread = CreateThread(NULL, 0, SenderThread, &Context, 0, NULL);
    ok(Thread != NULL, "%s: CreateThread failed: %lu\n", Row, GetLastError());
    if (!Thread)
    {
        closesocket(Sender);
        closesocket(Peer);
        return;
    }
    ok(WaitForSingleObject(Thread, 60000) == WAIT_OBJECT_0, "%s: the sender did not end\n", Row);
    CloseHandle(Thread);
    ok(Context.Error == 0, "%s: the send failed with %d after %lu bytes\n", Row, Context.Error, Context.Sent);
    ok(Context.Sent != 0, "%s: nothing was sent\n", Row);

    CheckStream(Row, Peer, Context.Sent, Close);

    if (!Close)
        closesocket(Sender);
    closesocket(Peer);
}

/* SO_LINGER on with Seconds, then the close, in a thread that ends; the peer has read nothing */
static void RunLinger(int Seconds)
{
    SOCKET Sender, Peer;
    EXIT_SENDER Context;
    HANDLE Thread;
    char Buffer[4096];
    int Result;
    ULONG Read;
    DWORD Timeout = READ_WAIT;

    if (!HoldPair(&Sender, &Peer))
    {
        skip("linger %d: no connection\n", Seconds);
        return;
    }
    ZeroMemory(&Context, sizeof(Context));
    Context.Socket = Sender;
    Context.Close = TRUE;
    Context.Linger = Seconds;

    Thread = CreateThread(NULL, 0, SenderThread, &Context, 0, NULL);
    ok(WaitForSingleObject(Thread, 60000) == WAIT_OBJECT_0, "linger %d: the sender did not end\n", Seconds);
    CloseHandle(Thread);

    ok(Context.Sent != 0, "linger %d: nothing was sent\n", Seconds);
    ok(Context.CloseResult == 0, "linger %d: closesocket failed with %d\n", Seconds, Context.CloseError);
    if (Seconds == 0)
        ok(Context.CloseMs < 2000, "linger 0: closesocket took %lu ms\n", Context.CloseMs);
    else
        ok(Context.CloseMs >= Seconds * 1000 - 500 && Context.CloseMs < Seconds * 1000 + 3000,
           "linger %d: closesocket took %lu ms\n", Seconds, Context.CloseMs);

    /* The reset discards what the peer had not read: on Windows its first recv fails. Here the bytes that were in the
     * peer's receive buffer when the reset came are still read first (the reset is seen by the next receive from the
     * transport): counted, and the reset must follow them */
    setsockopt(Peer, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    for (Read = 0; (Result = recv(Peer, Buffer, sizeof(Buffer), 0)) > 0; Read += Result)
        ;
    ok(Result == SOCKET_ERROR && WSAGetLastError() == WSAECONNRESET,
       "linger %d: the peer's recv returned %d, error %d\n", Seconds, Result, WSAGetLastError());
    todo_ros ok(Read == 0, "linger %d: the peer read %lu bytes before the reset\n", Seconds, Read);
    closesocket(Peer);
}

/* A thread fills the window and closes; the peer then resets: the socket is given back */
static void RunReleaseOnReset(void)
{
    SOCKET Sender, Peer;
    EXIT_SENDER Context;
    HANDLE Thread;
    struct linger Linger = { 1, 0 };
    LONG Files, Took;

    HoldLiveBase = HoldLiveSockets();
    Files = HoldFileObjects();
    if (!HoldPair(&Sender, &Peer))
    {
        skip("release: no connection\n");
        return;
    }
    ZeroMemory(&Context, sizeof(Context));
    Context.Socket = Sender;
    Context.Close = TRUE;
    Context.Linger = -1;

    Thread = CreateThread(NULL, 0, SenderThread, &Context, 0, NULL);
    ok(WaitForSingleObject(Thread, 60000) == WAIT_OBJECT_0, "release: the sender did not end\n");
    CloseHandle(Thread);
    ok(Context.Sent != 0 && Context.CloseResult == 0, "release: %lu bytes sent, close %d\n", Context.Sent, Context.CloseError);

    /* The peer goes away with a reset (it has unread data): the closed sender has nobody to deliver to */
    setsockopt(Peer, SOL_SOCKET, SO_LINGER, (char *)&Linger, sizeof(Linger));
    closesocket(Peer);

    Took = HoldWaitFileObjects(Files, 20000);
    ok(Took >= 0, "release: file objects %ld (before %ld), sockets %ld (before %ld)\n",
       HoldFileObjects(), Files, HoldLiveSockets(), HoldLiveBase);
    if (Took >= 0)
        trace("release: the socket was given back %ld ms after the peer's reset\n", Took);
}

static void Prepare(void)
{
    ULONG i;

    for (i = 0; i < OV_TOTAL; i++)
        Data[i] = (UCHAR)(i % 251);
}

START_TEST(sendthreadexit)
{
    WSADATA WsaData;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }
    Prepare();

    RunThreadExit("overlapped, socket left open", TRUE, FALSE);
    RunThreadExit("overlapped, closed by the thread", TRUE, TRUE);
    RunThreadExit("non-blocking until full, socket left open", FALSE, FALSE);
    RunThreadExit("non-blocking until full, closed by the thread", FALSE, TRUE);
    RunLinger(0);
    RunLinger(5);
    RunReleaseOnReset();

    WSACleanup();
}
