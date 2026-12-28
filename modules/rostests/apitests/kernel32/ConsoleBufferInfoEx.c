/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test GetConsoleScreenBufferInfoEx and SetConsoleScreenBufferInfoEx
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values were measured on Windows 10 22H2.
 */

#include "precomp.h"
#include <wingdi.h>
#include "ConPty.h"

#ifndef SW_HIDE
#define SW_HIDE 0
#endif

#define CHILD_TIMEOUT   60000

/* Vista and later: not in the headers of this build */
typedef struct
{
    ULONG cbSize;
    COORD dwSize;
    COORD dwCursorPosition;
    WORD wAttributes;
    SMALL_RECT srWindow;
    COORD dwMaximumWindowSize;
    WORD wPopupAttributes;
    BOOL bFullscreenSupported;
    COLORREF ColorTable[16];
} INFOEX;
typedef BOOL (WINAPI *PINFOEX_CALL)(HANDLE, INFOEX *);
static PINFOEX_CALL pGet, pSet;

#define SHARE_ALL   (FILE_SHARE_READ | FILE_SHARE_WRITE)
#define ROWS(Info)      ((Info).srWindow.Bottom - (Info).srWindow.Top + 1)
#define COLUMNS(Info)   ((Info).srWindow.Right - (Info).srWindow.Left + 1)

/* The children report the line of the first check that fails as their exit code */
#define CHECK(Condition) do { if (!(Condition)) return __LINE__; } while (0)

static BOOL
Get(HANDLE Output, INFOEX *Info)
{
    memset(Info, 0x5A, sizeof(*Info));
    Info->cbSize = sizeof(*Info);
    return pGet(Output, Info);
}

/* Sets what Info has, with a window rectangle that gives as many rows as there are now, and reads it back */
static BOOL
SetAndGet(HANDLE Output, const INFOEX *Info, INFOEX *Now)
{
    INFOEX Set = *Info;

    ++Set.srWindow.Bottom;
    return pSet(Output, &Set) && Get(Output, Now);
}

static BOOL
Fails(BOOL Result, DWORD Expected)
{
    return !Result && GetLastError() == Expected;
}

static UINT
CheckArguments(HANDLE Output)
{
    HANDLE Input = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, SHARE_ALL, NULL, OPEN_EXISTING, 0, NULL);
    HANDLE ReadOnly = CreateFileW(L"CONOUT$", GENERIC_READ, SHARE_ALL, NULL, OPEN_EXISTING, 0, NULL);
    HANDLE WriteOnly = CreateFileW(L"CONOUT$", GENERIC_WRITE, SHARE_ALL, NULL, OPEN_EXISTING, 0, NULL);
    static const ULONG Sizes[] = {0, sizeof(INFOEX) - 1, sizeof(INFOEX) + 1, sizeof(CONSOLE_SCREEN_BUFFER_INFO)};
    CONSOLE_SCREEN_BUFFER_INFO Old;
    INFOEX Info, Again;
    ULONG i;

    CHECK(sizeof(INFOEX) == 96);
    CHECK(Input != INVALID_HANDLE_VALUE && ReadOnly != INVALID_HANDLE_VALUE && WriteOnly != INVALID_HANDLE_VALUE);

    /* The same as the older call says */
    SetLastError(0xdeadbeef);
    CHECK(Get(Output, &Info) && GetLastError() == 0xdeadbeef);
    CHECK(GetConsoleScreenBufferInfo(Output, &Old));
    CHECK(Info.cbSize == sizeof(Info) && !Info.bFullscreenSupported);
    CHECK(!memcmp(&Info.dwSize, &Old.dwSize, sizeof(COORD)));
    CHECK(!memcmp(&Info.dwCursorPosition, &Old.dwCursorPosition, sizeof(COORD)));
    CHECK(!memcmp(&Info.srWindow, &Old.srWindow, sizeof(SMALL_RECT)));
    CHECK(!memcmp(&Info.dwMaximumWindowSize, &Old.dwMaximumWindowSize, sizeof(COORD)));
    CHECK(Info.wAttributes == Old.wAttributes);

    /* The size comes before the handle, and nothing is written after a failure */
    for (i = 0; i < _countof(Sizes); ++i)
    {
        memset(&Again, 0x5A, sizeof(Again));
        Again.cbSize = Sizes[i];
        CHECK(Fails(pGet(i ? Output : NULL, &Again), ERROR_INVALID_PARAMETER));
        CHECK(Again.cbSize == Sizes[i] && Again.dwSize.X == 0x5A5A && Again.ColorTable[15] == 0x5A5A5A5A);
        Again = Info;
        Again.cbSize = Sizes[i];
        CHECK(Fails(pSet(Output, &Again), ERROR_INVALID_PARAMETER));
    }
    CHECK(Fails(Get(NULL, &Again), ERROR_INVALID_HANDLE) && Again.dwSize.X == 0x5A5A);
    CHECK(Fails(Get(Input, &Again), ERROR_INVALID_HANDLE));
    CHECK(Fails(pSet(Input, &Info), ERROR_INVALID_HANDLE));

    CHECK(Get(ReadOnly, &Again) && !memcmp(&Again, &Info, sizeof(Info)));
    CHECK(Fails(pSet(ReadOnly, &Info), ERROR_ACCESS_DENIED));
    CHECK(Fails(Get(WriteOnly, &Again), ERROR_ACCESS_DENIED));
    CHECK(Get(Output, &Again) && !memcmp(&Again, &Info, sizeof(Info)));

    CloseHandle(Input);
    CloseHandle(ReadOnly);
    CloseHandle(WriteOnly);
    return 0;
}

