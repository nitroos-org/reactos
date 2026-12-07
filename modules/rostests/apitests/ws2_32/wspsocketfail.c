/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A socket create that the provider refuses must leave the process heap intact: no block is freed
 *              twice and nothing is left allocated. The calls msafd.dll makes to HeapAlloc and HeapFree are
 *              counted through its import table (a free of a block that was freed before and not allocated again
 *              is a double free: this does not depend on what the heap does about it). The standard user is a
 *              token of this process with Administrators, LocalSystem, LocalService and NetworkService made
 *              deny-only, impersonated while the raw socket is asked for.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ws2_32.h"

#define RING            64
#define ITERATIONS      500
/* The creates of the first round may allocate what the process keeps (see WarmHandleTables) */
#define ROUND           100
/* Sockets held at once to reach every bucket of the handle table of ws2help (8 buckets of a workstation) */
#define WARM_SOCKETS    128
/* Averaged over ITERATIONS: below 1 byte per iteration */
#define MAX_GROWTH  ITERATIONS

static CRITICAL_SECTION HookLock;
static PVOID Freed[RING];
static ULONG FreedNext;
static LONG DoubleFrees;
static LONG Allocs;

typedef LPVOID (WINAPI *HEAPALLOC)(HANDLE, DWORD, SIZE_T);
typedef BOOL (WINAPI *HEAPFREE)(HANDLE, DWORD, LPVOID);
static HEAPALLOC RealAlloc;
static HEAPFREE RealFree;

static
VOID
NoteAlloc(PVOID Ptr)
{
    ULONG i;

    InterlockedIncrement(&Allocs);
    EnterCriticalSection(&HookLock);
    for (i = 0; i < RING; i++)
    {
        if (Freed[i] == Ptr)
            Freed[i] = NULL;
    }
    LeaveCriticalSection(&HookLock);
}

static
VOID
NoteFree(PVOID Ptr)
{
    ULONG i;

    if (!Ptr)
        return;
    EnterCriticalSection(&HookLock);
    for (i = 0; i < RING; i++)
    {
        if (Freed[i] == Ptr)
        {
            InterlockedIncrement(&DoubleFrees);
            break;
        }
    }
    Freed[FreedNext++ % RING] = Ptr;
    LeaveCriticalSection(&HookLock);
}

static
LPVOID
WINAPI
HookAlloc(HANDLE Heap, DWORD Flags, SIZE_T Bytes)
{
    PVOID Ptr = RealAlloc(Heap, Flags, Bytes);

    if (Ptr)
        NoteAlloc(Ptr);
    return Ptr;
}

static
BOOL
WINAPI
HookFree(HANDLE Heap, DWORD Flags, LPVOID Ptr)
{
    NoteFree(Ptr);
    return RealFree(Heap, Flags, Ptr);
}

/* Points the import of Name from kernel32.dll in Module to New; returns the old target (NULL: not imported) */
static
PVOID
HookImport(HMODULE Module, const char *Name, PVOID New)
{
    PIMAGE_DOS_HEADER Dos = (PIMAGE_DOS_HEADER)Module;
    PIMAGE_NT_HEADERS Nt = (PIMAGE_NT_HEADERS)((PUCHAR)Module + Dos->e_lfanew);
    PIMAGE_DATA_DIRECTORY Dir = &Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    PIMAGE_IMPORT_DESCRIPTOR Imp;

    if (!Dir->VirtualAddress)
        return NULL;
    for (Imp = (PIMAGE_IMPORT_DESCRIPTOR)((PUCHAR)Module + Dir->VirtualAddress); Imp->Name; Imp++)
    {
        PIMAGE_THUNK_DATA Names, Addrs;

        if (_stricmp((const char *)Module + Imp->Name, "kernel32.dll") != 0)
            continue;
        Names = (PIMAGE_THUNK_DATA)((PUCHAR)Module + (Imp->OriginalFirstThunk ? Imp->OriginalFirstThunk : Imp->FirstThunk));
        Addrs = (PIMAGE_THUNK_DATA)((PUCHAR)Module + Imp->FirstThunk);
        for (; Names->u1.AddressOfData; Names++, Addrs++)
        {
            PIMAGE_IMPORT_BY_NAME ByName;
            PVOID Old;
            DWORD Protect;

            if (IMAGE_SNAP_BY_ORDINAL(Names->u1.Ordinal))
                continue;
            ByName = (PIMAGE_IMPORT_BY_NAME)((PUCHAR)Module + Names->u1.AddressOfData);
            if (strcmp((const char *)ByName->Name, Name) != 0)
                continue;
            if (!VirtualProtect(&Addrs->u1.Function, sizeof(PVOID), PAGE_READWRITE, &Protect))
                return NULL;
            Old = (PVOID)Addrs->u1.Function;
            Addrs->u1.Function = (ULONG_PTR)New;
            VirtualProtect(&Addrs->u1.Function, sizeof(PVOID), Protect, &Protect);
            return Old;
        }
    }
    return NULL;
}

