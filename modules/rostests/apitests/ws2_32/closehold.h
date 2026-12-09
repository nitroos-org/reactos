/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     Helpers of the tests of a stream socket that is closed while its send window is filled: the number of
 *              file objects and the pool in use by the socket driver, which a closed socket gives back once the
 *              transport has taken (or lost) what the window held
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _CLOSEHOLD_H
#define _CLOSEHOLD_H

#include "ws2_32.h"

#define HOLD_PIECE 16384

#include <ndk/obtypes.h>
#include <ndk/extypes.h>

typedef LONG (NTAPI *HOLD_QUERYOBJECT)(HANDLE, ULONG, PVOID, ULONG, PULONG);
typedef LONG (NTAPI *HOLD_QUERYSYSTEM)(ULONG, PVOID, ULONG, PULONG);

/* The number of file objects in the system, or -1 */
static __inline LONG HoldFileObjects(void)
{
    static HOLD_QUERYOBJECT QueryObject;
    PUCHAR Buffer = NULL;
    ULONG Size = 65536, Needed, Count, i;
    LONG Result = -1, Status;
    PUCHAR Entry;

    if (!QueryObject)
        QueryObject = (HOLD_QUERYOBJECT)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryObject");
    if (!QueryObject)
        return -1;

    for (;;)
    {
        Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Buffer)
            return -1;
        Status = QueryObject(NULL, 3 /* ObjectTypesInformation */, Buffer, Size, &Needed);
        if (Status >= 0)
            break;
        HeapFree(GetProcessHeap(), 0, Buffer);
        Buffer = NULL;
        if (Needed <= Size)
            return -1;
        Size = Needed + 4096;
    }

    Count = *(ULONG *)Buffer;
    Entry = Buffer + ALIGN_UP_BY(sizeof(ULONG), sizeof(ULONG_PTR));
    for (i = 0; i < Count; i++)
    {
        POBJECT_TYPE_INFORMATION Info = (POBJECT_TYPE_INFORMATION)Entry;
        PWCHAR Name = (PWCHAR)(Info + 1);

        if (Info->TypeName.Length == 4 * sizeof(WCHAR) && !_wcsnicmp(Name, L"File", 4))
            Result = Info->TotalNumberOfObjects;

        /* the name follows the entry, then the next entry at a pointer boundary */
        Entry += ALIGN_UP_BY(sizeof(OBJECT_TYPE_INFORMATION) + Info->TypeName.MaximumLength, sizeof(ULONG_PTR));
    }

    HeapFree(GetProcessHeap(), 0, Buffer);
    return Result;
}

/* The bytes in use by the pool tags of the socket driver ("Af??"), paged and non-paged, or -1; with Print the
 * tags that hold anything go to the output */
static __inline LONGLONG HoldAfdPool(BOOL Print)
{
    static HOLD_QUERYSYSTEM QuerySystem;
    PUCHAR Buffer = NULL;
    ULONG Size = 1 << 20, Needed = 0, Count, i;
    LONG Status;
    LONGLONG Total = 0;
    PSYSTEM_POOLTAG Tag;

    if (!QuerySystem)
        QuerySystem = (HOLD_QUERYSYSTEM)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySystemInformation");
    if (!QuerySystem)
        return -1;

    for (;;)
    {
        Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Buffer)
            return -1;
        Status = QuerySystem(22 /* SystemPoolTagInformation */, Buffer, Size, &Needed);
        if (Status >= 0)
            break;
        HeapFree(GetProcessHeap(), 0, Buffer);
        Buffer = NULL;
        if (Needed <= Size)
            return -1;
        Size = Needed + 65536;
    }

    Count = *(ULONG *)Buffer;
    Tag = (PSYSTEM_POOLTAG)(Buffer + ALIGN_UP_BY(sizeof(ULONG), sizeof(ULONG_PTR)));
    for (i = 0; i < Count; i++, Tag++)
    {
        if (Tag->Tag[0] == 'A' && Tag->Tag[1] == 'f')
        {
            Total += Tag->PagedUsed + Tag->NonPagedUsed;
            if (Print && (Tag->PagedUsed || Tag->NonPagedUsed))
                printf("  pool %c%c%c%c paged %lu nonpaged %lu\n", Tag->Tag[0], Tag->Tag[1], Tag->Tag[2],
                       Tag->Tag[3], (ULONG)Tag->PagedUsed, (ULONG)Tag->NonPagedUsed);
        }
    }

    HeapFree(GetProcessHeap(), 0, Buffer);
    return Total;
}

/* The socket control blocks of the socket driver that are alive (allocations minus frees of its pool tag "Affc"), or -1 */
static __inline LONG HoldLiveSockets(void)
{
    static HOLD_QUERYSYSTEM QuerySystem;
    PUCHAR Buffer;
    ULONG Size = 1 << 20, Needed = 0, Count, i;
    LONG Result = -1;
    PSYSTEM_POOLTAG Tag;

    if (!QuerySystem)
        QuerySystem = (HOLD_QUERYSYSTEM)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySystemInformation");
    Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!QuerySystem || !Buffer || QuerySystem(22, Buffer, Size, &Needed) < 0)
    {
        HeapFree(GetProcessHeap(), 0, Buffer);
        return -1;
    }
    Count = *(ULONG *)Buffer;
    Tag = (PSYSTEM_POOLTAG)(Buffer + ALIGN_UP_BY(sizeof(ULONG), sizeof(ULONG_PTR)));
    for (i = 0; i < Count; i++, Tag++)
    {
        if (Tag->Tag[0] == 'A' && Tag->Tag[1] == 'f' && Tag->Tag[2] == 'f' && Tag->Tag[3] == 'c')
            Result = (LONG)(Tag->PagedAllocs - Tag->PagedFrees) + (LONG)(Tag->NonPagedAllocs - Tag->NonPagedFrees);
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
    return Result;
}