/* In a hidden console of its own */
static UINT
RunOwn(VOID)
{
    HANDLE Output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, SHARE_ALL, NULL, OPEN_EXISTING, 0, NULL);
    HANDLE Second;
    INFOEX First, Set, Now;
    COORD Size;
    UINT Failed;
    ULONG i;
    int Rows, Columns;

    CHECK(Output != INVALID_HANDLE_VALUE);
    Failed = CheckArguments(Output);
    if (Failed) return Failed;

    /* What was read, set again: the window loses its last row, each time */
    CHECK(Get(Output, &First));
    Rows = ROWS(First);
    Columns = COLUMNS(First);
    CHECK(Rows >= 20 && First.dwSize.Y >= 60);
    Set = First;
    SetLastError(0xdeadbeef);
    CHECK(pSet(Output, &Set) && GetLastError() == 0xdeadbeef);
    CHECK(Get(Output, &Now) && ROWS(Now) == Rows - 1 && COLUMNS(Now) == Columns);
    Now.srWindow = First.srWindow;
    CHECK(!memcmp(&Now, &First, sizeof(Now)));
    CHECK(Get(Output, &Now) && pSet(Output, &Now));
    CHECK(Get(Output, &Now) && ROWS(Now) == Rows - 2);
    /* With one more row in the rectangle it stays, and the first one comes back */
    CHECK(SetAndGet(Output, &Now, &Now) && ROWS(Now) == Rows - 2);
    CHECK(SetAndGet(Output, &First, &Now) && !memcmp(&Now, &First, sizeof(Now)));

    /* The colors, also with a high byte */
    Set = First;
    Set.ColorTable[1] = RGB(1, 2, 3);
    Set.ColorTable[2] = 0xFF112233;
    Set.ColorTable[7] = RGB(10, 20, 30);
    CHECK(SetAndGet(Output, &Set, &Now) && !memcmp(&Now, &Set, sizeof(Now)));

    /* Attributes: the flags for wide characters and 0x2000 are left out */
    Set.wPopupAttributes = 0x1234;
    CHECK(SetAndGet(Output, &Set, &Now) && Now.wPopupAttributes == 0x1034 && Now.wAttributes == First.wAttributes);
    Set = First;
    Set.wAttributes = 0x1E;
    CHECK(SetAndGet(Output, &Set, &Now) && !memcmp(&Now, &Set, sizeof(Now)));
    Set.wAttributes = 0xFF07;
    CHECK(SetAndGet(Output, &Set, &Now) && Now.wAttributes == 0xDC07);

    /* Neither the cursor nor the full screen flag is set, and no cursor position is refused */
    Set = First;
    Set.bFullscreenSupported = TRUE;
    for (i = 0; i < 3; ++i)
    {
        Set.dwCursorPosition.X = (SHORT)(i == 1 ? First.dwSize.X : 5);
        Set.dwCursorPosition.Y = (SHORT)(i == 2 ? -1 : 7);
        CHECK(SetAndGet(Output, &Set, &Now) && !memcmp(&Now, &First, sizeof(Now)));
    }

    /* The largest window limits the rows. The width stays, whatever the rectangle and the limit say */
    Set = First;
    Set.dwMaximumWindowSize.X = 30;
    Set.dwMaximumWindowSize.Y = 10;
    CHECK(pSet(Output, &Set) && Get(Output, &Now) && ROWS(Now) == 10 && COLUMNS(Now) == Columns);
    Set = First;
    Set.srWindow.Left = 0;
    Set.srWindow.Top = 5;
    Set.srWindow.Right = 59;
    Set.srWindow.Bottom = 19;
    CHECK(pSet(Output, &Set) && Get(Output, &Now));
    CHECK(ROWS(Now) == 14 && COLUMNS(Now) == Columns && Now.srWindow.Top == First.srWindow.Top);
    Set.srWindow.Top = Set.srWindow.Left = -1;
    Set.srWindow.Bottom = 14;
    CHECK(pSet(Output, &Set) && Get(Output, &Now));
    CHECK(ROWS(Now) == 15 && Now.srWindow.Top == First.srWindow.Top && Now.srWindow.Left == First.srWindow.Left);

    /* The size of the buffer */
    Set = First;
    Set.dwSize.Y = 40;
    Set.srWindow.Bottom = Set.srWindow.Top + 12;
    CHECK(pSet(Output, &Set) && Get(Output, &Now));
    CHECK(Now.dwSize.X == First.dwSize.X && Now.dwSize.Y == 40 && ROWS(Now) == 12);
    Set = Now;
    Set.dwSize.X = 0;
    Set.ColorTable[3] = RGB(1, 1, 1);
    CHECK(Fails(pSet(Output, &Set), ERROR_INVALID_PARAMETER));
    CHECK(Get(Output, &Set) && !memcmp(&Now, &Set, sizeof(Now)));
    if (is_reactos())
    {
        /* Windows makes a window without rows of these (measured), here it stays as it is */
        Set.dwMaximumWindowSize.Y = 0;
        CHECK(SetAndGet(Output, &Set, &Now) && ROWS(Now) == 12);
        Set.dwMaximumWindowSize = Now.dwMaximumWindowSize;
        Set.srWindow.Bottom = Set.srWindow.Top;
        CHECK(pSet(Output, &Set) && Get(Output, &Now) && ROWS(Now) == 12);
    }
    /* Window and buffer get larger and smaller in one call */
    CHECK(SetAndGet(Output, &First, &Now) && !memcmp(&Now, &First, sizeof(Now)));
    Size.X = First.dwSize.X;
    Size.Y = 12;
    Set = First;
    Set.dwSize = Size;
    Set.srWindow.Bottom = Set.srWindow.Top + 12;
    CHECK(pSet(Output, &Set) && Get(Output, &Now) && Now.dwSize.Y == 12 && ROWS(Now) == 12);
    CHECK(SetAndGet(Output, &First, &Now) && !memcmp(&Now, &First, sizeof(Now)));

    /* The colors are those of the console, the popup attributes those of the buffer */
    Second = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, SHARE_ALL, NULL, CONSOLE_TEXTMODE_BUFFER, NULL);
    CHECK(Second != INVALID_HANDLE_VALUE);
    CHECK(Get(Second, &Set) && !memcmp(Set.ColorTable, First.ColorTable, sizeof(Set.ColorTable)));
    CHECK(Set.wAttributes == First.wAttributes && Set.wPopupAttributes == First.wAttributes);
    Set.ColorTable[3] = RGB(7, 8, 9);
    Set.wPopupAttributes = 0x21;
    CHECK(SetAndGet(Second, &Set, &Now) && Now.wPopupAttributes == 0x21 && Now.ColorTable[3] == RGB(7, 8, 9));
    CHECK(Get(Output, &Now) && Now.wPopupAttributes == First.wPopupAttributes && Now.ColorTable[3] == RGB(7, 8, 9));
    CloseHandle(Second);
    CloseHandle(Output);
    return 0;
}

