/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Data a TCP connection's owner has not read costs nonpaged pool in proportion to its bytes, not to
 *              the number of segments it came in
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A peer that sends one-byte segments to an owner that does not read made every byte cost a segment of pool (about
 * 170 bytes besides the byte): the pool filled through one connection while its window never looked full. Here a
 * loopback sender sends RCVMEM_BYTES one byte at a time (TCP_NODELAY) to an accepted socket whose owner does not read;
 * the nonpaged pool of the TCP/IP driver's receive allocations (pool tags 'lwIP' and 'lwQu') may grow by a few times
 * those bytes, not by a hundred times them. Then the owner reads everything, which must arrive whole and in order, and
 * the pool comes back once the connection is closed.
 */

#include "ws2_32.h"

#define RCVMEM_BYTES        (96 * 1024)
#define RCVMEM_LIMIT        (4 * RCVMEM_BYTES + 1024 * 1024)
#define RCVMEM_SETTLE       (2 * 1024 * 1024)
#define SystemPoolTagInformationClass 22

typedef LONG (WINAPI *PNT_QUERY_SYSTEM_INFORMATION)(ULONG, PVOID, ULONG, PULONG);

typedef struct _RCVMEM_TAG_ENTRY
{
    ULONG TagUlong;
    ULONG PagedAllocs;
    ULONG PagedFrees;
    SIZE_T PagedUsed;
    ULONG NonPagedAllocs;
    ULONG NonPagedFrees;
    SIZE_T NonPagedUsed;
} RCVMEM_TAG_ENTRY;

static
UCHAR
RcvMemByte(ULONG Offset)
{
    return (UCHAR)((Offset * 7 + (Offset >> 9)) & 0xFF);
}

/* Nonpaged bytes of the pool tags of TCP/IP's lwIP allocations and receive queue entries, -1 if not reported */
static
LONGLONG
RcvMemPool(void)
{
    static PNT_QUERY_SYSTEM_INFORMATION pNtQuerySystemInformation;
    ULONG Size = 256 * 1024, Returned = 0, Count, i;
    LONGLONG Bytes = 0;
    PUCHAR Buffer;
    LONG Status;

    if (!pNtQuerySystemInformation)
        pNtQuerySystemInformation = (PNT_QUERY_SYSTEM_INFORMATION)GetProcAddress(GetModuleHandleA("ntdll.dll"),
                                                                                 "NtQuerySystemInformation");
    if (!pNtQuerySystemInformation)
        return -1;

    for (;;)
    {
        Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Buffer)
            return -1;
        Status = pNtQuerySystemInformation(SystemPoolTagInformationClass, Buffer, Size, &Returned);
        if (Status != (LONG)0xC0000004 /* STATUS_INFO_LENGTH_MISMATCH */ || Size >= 16 * 1024 * 1024)
            break;
        HeapFree(GetProcessHeap(), 0, Buffer);
        Size *= 2;
    }
    if (Status < 0)
    {
        HeapFree(GetProcessHeap(), 0, Buffer);
        return -1;
    }

    Count = *(PULONG)Buffer;
    for (i = 0; i < Count; i++)
    {
        RCVMEM_TAG_ENTRY *Entry = (RCVMEM_TAG_ENTRY *)(Buffer + sizeof(SIZE_T) + i * sizeof(RCVMEM_TAG_ENTRY));

        if (Entry->TagUlong == 'PIwl' || Entry->TagUlong == 'uQwl')
            Bytes += Entry->NonPagedUsed;
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
    return Bytes;
}

