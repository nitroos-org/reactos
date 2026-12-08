/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The memory GetClipboardData and SetClipboardData leave in the process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A program that polls the clipboard (open, read the text and another format, close) must not grow by a block
 * per round, whether the data is another process's or a format that GetClipboardData makes from another. A block a
 * program put on the clipboard belongs to the system, and when another process empties the clipboard it is gone
 * (measured on Windows Server 2022: GlobalFlags of the handle says invalid); here it is freed at the program's next
 * OpenClipboard. The growth is measured as busy blocks of the process heap, which is where GlobalAlloc of fixed
 * memory comes from.
 */

#include "precomp.h"

#define ROUNDS 300
#define MAX_GROWTH 24

static LONG CountBusyBlocks(void)
{
    PROCESS_HEAP_ENTRY Entry;
    HANDLE Heap = GetProcessHeap();
    LONG Count = 0;

    ZeroMemory(&Entry, sizeof(Entry));
    if (!HeapLock(Heap))
        return -1;
    while (HeapWalk(Heap, &Entry))
    {
        if (Entry.wFlags & PROCESS_HEAP_ENTRY_BUSY)
            Count++;
    }
    HeapUnlock(Heap);
    return Count;
}

static BOOL Interactive(void)
{
    char name[64] = "";
    DWORD len;
    HWINSTA ws = GetProcessWindowStation();

    if (!ws || !GetUserObjectInformationA(ws, UOI_NAME, name, sizeof(name), &len) || strcmp(name, "WinSta0") != 0)
        return FALSE;
    if (!OpenClipboard(NULL))
        return FALSE;
    CloseClipboard();
    return TRUE;
}

static HGLOBAL MakeBlock(const void *Data, SIZE_T Size)
{
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, Size);
    void *p = GlobalLock(hMem);

    memcpy(p, Data, Size);
    GlobalUnlock(hMem);
    return hMem;
}

