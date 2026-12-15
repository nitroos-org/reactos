/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Many loopback connections whose owners do not read for a while lose no data and are not reset
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A reader that does not read for 22 seconds (longer than the 19 seconds after which the TCP/IP driver gives up on
 * data its peer does not acknowledge) must not make its connection fail: the peer fills the window it was given,
 * waits at a zero window, and goes on when the reader reads. The receive memory is bounded by a limit of the driver
 * (a share of the memory), and the data of a connection that was announced a window must not be dropped below that
 * limit: here every connection has a sender that sends PAUSED_BYTES and a reader that sleeps and then reads, as many
 * connections as it takes to pass the limit's eighth on a machine of the size this runs on (6 for every GB of memory
 * and 10 more, at most 60: a window that a reader fills is about 2 MB, and the eighth is about 12 MB for every GB).
 * Every reader must then receive PAUSED_NEEDED bytes (3 of the 4 MB, more than the 2 MB a window holds), in order,
 * and none may be reset. The last part of what a non-blocking sender queued is not asked for: a send that returned
 * but whose data stays in the sockets layer when the window opens again is another defect (it happens with the
 * driver's old receive limits too), and what this tests is that a paused reader's connection goes on.
 */

#include "ws2_32.h"

#define PAUSED_BYTES        (4 * 1024 * 1024)
#define PAUSED_NEEDED       (3 * 1024 * 1024)
#define PAUSED_PAUSE_MS     22000
/* A run that fails ends this long after the readers started to read (a reader that was reset does not wait) */
#define PAUSED_GRACE_MS     25000
#define PAUSED_SENDWAIT_S   30
#define PAUSED_MAX          60
#define PAUSED_CHUNK        65536

typedef struct _PAUSED_PAIR
{
    SOCKET Sender;
    SOCKET Reader;
    HANDLE SendThread;
    HANDLE ReadThread;
    ULONG Index;
    ULONG Sent;
    ULONG Got;
    ULONG Bad;
    INT SendError;
    INT ReadError;
    BOOLEAN ReadEnd;
} PAUSED_PAIR;

static PAUSED_PAIR g_Pairs[PAUSED_MAX];

static
UCHAR
PausedByte(ULONG Pair, ULONG Offset)
{
    return (UCHAR)((Offset * 13 + (Offset >> 10) + Pair * 31) & 0xFF);
}

static
DWORD
WINAPI
PausedSender(PVOID Context)
{
    PAUSED_PAIR *Pair = Context;
    PUCHAR Buffer = HeapAlloc(GetProcessHeap(), 0, PAUSED_CHUNK);
    ULONG Chunk, k;
    u_long NonBlocking = 1;
    INT Result;

    if (!Buffer)
        return 1;
    /* A sender that does not block: it sends while the stack takes data and waits for room when it does not (a
       blocking send is held back inside the sockets layer and does not show this) */
    ioctlsocket(Pair->Sender, FIONBIO, &NonBlocking);
    while (Pair->Sent < PAUSED_BYTES)
    {
        Chunk = min(PAUSED_CHUNK, PAUSED_BYTES - Pair->Sent);
        for (k = 0; k < Chunk; k++)
            Buffer[k] = PausedByte(Pair->Index, Pair->Sent + k);
        Result = send(Pair->Sender, (PCHAR)Buffer, (INT)Chunk, 0);
        if (Result > 0)
        {
            Pair->Sent += Result;
            continue;
        }
        if (Result == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)
        {
            fd_set Writable;
            struct timeval Tv = { PAUSED_SENDWAIT_S, 0 };

            FD_ZERO(&Writable);
            FD_SET(Pair->Sender, &Writable);
            Result = select(0, NULL, &Writable, NULL, &Tv);
            if (Result > 0)
            {
                /* The sockets layer reports a socket writable more often than a send takes data: do not spin */
                Sleep(10);
                continue;
            }
            Pair->SendError = (Result == 0) ? -1 : WSAGetLastError();
            break;
        }
        Pair->SendError = WSAGetLastError();
        break;
    }
    /* The sender stays open until the readers are done: whether data that is queued when a socket is closed or shut
       down arrives is not what this tests */
    HeapFree(GetProcessHeap(), 0, Buffer);
    return 0;
}

static
DWORD
WINAPI
PausedReader(PVOID Context)
{
    PAUSED_PAIR *Pair = Context;
    PUCHAR Buffer = HeapAlloc(GetProcessHeap(), 0, PAUSED_CHUNK);
    ULONG k;
    INT Result;

    if (!Buffer)
        return 1;
    /* Not reading: the queue of the connection fills up to its window, and the sender waits */
    Sleep(PAUSED_PAUSE_MS);
    while (Pair->Got < PAUSED_NEEDED)
    {
        Result = recv(Pair->Reader, (PCHAR)Buffer, PAUSED_CHUNK, 0);
        if (Result == 0)
            break;
        if (Result < 0)
        {
            Pair->ReadError = WSAGetLastError();
            break;
        }
        for (k = 0; k < (ULONG)Result; k++)
        {
            if (Buffer[k] != PausedByte(Pair->Index, Pair->Got + k))
                Pair->Bad++;
        }
        Pair->Got += Result;
    }
    Pair->ReadEnd = (Pair->Got >= PAUSED_NEEDED);
    HeapFree(GetProcessHeap(), 0, Buffer);
    return 0;
}

START_TEST(pausedreaders)
{
    WSADATA Wsa;
    MEMORYSTATUSEX Memory;
    SOCKET Listener;
    SOCKADDR_IN Address;
    INT Length = sizeof(Address);
    HANDLE Threads[PAUSED_MAX];
    ULONG Count, Gb, Waiting = 0, i, Full = 0, Reset = 0, Short = 0, Failed = 0, Start;
    DWORD Wait;

    ok(WSAStartup(MAKEWORD(2, 2), &Wsa) == 0, "WSAStartup failed\n");

    Memory.dwLength = sizeof(Memory);
    Gb = GlobalMemoryStatusEx(&Memory) ? (ULONG)((Memory.ullTotalPhys + (1ULL << 29)) >> 30) : 2;
    Count = min(6 * max(Gb, 1UL) + 10, PAUSED_MAX);

    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(Listener != INVALID_SOCKET, "socket failed %d\n", WSAGetLastError());
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok(bind(Listener, (PSOCKADDR)&Address, sizeof(Address)) == 0, "bind failed %d\n", WSAGetLastError());
    ok(getsockname(Listener, (PSOCKADDR)&Address, &Length) == 0, "getsockname failed %d\n", WSAGetLastError());
    ok(listen(Listener, SOMAXCONN) == 0, "listen failed %d\n", WSAGetLastError());

    for (i = 0; i < PAUSED_MAX; i++)
        g_Pairs[i].Sender = g_Pairs[i].Reader = INVALID_SOCKET;

    for (i = 0; i < Count; i++)
    {
        g_Pairs[i].Index = i;
        g_Pairs[i].Sender = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (g_Pairs[i].Sender == INVALID_SOCKET ||
            connect(g_Pairs[i].Sender, (PSOCKADDR)&Address, sizeof(Address)) != 0)
        {
            ok(0, "connection %lu: connect failed %d\n", i, WSAGetLastError());
            Count = i;
            break;
        }
        g_Pairs[i].Reader = accept(Listener, NULL, NULL);
        if (g_Pairs[i].Reader == INVALID_SOCKET)
        {
            ok(0, "connection %lu: accept failed %d\n", i, WSAGetLastError());
            Count = i;
            break;
        }
    }
    ok(Count > 0, "no connection\n");
    trace("%lu connections of %u bytes, readers sleep %u ms\n", Count, PAUSED_BYTES, PAUSED_PAUSE_MS);

    Start = GetTickCount();
    for (i = 0; i < Count; i++)
    {
        g_Pairs[i].ReadThread = CreateThread(NULL, 0, PausedReader, &g_Pairs[i], 0, NULL);
        g_Pairs[i].SendThread = CreateThread(NULL, 0, PausedSender, &g_Pairs[i], CREATE_SUSPENDED, NULL);
        ok(g_Pairs[i].ReadThread && g_Pairs[i].SendThread, "CreateThread failed %lu\n", GetLastError());
        if (g_Pairs[i].ReadThread)
            Threads[Waiting++] = g_Pairs[i].ReadThread;
    }

    /* All senders at once: the windows of connections that fill together grow together */
    for (i = 0; i < Count; i++)
    {
        if (g_Pairs[i].SendThread)
            ResumeThread(g_Pairs[i].SendThread);
    }

    /* The readers end when they have read to the end of the stream, or on an error */
    Wait = WaitForMultipleObjects(Waiting, Threads, TRUE, PAUSED_PAUSE_MS + PAUSED_GRACE_MS);
    ok(Wait == WAIT_OBJECT_0, "the readers did not all end %lu ms after they started reading: %lu\n",
       (ULONG)PAUSED_GRACE_MS, Wait);

    /* A thread that is stuck in a call is ended by closing its socket */
    for (i = 0; i < Count; i++)
    {
        if (g_Pairs[i].Sender != INVALID_SOCKET)
            closesocket(g_Pairs[i].Sender);
        if (g_Pairs[i].Reader != INVALID_SOCKET)
            closesocket(g_Pairs[i].Reader);
    }
    for (i = 0; i < Count; i++)
    {
        if (g_Pairs[i].SendThread)
            WaitForSingleObject(g_Pairs[i].SendThread, 10000);
        if (g_Pairs[i].ReadThread)
            WaitForSingleObject(g_Pairs[i].ReadThread, 10000);
    }

    for (i = 0; i < Count; i++)
    {
        BOOLEAN Whole = g_Pairs[i].ReadEnd && !g_Pairs[i].Bad;

        if (Whole)
            Full++;
        else if (g_Pairs[i].ReadError)
            Reset++;
        else
            Short++;
        if (!Whole && Failed++ < 8)
            trace("connection %lu: sent %lu, read %lu of %u needed, %lu bytes differ, send error %d, read error %d, end %d\n",
                  i, g_Pairs[i].Sent, g_Pairs[i].Got, PAUSED_NEEDED, g_Pairs[i].Bad, g_Pairs[i].SendError,
                  g_Pairs[i].ReadError, g_Pairs[i].ReadEnd);
    }
    trace("%lu of %lu connections whole, %lu with a read error, %lu short, %lu ms\n", Full, Count, Reset, Short,
          GetTickCount() - Start);
    ok(Full == Count, "%lu of %lu connections lost data or were reset (%lu by a read error)\n", Count - Full, Count,
       Reset);

    closesocket(Listener);
    WSACleanup();
}