static
ULONGLONG
HeapBusyBytes(VOID)
{
    HANDLE Heaps[64];
    DWORD Count, i;
    ULONGLONG Bytes = 0;

    Count = GetProcessHeaps(_countof(Heaps), Heaps);
    if (Count > _countof(Heaps))
        Count = _countof(Heaps);
    for (i = 0; i < Count; i++)
    {
        PROCESS_HEAP_ENTRY Entry;

        Entry.lpData = NULL;
        if (!HeapLock(Heaps[i]))
            continue;
        while (HeapWalk(Heaps[i], &Entry))
        {
            if (Entry.wFlags & PROCESS_HEAP_ENTRY_BUSY)
                Bytes += Entry.cbData;
        }
        HeapUnlock(Heaps[i]);
    }
    return Bytes;
}

/* This process's token with the groups that may use any raw socket made deny-only, as an impersonation token */
static
HANDLE
StandardUserToken(VOID)
{
    static const ULONG Rids[][2] = { { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS },
                                     { SECURITY_LOCAL_SYSTEM_RID, 0 },
                                     { SECURITY_LOCAL_SERVICE_RID, 0 },
                                     { SECURITY_NETWORK_SERVICE_RID, 0 } };
    SID_IDENTIFIER_AUTHORITY Nt = {SECURITY_NT_AUTHORITY};
    SID_AND_ATTRIBUTES Disable[4];
    HANDLE Token = NULL, Restricted = NULL, Impersonation = NULL;
    ULONG i;

    for (i = 0; i < 4; i++)
    {
        Disable[i].Attributes = 0;
        if (!AllocateAndInitializeSid(&Nt, Rids[i][1] ? 2 : 1, Rids[i][0], Rids[i][1], 0, 0, 0, 0, 0, 0,
                                      &Disable[i].Sid))
            return NULL;
    }
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Token) &&
        CreateRestrictedToken(Token, 0, 4, Disable, 0, NULL, 0, NULL, &Restricted))
    {
        if (!DuplicateToken(Restricted, SecurityImpersonation, &Impersonation))
            Impersonation = NULL;
    }
    if (Restricted)
        CloseHandle(Restricted);
    if (Token)
        CloseHandle(Token);
    for (i = 0; i < 4; i++)
        FreeSid(Disable[i].Sid);
    return Impersonation;
}

typedef SOCKET (*CREATE)(VOID);

static
SOCKET
CreateRaw(VOID)
{
    return socket(AF_INET, SOCK_RAW, IPPROTO_UDP);
}

static
SOCKET
CreateMultipointRoot(VOID)
{
    /* A multipoint root of a stream protocol: the provider refuses it before it asks AFD */
    return WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_MULTIPOINT_C_ROOT | WSA_FLAG_OVERLAPPED);
}

static
SOCKET
CreateTcp(VOID)
{
    return socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
}

static
SOCKET
CreateMultipointDataRoot(VOID)
{
    /* The same refusal for a datagram socket and the data plane */
    return WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, NULL, 0, WSA_FLAG_MULTIPOINT_D_ROOT | WSA_FLAG_OVERLAPPED);
}

static
SOCKET
CreateIcmpRaw(VOID)
{
    /* The one raw protocol a standard user may open */
    return socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
}

