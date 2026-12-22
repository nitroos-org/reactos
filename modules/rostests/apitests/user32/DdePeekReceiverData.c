/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the lParam of a DDE message from another process at PM_NOREMOVE peeks and at its removal
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A copy of this program posts WM_DDE_DATA, WM_DDE_POKE and WM_DDE_EXECUTE with data, one at a time, to a window of the
 * test. The test looks at each twice with PeekMessage(PM_NOREMOVE) and then removes it: all three return the same
 * lParam, and the data it names can be read in this process at the first peek already, with the bytes that were
 * posted (as measured on Windows 10). The paged-pool blocks of win32k's DDE data are back where they were afterwards.
 *
 * Then the copy posts, twice, a WM_DDE_DATA whose data is too large to be unpacked in this process (LARGE_SIZE bytes:
 * the unpack hands the data to this thread on its stack) followed by a small WM_DDE_DATA. The large one is never
 * returned, neither by a PM_NOREMOVE peek nor by a removal: the first message either returns is the small one.
 */

#include "precomp.h"
#include <dde.h>

#define ROUNDS 20
#define BAND 16
#define LARGE_SIZE (4 << 20)
#define LARGE_ROUNDS 2

typedef LONG (WINAPI *PFN_QSI)(ULONG, PVOID, ULONG, PULONG);

typedef struct
{
    ULONG Tag;
    ULONG PagedAllocs, PagedFrees;
    SIZE_T PagedUsed;
    ULONG NonPagedAllocs, NonPagedFrees;
    SIZE_T NonPagedUsed;
} POOLTAG_ENTRY;

static const UINT Messages[3] = { WM_DDE_DATA, WM_DDE_POKE, WM_DDE_EXECUTE };
static const char *Texts[3] = { "value", "poked", "[exec]" };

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

/* TRUE if no page in [Low, High) is committed */
static BOOL NoneCommitted(PUCHAR Low, PUCHAR High)
{
    MEMORY_BASIC_INFORMATION Mbi;
    PUCHAR p = Low;

    while (p < High)
    {
        if (!VirtualQuery(p, &Mbi, sizeof(Mbi)) || Mbi.State == MEM_COMMIT || !Mbi.RegionSize)
            return FALSE;
        p = (PUCHAR)Mbi.BaseAddress + Mbi.RegionSize;
    }
    return TRUE;
}

/* The data handle an lParam of MSG names in this process */
static HGLOBAL DataOf(UINT Msg, LPARAM lParam)
{
    UINT_PTR Lo = 0, Hi = 0;

    if (Msg == WM_DDE_EXECUTE)
        return (HGLOBAL)lParam;
    if (!UnpackDDElParam(Msg, lParam, &Lo, &Hi))
        return NULL;
    return (HGLOBAL)Lo;
}

/* TRUE if HMEM holds TEXT (after the DDEDATA / DDEPOKE header for data and poke, from the start for execute) */
static BOOL HoldsText(UINT Msg, HGLOBAL hMem, const char *Text)
{
    BYTE *p = hMem ? GlobalLock(hMem) : NULL;
    BOOL Ret = FALSE;

    if (!p)
        return FALSE;
    if (Msg == WM_DDE_DATA)
        Ret = !strcmp((const char *)((DDEDATA *)p)->Value, Text);
    else if (Msg == WM_DDE_POKE)
        Ret = !strcmp((const char *)((DDEPOKE *)p)->Value, Text);
    else
        Ret = !strcmp((const char *)p, Text);
    GlobalUnlock(hMem);
    return Ret;
}

/* Posts MSG with TEXT as its data, in a block of at least SIZE bytes; 0 on failure */
static BOOL PostText(HWND hwndClient, HWND hwnd, ATOM Item, UINT Msg, const char *Text, SIZE_T Size)
{
    SIZE_T Header = Msg == WM_DDE_DATA ? FIELD_OFFSET(DDEDATA, Value) : Msg == WM_DDE_POKE ? FIELD_OFFSET(DDEPOKE, Value) : 0;
    HGLOBAL hMem;
    BYTE *p;
    LPARAM lParam;

    hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE | GMEM_ZEROINIT, max(Size, Header + strlen(Text) + 1));
    p = hMem ? GlobalLock(hMem) : NULL;
    if (!p)
        return FALSE;
    if (Msg == WM_DDE_DATA)
    {
        ((DDEDATA *)p)->fRelease = TRUE;
        ((DDEDATA *)p)->cfFormat = CF_TEXT;
    }
    else if (Msg == WM_DDE_POKE)
    {
        ((DDEPOKE *)p)->fRelease = TRUE;
        ((DDEPOKE *)p)->cfFormat = CF_TEXT;
    }
    strcpy((char *)p + Header, Text);
    GlobalUnlock(hMem);
    lParam = Msg == WM_DDE_EXECUTE ? (LPARAM)hMem : PackDDElParam(Msg, (UINT_PTR)hMem, Item);
    return PostMessageW(hwndClient, Msg, (WPARAM)hwnd, lParam);
}

