/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the kernel pool of DDE messages between processes that are never taken, and of DDE tracking
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The pool tags of win32k's DDE data ("UsdE", "Usd5") and of its conversation tracking ("Usd1") must hold as many
 * blocks after 1000 rounds as before, give or take BAND for other DDE in the guest meanwhile:
 * - "unread": a copy of this program makes a window on a new thread in each round; this program posts WM_DDE_DATA with
 *   data to it, which is never taken: the window is destroyed (even rounds) or its thread ends with it (odd rounds);
 * - "ack": this program sends WM_DDE_ACK to a window of the copy 1000 times, naming its own window, which then is
 *   destroyed.
 */

#include "precomp.h"
#include <dde.h>

#define ROUNDS 1000
/* Other DDE in the guest (a shell open, another conversation) may move the counts a little meanwhile; what the rows
   would leave behind is about ROUNDS blocks */
#define BAND 16

typedef LONG (WINAPI *PFN_QSI)(ULONG, PVOID, ULONG, PULONG);

typedef struct
{
    ULONG Tag;
    ULONG PagedAllocs, PagedFrees;
    SIZE_T PagedUsed;
    ULONG NonPagedAllocs, NonPagedFrees;
    SIZE_T NonPagedUsed;
} POOLTAG_ENTRY;

typedef struct
{
    HWND hwnd;
    LONG Round;
} SHARED_STATE;

static SHARED_STATE *State;