static
SOCKET
CreateDuplicate(VOID)
{
    /* A socket made from the duplicate information of one of this process: the other branch of the create */
    WSAPROTOCOL_INFOW Info;
    SOCKET Source, s = INVALID_SOCKET;

    Source = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Source == INVALID_SOCKET)
        return INVALID_SOCKET;
    if (WSADuplicateSocketW(Source, GetCurrentProcessId(), &Info) == 0)
        s = WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, &Info, 0, 0);
    closesocket(Source);
    return s;
}

/* Handles that a failed create from duplicate information left open in this process (see CreateDuplicateRefused) */
static LONG LeakedHandles, TamperedCreates;

static
SOCKET
CreateDuplicateRefused(VOID)
{
    /*
     * A create from duplicate information that fails after the provider copied the shared state: the shared
     * state of the duplicate says an address family no provider has, so the helper lookup refuses it. The two
     * handles WSADuplicateSocket made for this process belong to the socket that was not created, so none of
     * them may stay open. The family is put back before the source is closed.
     */
    WSAPROTOCOL_INFOW Info;
    SOCKET Source, s = INVALID_SOCKET;
    DWORD Before = 0, After = 0;

    GetProcessHandleCount(GetCurrentProcess(), &Before);
    Source = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Source == INVALID_SOCKET)
        return INVALID_SOCKET;
    if (WSADuplicateSocketW(Source, GetCurrentProcessId(), &Info) == 0)
    {
        PINT View = MapViewOfFile(UlongToPtr(Info.dwServiceFlags3), FILE_MAP_ALL_ACCESS, 0, 0, 64);

        if (View)
        {
            /* State, then AddressFamily, SocketType, Protocol of the shared state: find the three */
            ULONG i;
            PINT Family = NULL;

            for (i = 0; i < 8; i++)
            {
                if (View[i] == AF_INET && View[i + 1] == SOCK_STREAM && View[i + 2] == IPPROTO_TCP)
                {
                    Family = &View[i];
                    break;
                }
            }
            if (Family)
            {
                *Family = 0x7e57;
                TamperedCreates++;
                s = WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, &Info, 0, 0);
                *Family = AF_INET;
            }
            UnmapViewOfFile(View);
        }
    }
    closesocket(Source);
    GetProcessHandleCount(GetCurrentProcess(), &After);
    if (After > Before)
        LeakedHandles += After - Before;
    return s;
}

/*
 * The handle table that ws2help keeps for the sockets of a process has a fixed number of buckets, and a bucket
 * allocates its hash table (and grows it when two handles of the bucket collide) the first time a socket handle
 * falls into it. Which bucket a handle falls into depends on the handle values the process happens to get, so
 * a bucket first used inside the measured window made the heap "grow" by one table, at random, about once in ten
 * runs. Holding many sockets at once gives them handle values in every bucket: the tables are all there, and the
 * measured creates, which hold at most two sockets at a time, reuse handle values that were seen here.
 */
static
VOID
WarmHandleTables(CREATE Create)
{
    SOCKET Held[WARM_SOCKETS];
    ULONG Count = 0, i;
    SOCKET s;

    for (i = 0; i < WARM_SOCKETS; i++)
    {
        s = Create();
        if (s != INVALID_SOCKET)
            Held[Count++] = s;
    }
    for (i = 0; i < Count; i++)
        closesocket(Held[i]);
}

/*
 * Makes the socket Iterations times; Expect says whether it must be created. The first calls are not counted (they
 * load the providers). Checks: no double free by msafd, msafd was reached, the heap did not grow.
 */