/* In a pseudoconsole of 80x25 the buffer always has the size of the window */
static UINT
RunPty(VOID)
{
    HANDLE Output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, SHARE_ALL, NULL, OPEN_EXISTING, 0, NULL);
    INFOEX First, Set, Now;
    UINT Failed;

    CHECK(Output != INVALID_HANDLE_VALUE);
    Failed = CheckArguments(Output);
    if (Failed) return Failed;
    CHECK(Get(Output, &First) && First.dwSize.X == 80 && First.dwSize.Y == 25 && ROWS(First) == 25);
    CHECK(pSet(Output, &First) && Get(Output, &Now));
    CHECK(Now.dwSize.X == 80 && Now.dwSize.Y == 24 && ROWS(Now) == 24 && COLUMNS(Now) == 80);
    CHECK(pSet(Output, &Now) && Get(Output, &Now) && Now.dwSize.Y == 23 && ROWS(Now) == 23);
    CHECK(SetAndGet(Output, &Now, &Now) && Now.dwSize.Y == 23 && ROWS(Now) == 23);
    CHECK(SetAndGet(Output, &First, &Now) && !memcmp(&Now, &First, sizeof(Now)));
    Set = First;
    Set.ColorTable[1] = RGB(1, 2, 3);
    Set.wAttributes = 0x1E;
    Set.wPopupAttributes = 0x1234;
    CHECK(SetAndGet(Output, &Set, &Now) && Now.wPopupAttributes == 0x1034);
    Now.wPopupAttributes = Set.wPopupAttributes;
    CHECK(!memcmp(&Now, &Set, sizeof(Now)));
    Set.dwSize.X = 0;
    CHECK(Fails(pSet(Output, &Set), ERROR_INVALID_PARAMETER));
    CHECK(SetAndGet(Output, &First, &Now) && !memcmp(&Now, &First, sizeof(Now)));
    CloseHandle(Output);
    return 0;
}