/* Blocks of TAG in paged pool (allocations minus frees), or -1 */
static LONG PoolBlocks(const char *Tag)
{
    static PFN_QSI Qsi;
    ULONG Need = 0, Count, i;
    BYTE *Buffer;
    LONG Blocks = -1;

    if (!Qsi)
        Qsi = (PFN_QSI)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation");
    Buffer = HeapAlloc(GetProcessHeap(), 0, 8 << 20);
    if (!Qsi || !Buffer)
        return -1;
    if (Qsi(22, Buffer, 8 << 20, &Need) >= 0)
    {
        POOLTAG_ENTRY *Entries = (POOLTAG_ENTRY *)(Buffer + sizeof(ULONG_PTR));
        Count = *(ULONG *)Buffer;
        Blocks = 0;
        for (i = 0; i < Count; i++)
        {
            if (!memcmp(&Entries[i].Tag, Tag, 4))
                Blocks = (LONG)(Entries[i].PagedAllocs - Entries[i].PagedFrees);
        }
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
    return Blocks;
}

/* One round of the receiver: a window that takes nothing */
static DWORD WINAPI ReceiverThread(LPVOID Param)
{
    HANDLE Ready = ((HANDLE *)Param)[0], Done = ((HANDLE *)Param)[1];
    HWND hwnd;

    hwnd = CreateWindowExW(0, L"DdeDataLifetime", L"receiver", WS_POPUP, 0, 0, 10, 10,
                           NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!hwnd)
        return 1;
    State->hwnd = hwnd;
    SetEvent(Ready);
    WaitForSingleObject(Done, 20000);
    if (!(State->Round & 1))
        DestroyWindow(hwnd);
    return 0;
}

static int ReceiverProcess(PCSTR ReadyName, PCSTR GoName, PCSTR DoneName)
{
    HANDLE Events[2];
    HANDLE Go = OpenEventA(SYNCHRONIZE, FALSE, GoName);
    LONG i;

    Events[0] = OpenEventA(EVENT_MODIFY_STATE, FALSE, ReadyName);
    Events[1] = OpenEventA(SYNCHRONIZE, FALSE, DoneName);
    if (!Events[0] || !Events[1] || !Go)
        return 1;
    for (i = 0; i < ROUNDS + 1; i++)
    {
        HANDLE Thread;

        if (WaitForSingleObject(Go, 20000) != WAIT_OBJECT_0)
            return 2;
        State->Round = i;
        Thread = CreateThread(NULL, 0, ReceiverThread, Events, 0, NULL);
        if (!Thread)
            return 3;
        WaitForSingleObject(Thread, 20000);
        CloseHandle(Thread);
    }
    return 0;
}

START_TEST(DdeDataLifetime)
{
    WNDCLASSW wc = { 0 };
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char CmdLine[MAX_PATH + 160], ReadyName[64], GoName[64], DoneName[64];
    HANDLE Ready, Go, Done, Map;
    HWND hwndSelf;
    ATOM Item;
    LONG Round, Posted = 0, DataBefore, BufBefore, TrackBefore, DataAfter, BufAfter, TrackAfter;
    DWORD Code = 0xFFFF;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DdeDataLifetime";
    RegisterClassW(&wc);

    Map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(SHARED_STATE), "DdeDataLifetimeState");
    State = Map ? MapViewOfFile(Map, FILE_MAP_WRITE, 0, 0, sizeof(SHARED_STATE)) : NULL;
    if (argc >= 6 && !strcmp(argv[2], "receiver"))
        ExitProcess(State ? ReceiverProcess(argv[3], argv[4], argv[5]) : 4);

    DataBefore = PoolBlocks("Usd5");
    BufBefore = PoolBlocks("UsdE");
    TrackBefore = PoolBlocks("Usd1");
    if (!State || DataBefore < 0)
    {
        skip("no shared state or no pool tag information\n");
        return;
    }

    hwndSelf = CreateWindowExW(0, wc.lpszClassName, L"poster", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    sprintf(ReadyName, "DdeDataLifetimeReady%lu", GetCurrentProcessId());
    sprintf(GoName, "DdeDataLifetimeGo%lu", GetCurrentProcessId());
    sprintf(DoneName, "DdeDataLifetimeDone%lu", GetCurrentProcessId());
    Ready = CreateEventA(NULL, FALSE, FALSE, ReadyName);
    Go = CreateEventA(NULL, FALSE, FALSE, GoName);
    Done = CreateEventA(NULL, FALSE, FALSE, DoneName);
    Item = GlobalAddAtomW(L"DdeDataLifetimeItem");
    sprintf(CmdLine, "\"%s\" DdeDataLifetime receiver %s %s %s", argv[0], ReadyName, GoName, DoneName);
    if (!hwndSelf || !Ready || !Go || !Done || !CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("setup failed: %lu\n", GetLastError());
        return;
    }

    /* unread: one WM_DDE_DATA with 4 KB of data per round, never taken */
    for (Round = 0; Round < ROUNDS; Round++)
    {
        HGLOBAL hData = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, 4096);
        DDEDATA *Data = hData ? GlobalLock(hData) : NULL;

        SetEvent(Go);
        if (WaitForSingleObject(Ready, 20000) != WAIT_OBJECT_0 || !Data)
            break;
        ZeroMemory(Data, sizeof(DDEDATA));
        Data->fRelease = TRUE;
        Data->cfFormat = CF_TEXT;
        GlobalUnlock(hData);
        if (PostMessageW(State->hwnd, WM_DDE_DATA, (WPARAM)hwndSelf, PackDDElParam(WM_DDE_DATA, (UINT_PTR)hData, Item)))
            Posted++;
        else
            GlobalFree(hData);
        SetEvent(Done);
    }
    ok(Round == ROUNDS, "the receiver stopped in round %ld\n", Round);
    ok(Posted == Round, "%ld of %ld posts made\n", Posted, Round);

    /* ack: the last round's window stays while WM_DDE_ACK is sent to it 1000 times; this program's window, named in
       each, takes the tracking property and then is destroyed */
    SetEvent(Go);
    if (WaitForSingleObject(Ready, 20000) == WAIT_OBJECT_0)
    {
        for (Round = 0; Round < ROUNDS; Round++)
            SendMessageTimeoutW(State->hwnd, WM_DDE_ACK, (WPARAM)hwndSelf, MAKELPARAM(0, Item),
                                SMTO_ABORTIFHUNG, 1000, NULL);
        SetEvent(Done);
    }
    DestroyWindow(hwndSelf);

    ok(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0, "the receiver did not end\n");
    GetExitCodeProcess(pi.hProcess, &Code);
    ok(Code == 0, "the receiver ended with %lu\n", Code);

    DataAfter = PoolBlocks("Usd5");
    BufAfter = PoolBlocks("UsdE");
    TrackAfter = PoolBlocks("Usd1");
    ok(labs(DataAfter - DataBefore) <= BAND, "DDE data blocks: %ld before, %ld after %d unread posts\n", DataBefore, DataAfter, ROUNDS);
    ok(labs(BufAfter - BufBefore) <= BAND, "DDE data buffers: %ld before, %ld after %d unread posts\n", BufBefore, BufAfter, ROUNDS);
    ok(labs(TrackAfter - TrackBefore) <= BAND, "DDE tracking properties: %ld before, %ld after %d WM_DDE_ACK\n", TrackBefore,
       TrackAfter, ROUNDS);

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    GlobalDeleteAtom(Item);
    CloseHandle(Ready);
    CloseHandle(Go);
    CloseHandle(Done);
    UnmapViewOfFile(State);
    CloseHandle(Map);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