static int ServerProcess(HWND hwndClient, PCSTR NextName)
{
    HANDLE Next = OpenEventA(SYNCHRONIZE, FALSE, NextName);
    HWND hwnd = CreateWindowExW(0, L"DdePeekReceiverData", L"server", WS_POPUP, 0, 0, 10, 10, NULL, NULL,
                                GetModuleHandleW(NULL), NULL);
    ATOM Item = GlobalAddAtomW(L"DdePeekReceiverDataItem");
    int i, Failures = 0;

    if (!Next || !hwnd)
        return ROUNDS * 3 + LARGE_ROUNDS * 2;
    for (i = 0; i < ROUNDS * 3; i++)
    {
        if (WaitForSingleObject(Next, 10000) != WAIT_OBJECT_0)
            return Failures + ROUNDS * 3 - i + LARGE_ROUNDS * 2;
        if (!PostText(hwndClient, hwnd, Item, Messages[i % 3], Texts[i % 3], 0))
            Failures++;
    }
    /* a WM_DDE_DATA too large to be unpacked in the receiver, then a small one */
    for (i = 0; i < LARGE_ROUNDS; i++)
    {
        if (WaitForSingleObject(Next, 10000) != WAIT_OBJECT_0)
            return Failures + (LARGE_ROUNDS - i) * 2;
        if (!PostText(hwndClient, hwnd, Item, WM_DDE_DATA, "large", LARGE_SIZE))
            Failures++;
        if (!PostText(hwndClient, hwnd, Item, WM_DDE_DATA, "after", 0))
            Failures++;
    }
    Sleep(1000);
    DestroyWindow(hwnd);
    GlobalDeleteAtom(Item);
    return Failures;
}