/* set by the test before its first row */
static LONG HoldLiveBase;

/* Polls until the number of file objects is back at (or below) Baseline; returns the milliseconds it took, or -1 */
static __inline LONG HoldWaitFileObjects(LONG Baseline, ULONG TimeoutMs)
{
    ULONG Start = GetTickCount();

    for (;;)
    {
        LONG Now = HoldFileObjects();

        if (Now >= 0 && Now <= Baseline && HoldLiveSockets() <= HoldLiveBase)
            return (LONG)(GetTickCount() - Start);
        if (GetTickCount() - Start >= TimeoutMs)
            return -1;
        Sleep(50);
    }
}

/* Waits until the number of file objects and of socket blocks has not changed for 3 s (at most 40 s): a system that has
 * just started opens files and sockets of its own for a while, which a baseline taken early would count as leaks */
static __inline void HoldQuiet(void)
{
    ULONG Start = GetTickCount(), Stable = 0;
    LONG Files = HoldFileObjects(), Live = HoldLiveSockets();

    while (Stable < 3 && GetTickCount() - Start < 40000)
    {
        LONG NewFiles, NewLive;

        Sleep(1000);
        NewFiles = HoldFileObjects();
        NewLive = HoldLiveSockets();
        if (NewFiles == Files && NewLive == Live)
            Stable++;
        else
            Stable = 0;
        Files = NewFiles;
        Live = NewLive;
    }
}

static __inline UCHAR HoldPattern(ULONGLONG Offset)
{
    return (UCHAR)((Offset * 131u) ^ (Offset >> 9) ^ (Offset >> 17));
}

/* A connected pair on the loopback address: Sender is the connecting end, Peer the accepted one */
static __inline BOOL HoldPair(SOCKET *Sender, SOCKET *Peer)
{
    struct sockaddr_in Address;
    int Length = sizeof(Address);
    SOCKET Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    *Sender = *Peer = INVALID_SOCKET;
    if (bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) != 0 ||
        listen(Listener, 1) != 0 ||
        getsockname(Listener, (struct sockaddr *)&Address, &Length) != 0)
    {
        closesocket(Listener);
        return FALSE;
    }
    *Sender = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (connect(*Sender, (struct sockaddr *)&Address, sizeof(Address)) != 0)
    {
        closesocket(*Sender);
        closesocket(Listener);
        return FALSE;
    }
    *Peer = accept(Listener, NULL, NULL);
    closesocket(Listener);
    return *Peer != INVALID_SOCKET;
}

/* Sends the pattern through a non-blocking Sender until it would block (the peer reads nothing); returns the bytes
 * accepted, then the socket is blocking again */
static __inline ULONGLONG HoldFill(SOCKET Sender)
{
    static UCHAR Piece[HOLD_PIECE];
    ULONGLONG Sent = 0;
    u_long On = 1, Off = 0;

    ioctlsocket(Sender, FIONBIO, &On);
    while (Sent < 16ULL * 1024 * 1024)
    {
        UINT i;
        int Result;

        for (i = 0; i < HOLD_PIECE; i++)
            Piece[i] = HoldPattern(Sent + i);
        Result = send(Sender, (char *)Piece, HOLD_PIECE, 0);
        if (Result == SOCKET_ERROR)
            break;
        Sent += Result;
    }
    ioctlsocket(Sender, FIONBIO, &Off);
    return Sent;
}

/* Reads everything the peer is sent until the end of the stream, an error or Seconds without data; checks it against
 * the pattern. Returns the bytes; *Ended is 1 for the orderly end, *Error the failure otherwise (0 for a timeout) */
static __inline ULONGLONG HoldDrain(SOCKET Peer, ULONG Seconds, int *Ended, int *Error, ULONGLONG *Mismatch)
{
    static UCHAR Buffer[65536];
    ULONGLONG Offset = 0;

    *Ended = 0;
    *Error = 0;
    *Mismatch = (ULONGLONG)-1;
    for (;;)
    {
        fd_set Read;
        struct timeval Timeout;
        int Result, i;

        FD_ZERO(&Read);
        FD_SET(Peer, &Read);
        Timeout.tv_sec = Seconds;
        Timeout.tv_usec = 0;
        Result = select(0, &Read, NULL, NULL, &Timeout);
        if (Result <= 0)
        {
            *Error = Result == 0 ? 0 : WSAGetLastError();
            break;
        }
        Result = recv(Peer, (char *)Buffer, sizeof(Buffer), 0);
        if (Result == 0)
        {
            *Ended = 1;
            break;
        }
        if (Result < 0)
        {
            *Error = WSAGetLastError();
            break;
        }
        for (i = 0; i < Result && *Mismatch == (ULONGLONG)-1; i++)
        {
            if (Buffer[i] != HoldPattern(Offset + i))
                *Mismatch = Offset + i;
        }
        Offset += Result;
    }
    return Offset;
}

#endif