static
VOID
Row(const char *Name, CREATE Create, BOOL Expect, BOOL Standard)
{
    HANDLE Token = NULL;
    LONG DoublesBefore, AllocsBefore;
    ULONGLONG Before, After, AfterFirstRound = 0;
    LONGLONG Growth;
    ULONG i;
    int Error = 0, Wrong = 0;
    SOCKET s;

    if (Standard)
    {
        Token = StandardUserToken();
        ok(Token != NULL, "%s: no restricted token: %lu\n", Name, GetLastError());
        if (!Token || !SetThreadToken(NULL, Token))
        {
            skip("%s: cannot impersonate a standard user: %lu\n", Name, GetLastError());
            if (Token)
                CloseHandle(Token);
            return;
        }
    }

    for (i = 0; i < 20; i++)
    {
        s = Create();
        if (s != INVALID_SOCKET)
            closesocket(s);
    }
    WarmHandleTables(Create);

    DoublesBefore = DoubleFrees;
    AllocsBefore = Allocs;
    Before = HeapBusyBytes();
    for (i = 0; i < ITERATIONS; i++)
    {
        s = Create();
        if ((s != INVALID_SOCKET) != Expect)
        {
            Wrong++;
            Error = WSAGetLastError();
        }
        if (s != INVALID_SOCKET)
            closesocket(s);
        if (i + 1 == ROUND)
            AfterFirstRound = HeapBusyBytes();
    }
    After = HeapBusyBytes();

    if (Standard)
    {
        RevertToSelf();
        CloseHandle(Token);
    }

    Growth = (LONGLONG)After - (LONGLONG)Before;
    ok(Wrong == 0, "%s: %d of %d creates did not %s (last error %d)\n", Name, Wrong, ITERATIONS,
       Expect ? "succeed" : "fail", Error);
    ok(Allocs - AllocsBefore > 0, "%s: msafd made no allocation: the provider was not reached\n", Name);
    ok(DoubleFrees == DoublesBefore, "%s: msafd freed a block twice %ld times in %d creates\n", Name,
       DoubleFrees - DoublesBefore, ITERATIONS);
    ok(Growth < MAX_GROWTH, "%s: the heap grew by %I64d bytes in %d creates\n", Name, Growth, ITERATIONS);
    /* Whatever a process allocates once and keeps is allocated by the end of the first round: from then on a
     * create must not leave a single byte behind (a leak of 8 bytes per create is 3200 bytes here) */
    ok((LONGLONG)After <= (LONGLONG)AfterFirstRound,
       "%s: the heap grew by %I64d bytes in the last %d creates, after the first %d\n", Name,
       (LONGLONG)After - (LONGLONG)AfterFirstRound, ITERATIONS - ROUND, ROUND);
}

START_TEST(wspsocketfail)
{
    WSADATA WsaData;
    HMODULE Msafd;
    SOCKET s;

    ok(WSAStartup(MAKEWORD(2, 2), &WsaData) == 0, "WSAStartup failed\n");
    InitializeCriticalSection(&HookLock);

    /* One socket loads the provider */
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(s != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());
    if (s != INVALID_SOCKET)
        closesocket(s);

    Msafd = GetModuleHandleW(L"msafd.dll");
    if (!Msafd)
    {
        skip("msafd.dll is not loaded\n");
        return;
    }
    RealAlloc = (HEAPALLOC)HookImport(Msafd, "HeapAlloc", HookAlloc);
    RealFree = (HEAPFREE)HookImport(Msafd, "HeapFree", HookFree);
    if (!RealAlloc || !RealFree)
    {
        skip("msafd.dll does not import HeapAlloc and HeapFree from kernel32.dll\n");
        return;
    }

    /* A create that succeeds */
    Row("tcp socket", CreateTcp, TRUE, FALSE);
    /* A raw socket that a standard user is refused: AFD answers access denied after the endpoint request was made */
    Row("standard user raw socket", CreateRaw, FALSE, TRUE);
    /* The same refused for another reason, before AFD is asked */
    Row("multipoint root of a stream", CreateMultipointRoot, FALSE, FALSE);
    Row("multipoint data root of a datagram socket", CreateMultipointDataRoot, FALSE, FALSE);
    /* Creates that succeed: the raw protocol a standard user may open, and a duplicate of a socket */
    Row("standard user ICMP raw socket", CreateIcmpRaw, TRUE, TRUE);
    Row("socket from duplicate information", CreateDuplicate, TRUE, FALSE);
    /* A create from duplicate information that fails: its handles are given back */
    LeakedHandles = 0;
    TamperedCreates = 0;
    Row("refused socket from duplicate information", CreateDuplicateRefused, FALSE, FALSE);
    ok(TamperedCreates >= ITERATIONS, "only %ld creates were made from altered duplicate information\n", TamperedCreates);
    /* a handle left per create would be 648 here; a few come from the first creates (lazily opened handles) */
    ok(LeakedHandles < 10, "refused duplicate creates left %ld handles open\n", LeakedHandles);

    WSACleanup();
}
