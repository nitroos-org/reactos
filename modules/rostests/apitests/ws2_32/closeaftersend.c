/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     A stream socket that is closed right after its last send (default linger, no shutdown, no wait for
 *              the peer) still delivers every byte that send accepted, followed by the orderly end of the stream.
 *              The peer checks each byte it receives against the pattern that was sent and counts them.
 *              A connection that is reset because the closing side still had unread received data is not a loss:
 *              the peer then sees a reset and no orderly end.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ws2_32.h"
#include <iphlpapi.h>
#include <winuser.h>

#define MAXULONGLONG ((ULONGLONG)-1)
#define PIECE 16384
#define WAIT_SECONDS 60

typedef struct _PEER
{
    SOCKET Socket;
    ULONGLONG Received;
    ULONGLONG Mismatch;     /* offset of the first byte that is not the pattern, or MAXULONGLONG */
    int Ended;              /* 1: orderly end, 0: error or timeout */
    int Error;
    ULONGLONG StallAt;      /* the peer reads slowly once it has this many bytes (0: never) */
    DWORD StallStep;        /* slow reads: bytes per read (0: SLOW_STEP) */
    DWORD StallSleep;       /* slow reads: milliseconds between reads (0: 1) */
    BOOL PlainRecv;         /* read with a blocking recv, no select first */
} PEER;

/* More than the sender's send window, the transport's queue and the peer's receive buffers hold together: the peer
 * reads the last part of the stream in small steps with a pause between them, so the sender waits for it and its last
 * send returns while its window is still filled */
#define SLOW_TAIL (320 * 1024)
#define SLOW_STEP 8192

static UCHAR PatternByte(ULONGLONG Offset)
{
    return (UCHAR)((Offset * 131u) ^ (Offset >> 9) ^ (Offset >> 17));
}

static DWORD WINAPI PeerThread(LPVOID Context)
{
    PEER *Peer = Context;
    static UCHAR Buffer[65536];
    ULONGLONG Offset = 0;

    Peer->Mismatch = MAXULONGLONG;
    for (;;)
    {
        fd_set Read;
        struct timeval Timeout;
        int Result, i;
        BOOL Slow;

        FD_ZERO(&Read);
        FD_SET(Peer->Socket, &Read);
        Timeout.tv_sec = WAIT_SECONDS;
        Timeout.tv_usec = 0;
        Result = Peer->PlainRecv ? 1 : select(0, &Read, NULL, NULL, &Timeout);
        if (Result <= 0)
        {
            Peer->Ended = 0;
            Peer->Error = Result == 0 ? -1 : WSAGetLastError();
            break;
        }
        Slow = Peer->StallAt != 0 && Offset >= Peer->StallAt;
        Result = recv(Peer->Socket, (char *)Buffer, Slow ? (Peer->StallStep ? Peer->StallStep : SLOW_STEP) : sizeof(Buffer), 0);
        if (Result == 0)
        {
            Peer->Ended = 1;
            break;
        }
        if (Result < 0)
        {
            Peer->Ended = 0;
            Peer->Error = WSAGetLastError();
            break;
        }
        for (i = 0; i < Result && Peer->Mismatch == MAXULONGLONG; i++)
        {
            if (Buffer[i] != PatternByte(Offset + i))
                Peer->Mismatch = Offset + i;
        }
        Offset += Result;
        Peer->Received = Offset;

        if (Slow)
            Sleep(Peer->StallSleep ? Peer->StallSleep : 1);
    }
    return 0;
}

/* The first IPv4 address of the machine that is not loopback or link-local; 0 when there is none */
static ULONG OwnAddress(void)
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

static SOCKET ListenOn(struct sockaddr_in *Address, ULONG Addr);

static SOCKET Listen(struct sockaddr_in *Address)
{
    return ListenOn(Address, htonl(INADDR_LOOPBACK));
}