static VOID
WaitForChild(PROCESS_INFORMATION *Child, PCSTR What)
{
    DWORD Exit = 0xdeadbeef;

    if (WaitForSingleObject(Child->hProcess, CHILD_TIMEOUT) != WAIT_OBJECT_0)
    {
        ok(FALSE, "%s: the program did not end\n", What);
        TerminateProcess(Child->hProcess, 1);
    }
    else
    {
        GetExitCodeProcess(Child->hProcess, &Exit);
        ok(Exit == 0, "%s: the check in line %lu failed\n", What, Exit);
    }
    CloseHandle(Child->hThread);
    CloseHandle(Child->hProcess);
}

START_TEST(ConsoleBufferInfoEx)
{
    HMODULE Kernel32 = GetModuleHandleW(L"kernel32.dll");
    HANDLE InRead = NULL, InWrite = NULL, OutRead = NULL, OutWrite = NULL;
    WCHAR FileName[MAX_PATH], CommandLine[MAX_PATH + 60];
    STARTUPINFOW Startup = {sizeof(Startup)};
    PROCESS_INFORMATION Child;
    COORD Size = {80, 25};
    PVOID Pty = NULL;
    HRESULT Status;
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    pGet = (PINFOEX_CALL)GetProcAddress(Kernel32, "GetConsoleScreenBufferInfoEx");
    pSet = (PINFOEX_CALL)GetProcAddress(Kernel32, "SetConsoleScreenBufferInfoEx");
    if (!pGet || !pSet)
    {
        skip("The calls are not exported\n");
        return;
    }
    if (argc >= 3)
        ExitProcess(!strcmp(argv[2], "own") ? RunOwn() : RunPty());

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCchPrintfW(CommandLine, _countof(CommandLine), L"\"%ls\" ConsoleBufferInfoEx own", FileName);
    Startup.dwFlags = STARTF_USESHOWWINDOW;
    Startup.wShowWindow = SW_HIDE;
    if (CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &Startup, &Child))
        WaitForChild(&Child, "own console");
    else
        ok(FALSE, "CreateProcess failed: %lu\n", GetLastError());

    if (!LoadPtyFunctions()) return;
    if (!CreatePipe(&InRead, &InWrite, NULL, 0) || !CreatePipe(&OutRead, &OutWrite, NULL, 1024 * 1024))
    {
        ok(FALSE, "CreatePipe failed\n");
        goto Done;
    }
    Status = CreatePty(Size, InRead, OutWrite, 0, &Pty);
    ok(Status == S_OK, "CreatePseudoConsole failed: %08lx\n", Status);
    if (Status != S_OK) goto Done;
    StringCchPrintfW(CommandLine, _countof(CommandLine), L"\"%ls\" ConsoleBufferInfoEx pty", FileName);
    if (SpawnWithPty(Pty, CommandLine, FALSE, &Child))
        WaitForChild(&Child, "pseudoconsole");
    else
        ok(FALSE, "CreateProcess with the pseudoconsole failed: %lu\n", GetLastError());
Done:
    if (Pty) ClosePty(Pty);
    if (InRead) CloseHandle(InRead);
    if (InWrite) CloseHandle(InWrite);
    if (OutRead) CloseHandle(OutRead);
    if (OutWrite) CloseHandle(OutWrite);
}