static void RunChild(const char *Mode)
{
    char Path[MAX_PATH + 64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD Exit = 0xdead;

    GetModuleFileNameA(NULL, Path, MAX_PATH);
    strcat(Path, " ClipboardCopyLifetime child ");
    strcat(Path, Mode);
    if (CreateProcessA(NULL, Path, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        WaitForSingleObject(pi.hProcess, 60000);
        GetExitCodeProcess(pi.hProcess, &Exit);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    ok(Exit == 0, "the helper process '%s' ended with %lx\n", Mode, Exit);
}

/* The helper process: puts data on the clipboard or only empties it, then leaves. */
static void ChildProcess(const char *Mode)
{
    UINT Fmt = RegisterClipboardFormatA("ClipboardCopyLifetime foreign");
    BYTE Data[2000];

    memset(Data, 'x', sizeof(Data));
    if (!OpenClipboard(NULL))
        ExitProcess(2);
    EmptyClipboard();
    if (!strcmp(Mode, "set"))
    {
        if (!SetClipboardData(Fmt, MakeBlock(Data, sizeof(Data))))
            ExitProcess(3);
        if (!SetClipboardData(CF_UNICODETEXT, MakeBlock(L"foreign text", sizeof(L"foreign text"))))
            ExitProcess(4);
    }
    CloseClipboard();
    ExitProcess(0);
}

/* open, read the format, close: the rounds a polling program makes */
static void Poll(UINT Fmt, int Rounds)
{
    int i;

    for (i = 0; i < Rounds; i++)
    {
        if (!OpenClipboard(NULL))
        {
            ok(0, "OpenClipboard failed: %lu\n", GetLastError());
            return;
        }
        GetClipboardData(Fmt);
        CloseClipboard();
    }
}

static void test_poll_foreign(void)
{
    UINT Fmt = RegisterClipboardFormatA("ClipboardCopyLifetime foreign");
    LONG Before, After;
    HANDLE hData;

    RunChild("set");
    ok(IsClipboardFormatAvailable(Fmt), "the helper's format is not on the clipboard\n");

    /* the first round makes the copies the next rounds may use */
    Poll(Fmt, 3);
    Poll(CF_UNICODETEXT, 3);
    Before = CountBusyBlocks();
    Poll(Fmt, ROUNDS);
    Poll(CF_UNICODETEXT, ROUNDS);
    After = CountBusyBlocks();
    ok(Before > 0 && After - Before < MAX_GROWTH, "polling another process's data: %ld busy heap blocks before, %ld after %d rounds\n",
       Before, After, 2 * ROUNDS);

    /* what is read is still the data */
    OpenClipboard(NULL);
    hData = GetClipboardData(Fmt);
    ok(hData != NULL && GlobalSize(hData) == 2000 && ((PBYTE)hData)[0] == 'x' && ((PBYTE)hData)[1999] == 'x',
       "the data read back is wrong: %p, size %lu\n", hData, (unsigned long)(hData ? GlobalSize(hData) : 0));
    hData = GetClipboardData(CF_UNICODETEXT);
    ok(hData != NULL && !wcscmp(hData, L"foreign text"), "the text read back is wrong\n");
    CloseClipboard();
}

static void test_poll_synthesized(void)
{
    LONG Before, After;
    HANDLE hData;

    OpenClipboard(NULL);
    EmptyClipboard();
    SetClipboardData(CF_UNICODETEXT, MakeBlock(L"synthesized", sizeof(L"synthesized")));
    CloseClipboard();

    Poll(CF_TEXT, 3);
    Poll(CF_OEMTEXT, 3);
    Before = CountBusyBlocks();
    Poll(CF_TEXT, ROUNDS);
    Poll(CF_OEMTEXT, ROUNDS);
    After = CountBusyBlocks();
    ok(Before > 0 && After - Before < MAX_GROWTH, "polling a synthesized format: %ld busy heap blocks before, %ld after %d rounds\n",
       Before, After, 2 * ROUNDS);

    OpenClipboard(NULL);
    hData = GetClipboardData(CF_TEXT);
    ok(hData != NULL && !strcmp(hData, "synthesized"), "the synthesized text is wrong\n");
    EmptyClipboard();
    CloseClipboard();
}

static void test_other_process_empties(void)
{
    UINT Fmt = RegisterClipboardFormatA("ClipboardCopyLifetime own");
    HGLOBAL hText, hOwn;
    LONG Before, After;
    int i;

    OpenClipboard(NULL);
    EmptyClipboard();
    hText = MakeBlock("own text", sizeof("own text"));
    hOwn = MakeBlock("own data", sizeof("own data"));
    ok(SetClipboardData(CF_TEXT, hText) == hText, "SetClipboardData(CF_TEXT) failed\n");
    ok(SetClipboardData(Fmt, hOwn) == hOwn, "SetClipboardData failed\n");
    CloseClipboard();

    /* another process empties the clipboard: the system's copy of what was put there goes, the blocks with it */
    RunChild("empty");
    ok(!IsClipboardFormatAvailable(Fmt), "the format is still on the clipboard\n");
    OpenClipboard(NULL);
    ok(GlobalFlags(hText) == GMEM_INVALID_HANDLE, "the block of CF_TEXT is still allocated after another process emptied the clipboard\n");
    ok(GlobalFlags(hOwn) == GMEM_INVALID_HANDLE, "the block of the registered format is still allocated after another process emptied the clipboard\n");
    CloseClipboard();

    /* a program whose data is taken over again and again does not keep a block of every round */
    OpenClipboard(NULL);
    EmptyClipboard();
    CloseClipboard();
    Before = CountBusyBlocks();
    for (i = 0; i < 40; i++)
    {
        BYTE Data[1000] = { 0 };

        OpenClipboard(NULL);
        EmptyClipboard();
        SetClipboardData(CF_TEXT, MakeBlock(Data, sizeof(Data)));
        SetClipboardData(Fmt, MakeBlock(Data, sizeof(Data)));
        CloseClipboard();
        RunChild("empty");
    }
    OpenClipboard(NULL);
    CloseClipboard();
    After = CountBusyBlocks();
    ok(Before > 0 && After - Before < MAX_GROWTH, "data taken over by another process: %ld busy heap blocks before, %ld after 40 rounds\n", Before, After);
}

START_TEST(ClipboardCopyLifetime)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        ChildProcess(argv[3]);
        return;
    }

    if (!Interactive())
    {
        skip("no clipboard in this window station (not interactive)\n");
        return;
    }
    if (CountBusyBlocks() <= 0)
    {
        skip("the process heap cannot be walked\n");
        return;
    }

    test_poll_foreign();
    test_poll_synthesized();
    test_other_process_empties();
}