static SOCKET ListenOn(struct sockaddr_in *Address, ULONG Addr)
{
    SOCKET Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int Length = sizeof(*Address);

    ZeroMemory(Address, sizeof(*Address));
    Address->sin_family = AF_INET;
    Address->sin_addr.s_addr = Addr;
    ok(bind(Listener, (struct sockaddr *)Address, sizeof(*Address)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(listen(Listener, 1) == 0, "listen failed: %d\n", WSAGetLastError());
    ok(getsockname(Listener, (struct sockaddr *)Address, &Length) == 0, "getsockname failed: %d\n", WSAGetLastError());
    return Listener;
}

/* Sends Total bytes, closes at once; with Unread the sender has been sent a byte that it never reads */
static void RunOne(ULONGLONG Total, BOOL NonBlocking, BOOL Unread, BOOL Stall)
{
    static UCHAR Piece[PIECE];
    struct sockaddr_in Address;
    SOCKET Listener = Listen(&Address), Sender;
    PEER Peer;
    HANDLE Thread;
    ULONGLONG Sent = 0;
    int Failed = 0;
    DWORD Wait;
    char Row[80];

    sprintf(Row, "%I64u bytes, %s%s%s", Total, NonBlocking ? "non-blocking" : "blocking",
            Stall ? ", peer reads the tail slowly" : "", Unread ? ", unread data" : "");
    ZeroMemory(&Peer, sizeof(Peer));
    if (Stall && Total > SLOW_TAIL)
        Peer.StallAt = Total - SLOW_TAIL;
    Sender = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(connect(Sender, (struct sockaddr *)&Address, sizeof(Address)) == 0, "connect failed: %d\n", WSAGetLastError());
    Peer.Socket = accept(Listener, NULL, NULL);
    ok(Peer.Socket != INVALID_SOCKET, "accept failed: %d\n", WSAGetLastError());
    closesocket(Listener);

    if (Unread)
    {
        /* The peer's byte has to be at the sender before it closes */
        fd_set Read;
        struct timeval Timeout = { WAIT_SECONDS, 0 };

        ok(send(Peer.Socket, "x", 1, 0) == 1, "send of the unread byte failed: %d\n", WSAGetLastError());
        FD_ZERO(&Read);
        FD_SET(Sender, &Read);
        ok(select(0, &Read, NULL, NULL, &Timeout) == 1, "the unread byte did not arrive\n");
    }

    if (NonBlocking)
    {
        u_long On = 1;
        ioctlsocket(Sender, FIONBIO, &On);
    }

    Thread = CreateThread(NULL, 0, PeerThread, &Peer, 0, NULL);

    while (Sent < Total)
    {
        ULONGLONG Want = min((ULONGLONG)PIECE, Total - Sent);
        UINT i;
        int Result;

        for (i = 0; i < Want; i++)
            Piece[i] = PatternByte(Sent + i);
        Result = send(Sender, (char *)Piece, (int)Want, 0);
        if (Result == SOCKET_ERROR)
        {
            if (NonBlocking && WSAGetLastError() == WSAEWOULDBLOCK)
            {
                fd_set Write;
                struct timeval Timeout = { WAIT_SECONDS, 0 };

                FD_ZERO(&Write);
                FD_SET(Sender, &Write);
                if (select(0, NULL, &Write, NULL, &Timeout) != 1)
                {
                    Failed = 1;
                    break;
                }
                continue;
            }
            Failed = 1;
            break;
        }
        Sent += Result;
    }
    ok(!Failed && Sent == Total, "the sender stopped at %I64u of %I64u bytes, error %d\n", Sent, Total, WSAGetLastError());

    /* The last send returned: close at once */
    closesocket(Sender);

    Wait = WaitForSingleObject(Thread, (WAIT_SECONDS + 10) * 1000);
    ok(Wait == WAIT_OBJECT_0, "the peer did not finish: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
    {
        closesocket(Peer.Socket);
        WaitForSingleObject(Thread, 10000);
    }
    CloseHandle(Thread);

    ok(Peer.Mismatch == MAXULONGLONG, "%s: byte %I64u is not what was sent\n", Row, Peer.Mismatch);
    if (Unread && !Peer.Ended)
    {
        /* A reset is what the unread byte gives: nothing more is asked of the stream */
        ok(Peer.Error == WSAECONNRESET || Peer.Error == WSAECONNABORTED, "%s: the peer ended with error %d\n", Row, Peer.Error);
    }
    else
    {
        ok(Peer.Ended == 1, "%s: the stream did not end in order after %I64u bytes, error %d\n", Row, Peer.Received, Peer.Error);
        ok(Peer.Received == Total, "%s: the peer got %I64u of %I64u bytes\n", Row, Peer.Received, Total);
    }
    closesocket(Peer.Socket);
}

/* The peer does not read at all while the sender sends until its non-blocking send fails (window, transport queue and
 * the peer's buffers are full), closes at once, and only then does the peer read: everything that was accepted is there */
static void RunFill(void)
{
    static UCHAR Piece[PIECE];
    struct sockaddr_in Address;
    SOCKET Listener = Listen(&Address), Sender;
    PEER Peer;
    HANDLE Thread;
    ULONGLONG Sent = 0;
    u_long On = 1;
    int Result, Failed = 0;
    DWORD Wait;

    ZeroMemory(&Peer, sizeof(Peer));
    Sender = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(connect(Sender, (struct sockaddr *)&Address, sizeof(Address)) == 0, "connect failed: %d\n", WSAGetLastError());
    Peer.Socket = accept(Listener, NULL, NULL);
    ok(Peer.Socket != INVALID_SOCKET, "accept failed: %d\n", WSAGetLastError());
    closesocket(Listener);
    ioctlsocket(Sender, FIONBIO, &On);

    while (Sent < 16ULL * 1024 * 1024)
    {
        UINT i;

        for (i = 0; i < PIECE; i++)
            Piece[i] = PatternByte(Sent + i);
        Result = send(Sender, (char *)Piece, PIECE, 0);
        if (Result == SOCKET_ERROR)
        {
            Failed = WSAGetLastError() != WSAEWOULDBLOCK;
            break;
        }
        Sent += Result;
    }
    ok(!Failed && Sent != 0 && Sent < 16ULL * 1024 * 1024, "the send ended after %I64u bytes, error %d\n", Sent, WSAGetLastError());

    closesocket(Sender);

    Thread = CreateThread(NULL, 0, PeerThread, &Peer, 0, NULL);
    Wait = WaitForSingleObject(Thread, (WAIT_SECONDS + 10) * 1000);
    ok(Wait == WAIT_OBJECT_0, "the peer did not finish: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
    {
        closesocket(Peer.Socket);
        WaitForSingleObject(Thread, 10000);
    }
    CloseHandle(Thread);

    ok(Peer.Mismatch == MAXULONGLONG, "filled window: byte %I64u is not what was sent\n", Peer.Mismatch);
    ok(Peer.Ended == 1, "filled window: the stream did not end in order after %I64u bytes, error %d\n", Peer.Received, Peer.Error);
    ok(Peer.Received == Sent, "filled window: the peer got %I64u of %I64u bytes\n", Peer.Received, Sent);
    closesocket(Peer.Socket);
}

#define CHILD_PIECE 65536

/* The sending process of RunChild: connects to the parent, sends the pattern with overlapped WSASend calls (each one
 * waited for), and closes at once. The parent passes the address, the port and the size in the environment */
static DWORD WINAPI ChildSender(LPVOID Unused)
{
    static UCHAR Piece[CHILD_PIECE];
    char Text[32];
    WSADATA WsaData;
    struct sockaddr_in Address;
    SOCKET Sender;
    ULONGLONG Total, Sent = 0;
    int Failed = 0;

    GetEnvironmentVariableA("CAS_ADDR", Text, sizeof(Text));
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = inet_addr(Text);
    GetEnvironmentVariableA("CAS_PORT", Text, sizeof(Text));
    Address.sin_port = htons((USHORT)atoi(Text));
    GetEnvironmentVariableA("CAS_TOTAL", Text, sizeof(Text));
    Total = _atoi64(Text);

    ok(WSAStartup(MAKEWORD(2, 2), &WsaData) == 0, "WSAStartup failed\n");
    Sender = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(connect(Sender, (struct sockaddr *)&Address, sizeof(Address)) == 0, "connect failed: %d\n", WSAGetLastError());
    /* The first 32 bytes go out with a plain send, the rest with overlapped sends */
    {
        UCHAR Head[32];
        UINT j;

        for (j = 0; j < sizeof(Head); j++)
            Head[j] = PatternByte(j);
        ok(send(Sender, (char *)Head, sizeof(Head), 0) == sizeof(Head), "send failed: %d\n", WSAGetLastError());
        Sent = sizeof(Head);
    }
    while (Sent < Total && !Failed)
    {
        WSAOVERLAPPED Over;
        WSABUF Buf;
        DWORD Done = 0, Flags = 0, Want = (DWORD)min((ULONGLONG)CHILD_PIECE, Total - Sent), i;

        for (i = 0; i < Want; i++)
            Piece[i] = PatternByte(Sent + i);
        Buf.len = Want;
        Buf.buf = (char *)Piece;
        ZeroMemory(&Over, sizeof(Over));
        Over.hEvent = WSACreateEvent();
        if (WSASend(Sender, &Buf, 1, &Done, 0, &Over, NULL) == SOCKET_ERROR)
        {
            if (WSAGetLastError() != WSA_IO_PENDING ||
                WSAWaitForMultipleEvents(1, &Over.hEvent, TRUE, WAIT_SECONDS * 1000, FALSE) != WSA_WAIT_EVENT_0 ||
                !WSAGetOverlappedResult(Sender, &Over, &Done, FALSE, &Flags))
                Failed = 1;
        }
        WSACloseEvent(Over.hEvent);
        Sent += Done;
        if (!Done)
            Failed = 1;
    }
    ok(!Failed && Sent == Total, "the sending process stopped at %I64u of %I64u bytes, error %d\n", Sent, Total, WSAGetLastError());

    /* The last send returned: close at once and leave */
    closesocket(Sender);
    return 0;
}

START_TEST(closeaftersendchild)
{
    char Text[32];
    HANDLE Thread;

    if (!GetEnvironmentVariableA("CAS_ADDR", Text, sizeof(Text)))
        return;
    /* the sending thread ends right after its close, and so does the process */
    Thread = CreateThread(NULL, 0, ChildSender, NULL, 0, NULL);
    WaitForSingleObject(Thread, 60000);
    CloseHandle(Thread);
}

/* The sender is another process that sends overlapped and closes at once; this process is the peer and reads the tail
 * slowly. Addr is the address the sender connects to (loopback or the machine's own) */
static void RunChild(ULONGLONG Total, ULONG Addr)
{
    struct sockaddr_in Address;
    SOCKET Listener = ListenOn(&Address, Addr);
    PEER Peer;
    HANDLE Thread;
    STARTUPINFOW Si;
    PROCESS_INFORMATION Pi;
    WCHAR Image[MAX_PATH], Command[MAX_PATH + 32];
    char Text[32];
    DWORD Wait, ExitCode = 1, Started = GetTickCount();
    char Row[100];

    sprintf(Row, "%I64u bytes, sent by another process with overlapped sends, peer reads slowly, %s", Total,
            Addr == htonl(INADDR_LOOPBACK) ? "loopback" : "own address");
    ZeroMemory(&Peer, sizeof(Peer));
    Peer.StallAt = 1;           /* from the second read on: 4 KB every 10 ms, as a slow reader */
    Peer.StallStep = 4096;
    Peer.PlainRecv = TRUE;
    Peer.StallSleep = 10;

    sprintf(Text, "%s", inet_ntoa(Address.sin_addr));
    SetEnvironmentVariableA("CAS_ADDR", Text);
    sprintf(Text, "%u", ntohs(Address.sin_port));
    SetEnvironmentVariableA("CAS_PORT", Text);
    sprintf(Text, "%I64u", Total);
    SetEnvironmentVariableA("CAS_TOTAL", Text);

    GetModuleFileNameW(NULL, Image, RTL_NUMBER_OF(Image));
    wsprintfW(Command, L"\"%s\" closeaftersendchild", Image);
    ZeroMemory(&Si, sizeof(Si));
    Si.cb = sizeof(Si);
    ok(CreateProcessW(NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi), "CreateProcess failed: %lu\n", GetLastError());
    SetEnvironmentVariableA("CAS_ADDR", NULL);

    Peer.Socket = accept(Listener, NULL, NULL);
    ok(Peer.Socket != INVALID_SOCKET, "accept failed: %d\n", WSAGetLastError());
    closesocket(Listener);
    Thread = CreateThread(NULL, 0, PeerThread, &Peer, 0, NULL);
    Wait = WaitForSingleObject(Thread, (WAIT_SECONDS + 10) * 1000);
    ok(Wait == WAIT_OBJECT_0, "the peer did not finish: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
    {
        closesocket(Peer.Socket);
        WaitForSingleObject(Thread, 10000);
    }
    CloseHandle(Thread);
    WaitForSingleObject(Pi.hProcess, 30000);
    GetExitCodeProcess(Pi.hProcess, &ExitCode);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);

    ok(Peer.Mismatch == MAXULONGLONG, "%s: byte %I64u is not what was sent\n", Row, Peer.Mismatch);
    ok(Peer.Ended == 1, "%s: the stream did not end in order after %I64u bytes, error %d\n", Row, Peer.Received, Peer.Error);
    ok(Peer.Received == Total, "%s: the peer got %I64u of %I64u bytes\n", Row, Peer.Received, Total);
    closesocket(Peer.Socket);
    trace("%s: %lu ms\n", Row, GetTickCount() - Started);
}

START_TEST(closeaftersend)
{
    WSADATA WsaData;
    static const ULONGLONG Sizes[] = { 1ULL * 1024 * 1024, 8ULL * 1024 * 1024, 64ULL * 1024 * 1024 };
    UINT i;
    ULONG Own;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }

    for (i = 0; i < ARRAYSIZE(Sizes); i++)
    {
        RunOne(Sizes[i], FALSE, FALSE, FALSE);
        RunOne(Sizes[i], TRUE, FALSE, FALSE);
        RunOne(Sizes[i], FALSE, FALSE, TRUE);
        RunOne(Sizes[i], TRUE, FALSE, TRUE);
    }
    RunFill();
    RunOne(1024 * 1024, FALSE, TRUE, FALSE);
    RunOne(1024 * 1024, TRUE, TRUE, FALSE);

    /* The sender is another process (every loss seen so far needed that): loopback, then the machine's own address */
    RunChild(256 * 1024, htonl(INADDR_LOOPBACK));
    Own = OwnAddress();
    if (Own)
        RunChild(256 * 1024, Own);
    else
        skip("no address other than loopback\n");

    WSACleanup();
}
