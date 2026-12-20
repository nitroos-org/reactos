/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the kernel pool of DDE posts that the receiving queue refuses
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A copy of this program has a window and never takes its messages. This program posts WM_DDE_DATA with data to it
 * until the receiving queue refuses posts (its post limit), then posts REFUSED more: every one is refused, and the
 * paged-pool blocks under win32k's DDE data tags ("Usd5", "UsdE") do not grow with them. When the copy ends, the
 * blocks of the queued posts go too.
 */

#include "precomp.h"
#include <dde.h>

#define REFUSED 1000
/* Other DDE in the guest may move the counts a little meanwhile; a block pair per refused post would be REFUSED */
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

/* Blocks of TAG in paged pool (allocations minus frees), or -1 */
static LONG PoolBlocks(const char *Tag)
{
    PFN_QSI Qsi = (PFN_QSI)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation");
    ULONG Need = 0, Count, i;
    BYTE *Buffer = HeapAlloc(GetProcessHeap(), 0, 8 << 20);
    LONG Blocks = -1;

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

static BOOL PostData(HWND hwnd, HWND hwndSelf, ATOM Item)
{
    HGLOBAL hData = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, sizeof(DDEDATA) + 64);
    DDEDATA *Data = hData ? GlobalLock(hData) : NULL;
    BOOL Ret;

    if (!Data)
        return FALSE;
    ZeroMemory(Data, sizeof(DDEDATA));
    Data->fRelease = TRUE;
    Data->cfFormat = CF_TEXT;
    GlobalUnlock(hData);
    Ret = PostMessageW(hwnd, WM_DDE_DATA, (WPARAM)hwndSelf, PackDDElParam(WM_DDE_DATA, (UINT_PTR)hData, Item));
    /* A post that is made has packed a copy of the data for the receiver */
    GlobalFree(hData);
    return Ret;
}

START_TEST(DdePostLimit)
{
    WNDCLASSW wc = { 0 };
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char CmdLine[MAX_PATH + 128], ReadyName[64], DoneName[64];
    HANDLE Ready, Done;
    HWND hwndSelf, hwnd = NULL;
    ATOM Item;
    LONG Posted = 0, Refused = 0, i, DataBefore, BufBefore, DataFull, BufFull, DataAfter, BufAfter, DataEnd, BufEnd;
    DWORD Code = 0xFFFF;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DdePostLimit";
    RegisterClassW(&wc);

    if (argc >= 5 && !strcmp(argv[2], "receiver"))
    {
        /* A window whose messages are never taken */
        HANDLE ChildReady = OpenEventA(EVENT_MODIFY_STATE, FALSE, argv[3]);
        HANDLE ChildDone = OpenEventA(SYNCHRONIZE, FALSE, argv[4]);
        if (!ChildReady || !ChildDone ||
            !CreateWindowExW(0, wc.lpszClassName, L"receiver", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL))
            ExitProcess(1);
        SetEvent(ChildReady);
        WaitForSingleObject(ChildDone, 50000);
        ExitProcess(0);
    }

    DataBefore = PoolBlocks("Usd5");
    BufBefore = PoolBlocks("UsdE");
    if (DataBefore < 0)
    {
        skip("no pool tag information\n");
        return;
    }
    hwndSelf = CreateWindowExW(0, wc.lpszClassName, L"poster", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    sprintf(ReadyName, "DdePostLimitReady%lu", GetCurrentProcessId());
    sprintf(DoneName, "DdePostLimitDone%lu", GetCurrentProcessId());
    Ready = CreateEventA(NULL, FALSE, FALSE, ReadyName);
    Done = CreateEventA(NULL, TRUE, FALSE, DoneName);
    Item = GlobalAddAtomW(L"DdePostLimitItem");
    sprintf(CmdLine, "\"%s\" DdePostLimit receiver %s %s", argv[0], ReadyName, DoneName);
    if (!hwndSelf || !Ready || !Done || !CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi) ||
        WaitForSingleObject(Ready, 10000) != WAIT_OBJECT_0 || !(hwnd = FindWindowW(wc.lpszClassName, L"receiver")))
    {
        skip("setup failed: %lu\n", GetLastError());
        return;
    }

    /* Fill the receiver's queue up to its post limit */
    while (Posted < 20000 && PostData(hwnd, hwndSelf, Item))
        Posted++;
    ok(Posted > 0 && Posted < 20000, "%ld posts made before the queue refused one\n", Posted);
    DataFull = PoolBlocks("Usd5");
    BufFull = PoolBlocks("UsdE");

    /* Posts the queue refuses leave no data behind */
    for (i = 0; i < REFUSED; i++)
    {
        if (!PostData(hwnd, hwndSelf, Item))
            Refused++;
    }
    DataAfter = PoolBlocks("Usd5");
    BufAfter = PoolBlocks("UsdE");
    ok(Refused == REFUSED, "%ld of %d posts beyond the limit refused\n", Refused, REFUSED);
    ok(labs(DataAfter - DataFull) <= BAND, "DDE data blocks: %ld at the limit, %ld after %d refused posts\n", DataFull,
       DataAfter, REFUSED);
    ok(labs(BufAfter - BufFull) <= BAND, "DDE data buffers: %ld at the limit, %ld after %d refused posts\n", BufFull,
       BufAfter, REFUSED);

    /* The receiver ends with its queue full: the queued data goes with it */
    SetEvent(Done);
    ok(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0, "the receiver did not end\n");
    GetExitCodeProcess(pi.hProcess, &Code);
    ok(Code == 0, "the receiver ended with %lu\n", Code);
    DataEnd = PoolBlocks("Usd5");
    BufEnd = PoolBlocks("UsdE");
    ok(labs(DataEnd - DataBefore) <= BAND && labs(BufEnd - BufBefore) <= BAND,
       "DDE data blocks %ld/%ld before, %ld/%ld after the receiver ended with %ld queued posts\n", DataBefore, BufBefore,
       DataEnd, BufEnd, Posted);

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    GlobalDeleteAtom(Item);
    CloseHandle(Ready);
    CloseHandle(Done);
    DestroyWindow(hwndSelf);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