START_TEST(DdePeekReceiverData)
{
    WNDCLASSW wc = { 0 };
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char CmdLine[MAX_PATH + 96], NextName[64];
    HANDLE Next;
    HWND hwnd;
    DWORD Code = 0xFFFF;
    LONG i, Same = 0, Readable = 0, Missing = 0, DataBefore, BufBefore, DataAfter, BufAfter;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DdePeekReceiverData";
    RegisterClassW(&wc);
    if (argc >= 5 && !strcmp(argv[2], "server"))
        ExitProcess(ServerProcess((HWND)(ULONG_PTR)strtoul(argv[3], NULL, 10), argv[4]));

    DataBefore = PoolBlocks("Usd5");
    BufBefore = PoolBlocks("UsdE");
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"client", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    sprintf(NextName, "DdePeekReceiverDataNext%lu", GetCurrentProcessId());
    Next = CreateEventA(NULL, FALSE, FALSE, NextName);
    sprintf(CmdLine, "\"%s\" DdePeekReceiverData server %lu %s", argv[0], (ULONG)(ULONG_PTR)hwnd, NextName);
    if (!hwnd || !Next || !CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("setup failed: %lu\n", GetLastError());
        return;
    }

    for (i = 0; i < ROUNDS * 3; i++)
    {
        UINT Msg = Messages[i % 3];
        MSG m1, m2, m3;
        DWORD End = GetTickCount() + 10000;
        BOOL Got = FALSE;

        SetEvent(Next);
        while (!(Got = PeekMessageW(&m1, hwnd, Msg, Msg, PM_NOREMOVE)) && (LONG)(End - GetTickCount()) > 0)
            Sleep(1);
        if (!Got)
        {
            Missing++;
            break;
        }
        /* the data can be read at the first peek */
        if (HoldsText(Msg, DataOf(Msg, m1.lParam), Texts[i % 3]))
            Readable++;
        if (!PeekMessageW(&m2, hwnd, Msg, Msg, PM_NOREMOVE) || !PeekMessageW(&m3, hwnd, Msg, Msg, PM_REMOVE))
        {
            Missing++;
            break;
        }
        if (m1.lParam == m2.lParam && m2.lParam == m3.lParam)
            Same++;
        else
            trace("%u: lParam %Ix at the first peek, %Ix at the second, %Ix at the removal\n", Msg, m1.lParam, m2.lParam,
                  m3.lParam);
        /* the receiver's data (the server set fRelease; an execute's command is the server's to free on Windows, here
           it is a copy of this process) */
        GlobalFree(DataOf(Msg, m3.lParam));
        if (Msg != WM_DDE_EXECUTE)
            FreeDDElParam(Msg, m3.lParam);
    }

    /* the large WM_DDE_DATA: round 0 looks with PM_NOREMOVE first, round 1 removes at once */
    {
        MEMORY_BASIC_INFORMATION Stack = { 0 };
        PUCHAR Low, StackBottom;
        BOOL Clear;

        /* The unpack copies the data onto this thread's stack, upwards from at most LARGE_SIZE plus the frames of
           PeekMessage and of the callback (well under 64 KB) below this point. Every page from there up to the
           bottom of the stack's reservation must be uncommitted, so that the copy faults on its first byte and
           writes nothing. When this point is less than LARGE_SIZE above address 0 (a main thread's stack can be),
           the start of the copy falls below address 0 and the kernel's probe refuses the copy before it writes;
           when it is less than LARGE_SIZE plus 64 KB above, the walk starts at address 0 */
        VirtualQuery(&Stack, &Stack, sizeof(Stack));
        StackBottom = (PUCHAR)Stack.AllocationBase;
        if ((ULONG_PTR)&Stack <= LARGE_SIZE)
        {
            Low = NULL;
            Clear = TRUE;
        }
        else
        {
            Low = (ULONG_PTR)&Stack > LARGE_SIZE + 0x10000 ? (PUCHAR)&Stack - LARGE_SIZE - 0x10000 : NULL;
            Clear = Low < StackBottom && NoneCommitted(Low, StackBottom);
        }
        if (!Clear)
            skip("committed memory between %p and the stack at %p\n", Low, StackBottom);
        for (i = 0; i < LARGE_ROUNDS && !Missing; i++)
        {
            MSG m1, m2;
            DWORD End = GetTickCount() + 10000;
            BOOL Got = FALSE, Small;
            UINT Flags = i == 0 ? PM_NOREMOVE : PM_REMOVE;

            if (!Clear)
            {
                SetEvent(Next);
                continue;
            }
            SetEvent(Next);
            while (!(Got = PeekMessageW(&m1, hwnd, WM_DDE_DATA, WM_DDE_DATA, Flags)) && (LONG)(End - GetTickCount()) > 0)
                Sleep(1);
            ok(Got, "%s: no message\n", i == 0 ? "peek" : "removal");
            if (!Got)
                break;
            Small = HoldsText(WM_DDE_DATA, DataOf(WM_DDE_DATA, m1.lParam), "after");
            ok(Small, "%s: the first message returned is not the small one (lParam %Ix)\n", i == 0 ? "peek" : "removal",
               m1.lParam);
            if (i == 0)
            {
                ok(PeekMessageW(&m2, hwnd, WM_DDE_DATA, WM_DDE_DATA, PM_REMOVE), "peek: the removal got nothing\n");
                ok(m2.lParam == m1.lParam, "peek: lParam %Ix at the peek, %Ix at the removal\n", m1.lParam, m2.lParam);
            }
            /* only data this process was given is freed */
            if (Small)
            {
                GlobalFree(DataOf(WM_DDE_DATA, m1.lParam));
                FreeDDElParam(WM_DDE_DATA, m1.lParam);
            }
            Sleep(100);
            ok(!PeekMessageW(&m2, hwnd, WM_DDE_DATA, WM_DDE_DATA, PM_NOREMOVE), "%s: a message is left (lParam %Ix)\n",
               i == 0 ? "peek" : "removal", m2.lParam);
            /* nothing of this round reaches the next */
            while (PeekMessageW(&m2, hwnd, WM_DDE_DATA, WM_DDE_DATA, PM_REMOVE))
                ;
        }
    }

    ok(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0, "the server did not end\n");
    GetExitCodeProcess(pi.hProcess, &Code);
    ok(Code == 0, "the server could not post %lu messages\n", Code);
    ok(Missing == 0, "message %ld did not arrive or was gone at the second look\n", i);
    ok(Same == ROUNDS * 3, "%ld of %d messages had the same lParam at both peeks and the removal\n", Same, ROUNDS * 3);
    ok(Readable == ROUNDS * 3, "%ld of %d messages had their data readable at the first peek\n", Readable, ROUNDS * 3);
    DataAfter = PoolBlocks("Usd5");
    BufAfter = PoolBlocks("UsdE");
    ok(DataBefore < 0 || (labs(DataAfter - DataBefore) <= BAND && labs(BufAfter - BufBefore) <= BAND),
       "DDE data blocks %ld/%ld before, %ld/%ld after\n", DataBefore, BufBefore, DataAfter, BufAfter);

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(Next);
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