START_TEST(rcvmemory)
{
    WSADATA Wsa;
    SOCKET Listener, Sender, Receiver;
    SOCKADDR_IN Address;
    INT Length = sizeof(Address), One = 1, Result;
    ULONG Sent = 0, Got = 0, Bad = 0, Timeout = 10000, Start, i;
    LONGLONG Pool0, Pool1, Pool2;
    static UCHAR Buffer[65536];

    ok(WSAStartup(MAKEWORD(2, 2), &Wsa) == 0, "WSAStartup failed\n");

    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(Listener != INVALID_SOCKET, "socket failed %d\n", WSAGetLastError());
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok(bind(Listener, (PSOCKADDR)&Address, sizeof(Address)) == 0, "bind failed %d\n", WSAGetLastError());
    ok(getsockname(Listener, (PSOCKADDR)&Address, &Length) == 0, "getsockname failed %d\n", WSAGetLastError());
    ok(listen(Listener, 1) == 0, "listen failed %d\n", WSAGetLastError());

    Sender = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(connect(Sender, (PSOCKADDR)&Address, sizeof(Address)) == 0, "connect failed %d\n", WSAGetLastError());
    Receiver = accept(Listener, NULL, NULL);
    ok(Receiver != INVALID_SOCKET, "accept failed %d\n", WSAGetLastError());
    if (Sender == INVALID_SOCKET || Receiver == INVALID_SOCKET)
        goto Cleanup;
    ok(setsockopt(Sender, IPPROTO_TCP, TCP_NODELAY, (PCHAR)&One, sizeof(One)) == 0, "TCP_NODELAY failed %d\n",
       WSAGetLastError());
    setsockopt(Sender, SOL_SOCKET, SO_SNDTIMEO, (PCHAR)&Timeout, sizeof(Timeout));
    setsockopt(Receiver, SOL_SOCKET, SO_RCVTIMEO, (PCHAR)&Timeout, sizeof(Timeout));

    Pool0 = RcvMemPool();
    ok(Pool0 >= 0, "the pool tags are not reported\n");

    /* One byte per send, nothing read: each send is a segment of its own */
    Start = GetTickCount();
    for (Sent = 0; Sent < RCVMEM_BYTES; Sent++)
    {
        UCHAR Byte = RcvMemByte(Sent);

        if (send(Sender, (PCHAR)&Byte, 1, 0) != 1)
        {
            ok(0, "send %lu failed %d\n", Sent, WSAGetLastError());
            break;
        }
    }
    /* Let the last segments arrive */
    Sleep(500);
    Pool1 = RcvMemPool();
    trace("%lu one-byte sends in %lu ms; receive pool %I64d -> %I64d (+%I64d)\n", Sent, GetTickCount() - Start, Pool0,
          Pool1, Pool1 - Pool0);
    ok(Pool0 < 0 || Pool1 - Pool0 <= RCVMEM_LIMIT, "%lu unread bytes in one-byte segments took %I64d bytes of pool\n",
       Sent, Pool1 - Pool0);

    /* Everything arrives, whole and in order */
    while (Got < Sent)
    {
        Result = recv(Receiver, (PCHAR)Buffer, (INT)min(sizeof(Buffer), Sent - Got), 0);
        if (Result <= 0)
        {
            ok(0, "recv failed after %lu of %lu bytes: %d (error %d)\n", Got, Sent, Result, WSAGetLastError());
            break;
        }
        for (i = 0; i < (ULONG)Result; i++)
        {
            if (Buffer[i] != RcvMemByte(Got + i) && !Bad++)
                ok(0, "byte %lu differs\n", Got + i);
        }
        Got += Result;
    }
    ok(Got == Sent && Bad == 0, "%lu of %lu bytes read, %lu differ\n", Got, Sent, Bad);

Cleanup:
    if (Sender != INVALID_SOCKET)
        closesocket(Sender);
    if (Receiver != INVALID_SOCKET)
        closesocket(Receiver);
    closesocket(Listener);

    /* What the connection held is given back */
    Sleep(1000);
    Pool2 = RcvMemPool();
    ok(Pool0 < 0 || Pool2 - Pool0 <= RCVMEM_SETTLE, "the pool stayed %I64d bytes above where it started\n",
       Pool2 - Pool0);

    WSACleanup();
}
