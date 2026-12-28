/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * What a pseudoconsole keeps of its screen buffer: the lines that scroll off, a terminal that gets smaller, and a
 * program that makes its buffer smaller than the window. And the title that the terminal is told.
 */

#include "precomp.h"
#include "ConPty.h"

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

/* A program inside the pseudoconsole and the test outside tell each other with this event that it is their turn */
static WCHAR TurnName[64];
static HANDLE TurnEvent;

#define SCROLL_LINES    200

/* Runs inside the pseudoconsole: print SCROLL_LINES numbered lines, one write each, and pause
 * briefly every few lines unless Paced is off (output that outruns the terminal). */
static VOID
RunScrollHelper(BOOL Paced)
{
    HANDLE Output = GetStdHandle(STD_OUTPUT_HANDLE);
    CHAR Text[64];
    DWORD Index, Written;

    for (Index = 1; Index <= SCROLL_LINES; ++Index)
    {
        StringCchPrintfA(Text, sizeof(Text), "SCROLL%03lu\r\n", Index);
        WriteFile(Output, Text, lstrlenA(Text), &Written, NULL);
        if (Paced && !(Index % 4)) Sleep(30);
    }
    ConsoleSay("SCROLLEND\r\n");
    Sleep(500);
}

#define EARLY_LINES     300

/* Runs inside the pseudoconsole: print EARLY_LINES numbered lines at once, as the first thing the
 * process does (no pause: a terminal starts its child right after it created the pseudoconsole). */
static VOID
RunEarlyHelper(VOID)
{
    HANDLE Output = GetStdHandle(STD_OUTPUT_HANDLE);
    CHAR Text[64];
    DWORD Index, Written;

    for (Index = 1; Index <= EARLY_LINES; ++Index)
    {
        StringCchPrintfA(Text, sizeof(Text), "EARLY%03lu\r\n", Index);
        WriteFile(Output, Text, lstrlenA(Text), &Written, NULL);
    }
    ConsoleSay("EARLYEND\r\n");
    Sleep(500);
}

/* Text scrolled off a 25-row pseudoconsole must reach the terminal as lines that scroll off its
 * screen (line feeds on the last row), complete and in order, not be repainted in place: the
 * terminal keeps history only for the rows that scroll away. Output that outruns the host (many
 * rows between two looks of it) must not lose rows either. */
static VOID
CheckScrollback(PCWSTR ExePath, BOOL Paced, BOOL Resize)
{
    HANDLE InRead = NULL, InWrite = NULL, OutRead = NULL, OutWrite = NULL;
    PROCESS_INFORMATION Child;
    WCHAR Command[MAX_PATH * 2];
    COORD Size = {80, 25};
    PVOID Pty = NULL;
    HRESULT Status;
    CHAR *Text;
    DWORD Used = 0, Available, Count, Start, Seen = 0, Index, LineFeeds = 0, Last = 0, First = 0, Clears = 0;
    const CHAR *Position;

    Text = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4 * 1024 * 1024);
    if (!Text || !CreatePipe(&InRead, &InWrite, NULL, 0) || !CreatePipe(&OutRead, &OutWrite, NULL, 0))
    {
        ok(FALSE, "Setup failed\n");
        goto Done;
    }
    Status = CreatePty(Size, InRead, OutWrite, 0, &Pty);
    ok(Status == S_OK, "CreatePseudoConsole failed: %08lx\n", Status);
    if (Status != S_OK) goto Done;
    if (Resize)
    {
        /* The host re-arms the rows it keeps for the terminal when the size changes */
        COORD NewSize = {100, 30};

        Status = ResizePty(Pty, NewSize);
        ok(Status == S_OK, "ResizePseudoConsole failed: %08lx\n", Status);
        Sleep(500);
    }
    StringCchPrintfW(Command, _countof(Command), L"\"%ls\" ConPtyBuffer helper-%hs", ExePath, Paced ? "scroll" : "scrollfast");
    if (!SpawnWithPty(Pty, Command, FALSE, &Child))
    {
        ok(FALSE, "CreateProcess with the pseudoconsole failed: %lu\n", GetLastError());
        goto Done;
    }
    for (Start = GetTickCount(); GetTickCount() - Start < 60000; Sleep(10))
    {
        Available = 0;
        if (!PeekNamedPipe(OutRead, NULL, 0, NULL, &Available, NULL)) break;
        if (!Available) continue;
        if (Available > 4 * 1024 * 1024 - 1 - Used) Available = 4 * 1024 * 1024 - 1 - Used;
        if (!Available || !ReadFile(OutRead, Text + Used, Available, &Count, NULL)) break;
        Used += Count;
        Text[Used] = 0;
        /* the final repaint comes after the client's last line */
        if (strstr(Text, "SCROLLEND")) { Sleep(300); break; }
    }
    /* take what the final paint added */
    Available = 0;
    if (PeekNamedPipe(OutRead, NULL, 0, NULL, &Available, NULL) && Available &&
        Available < 4 * 1024 * 1024 - 1 - Used && ReadFile(OutRead, Text + Used, Available, &Count, NULL))
        Used += Count;
    Text[Used] = 0;

    Position = Text;
    for (Index = 1; Index <= SCROLL_LINES; ++Index)
    {
        CHAR Name[16];
        const CHAR *Found;

        StringCchPrintfA(Name, sizeof(Name), "SCROLL%03lu", Index);
        Found = strstr(Position, Name);
        if (!Found)
        {
            /* a line that is missing may still be there earlier: only the order is checked */
            continue;
        }
        if (!First) First = Index;
        Last = Index;
        ++Seen;
        Position = Found + 9;
    }
    for (Count = 0; Count < Used; ++Count)
    {
        if (Text[Count] == '\n') ++LineFeeds;
        if (!strncmp(Text + Count, "\033[2J", 4)) ++Clears;
    }
    trace("Paced=%d Resize=%d: %lu of %u lines in order (first %lu, last %lu), %lu LF, %lu clears, %lu bytes\n",
          Paced, Resize, Seen, SCROLL_LINES, First, Last, LineFeeds, Clears, Used);
    ok(Last == SCROLL_LINES, "The last line did not reach the terminal\n");
    ok(First == 1, "The first line did not reach the terminal (first seen: %lu)\n", First);
    ok(Seen == SCROLL_LINES, "Only %lu of %u scrolled lines reached the terminal in order\n", Seen, SCROLL_LINES);
    ok(LineFeeds >= SCROLL_LINES - 30, "The terminal was not scrolled by line feeds (%lu)\n", LineFeeds);
    ok(Clears <= (Resize ? 2U : 1U), "The screen was cleared %lu times while scrolling\n", Clears);
    WaitForSingleObject(Child.hProcess, 8000);
    CloseHandle(Child.hThread);
    CloseHandle(Child.hProcess);
Done:
    if (Pty) ClosePty(Pty);
    if (InRead) CloseHandle(InRead);
    if (InWrite) CloseHandle(InWrite);
    if (OutRead) CloseHandle(OutRead);
    if (OutWrite) CloseHandle(OutWrite);
    if (Text) HeapFree(GetProcessHeap(), 0, Text);
}

/* A child that prints right at its start, before the host looked at the console for the first time
 * (or after a resize, which makes the host start its picture over), must lose none of its lines:
 * the terminal keeps in its scrollback only what scrolled off its own screen. Resize: 0 none, 1 the
 * size changes just before the child starts, 2 just after, 3 many sizes in a row while it prints.
 * Late: the terminal does not read its output until the child has finished (a terminal that is
 * still starting up), so the host sits in its first write while the child prints; Late 1 also
 * resizes once the child runs, 0 does not. */
static VOID
CheckEarlyScrollback(PCWSTR ExePath, UINT Resize, BOOL Late)
{
    HANDLE InRead = NULL, InWrite = NULL, OutRead = NULL, OutWrite = NULL;
    PROCESS_INFORMATION Child;
    WCHAR Command[MAX_PATH * 2];
    COORD Size = {80, 25}, NewSize = {100, 30};
    PVOID Pty = NULL;
    HRESULT Status;
    CHAR *Text;
    DWORD Used = 0, Available, Count, Start, Seen = 0, Index, Last = 0, First = 0;
    const CHAR *Position;
    BOOL Spawned = FALSE;

    Text = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4 * 1024 * 1024);
    if (Late) Size.X = 120, Size.Y = 40;
    if (!Text || !CreatePipe(&InRead, &InWrite, NULL, 0) || !CreatePipe(&OutRead, &OutWrite, NULL, Late ? 64 : 0))
    {
        ok(FALSE, "Setup failed\n");
        goto Done;
    }
    Status = CreatePty(Size, InRead, OutWrite, 0, &Pty);
    ok(Status == S_OK, "CreatePseudoConsole failed: %08lx\n", Status);
    if (Status != S_OK) goto Done;
    if (Resize == 1) ResizePty(Pty, NewSize);
    StringCchPrintfW(Command, _countof(Command), L"\"%ls\" ConPtyBuffer helper-early", ExePath);
    if (!SpawnWithPty(Pty, Command, FALSE, &Child))
    {
        ok(FALSE, "CreateProcess with the pseudoconsole failed: %lu\n", GetLastError());
        goto Done;
    }
    Spawned = TRUE;
    if (Resize == 2) ResizePty(Pty, NewSize);
    if (Resize == 3)
    {
        /* a terminal window that settles: a burst of sizes while the child is printing */
        for (Index = 0; Index < 40; ++Index)
        {
            COORD Step = {(SHORT)(90 + (Index & 7) * 3), (SHORT)(26 + (Index & 3))};

            ResizePty(Pty, Step);
            Sleep(4);
        }
    }
    if (Late) WaitForSingleObject(Child.hProcess, 20000);
    for (Start = GetTickCount(); GetTickCount() - Start < 60000; Sleep(10))
    {
        Available = 0;
        if (!PeekNamedPipe(OutRead, NULL, 0, NULL, &Available, NULL)) break;
        if (!Available) continue;
        if (Available > 4 * 1024 * 1024 - 1 - Used) Available = 4 * 1024 * 1024 - 1 - Used;
        if (!Available || !ReadFile(OutRead, Text + Used, Available, &Count, NULL)) break;
        Used += Count;
        Text[Used] = 0;
        if (strstr(Text, "EARLYEND")) { Sleep(300); break; }
    }
    Available = 0;
    if (PeekNamedPipe(OutRead, NULL, 0, NULL, &Available, NULL) && Available &&
        Available < 4 * 1024 * 1024 - 1 - Used && ReadFile(OutRead, Text + Used, Available, &Count, NULL))
        Used += Count;
    Text[Used] = 0;

    Position = Text;
    for (Index = 1; Index <= EARLY_LINES; ++Index)
    {
        CHAR Name[16];
        const CHAR *Found;

        StringCchPrintfA(Name, sizeof(Name), "EARLY%03lu", Index);
        Found = strstr(Position, Name);
        if (!Found) continue;
        if (!First) First = Index;
        Last = Index;
        ++Seen;
        Position = Found + 8;
    }
    trace("Resize=%u Late=%d: %lu of %u early lines in order (first %lu, last %lu), %lu bytes\n",
          Resize, Late, Seen, EARLY_LINES, First, Last, Used);
    ok(Last == EARLY_LINES, "Resize=%u Late=%d: the last early line did not reach the terminal\n", Resize, Late);
    ok(First == 1, "Resize=%u Late=%d: the first early line did not reach the terminal (first seen: %lu)\n", Resize, Late, First);
    ok(Seen == EARLY_LINES, "Resize=%u Late=%d: only %lu of %u early lines reached the terminal in order\n",
       Resize, Late, Seen, EARLY_LINES);
    WaitForSingleObject(Child.hProcess, 8000);
Done:
    if (Spawned)
    {
        CloseHandle(Child.hThread);
        CloseHandle(Child.hProcess);
    }
    if (Pty) ClosePty(Pty);
    if (InRead) CloseHandle(InRead);
    if (InWrite) CloseHandle(InWrite);
    if (OutRead) CloseHandle(OutRead);
    if (OutWrite) CloseHandle(OutWrite);
    if (Text) HeapFree(GetProcessHeap(), 0, Text);
}

#define SHRINK_LINES    60

/* Runs inside the pseudoconsole: print more lines than it has rows, then stay until the new size is there */
static VOID
RunShrinkHelper(VOID)
{
    HANDLE Output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL);
    CONSOLE_SCREEN_BUFFER_INFO Before, Now;
    CHAR Text[32];
    DWORD Index;

    GetConsoleScreenBufferInfo(Output, &Before);

    for (Index = 1; Index <= SHRINK_LINES; ++Index)
    {
        StringCchPrintfA(Text, sizeof(Text), "SHRINK%03lu\r\n", Index);
        ConsoleSay(Text);
    }
    ConsoleSay("SHRINKEND\r\n");
    for (Index = 0; Index < 600; ++Index)
    {
        Sleep(50);
        if (!GetConsoleScreenBufferInfo(Output, &Now) || Now.dwSize.Y != Before.dwSize.Y) break;
    }
    /* The picture of the new size must reach the terminal */
    Sleep(1500);
    CloseHandle(Output);
}

/* Adds what the terminal gets to Data until Text is in it (or Timeout), and what comes shortly after */
static BOOL
CollectUntil(HANDLE Output, CHAR *Data, DWORD Size, DWORD *Used, PCSTR Text, DWORD Timeout)
{
    DWORD Start = GetTickCount(), Available, Count, Limit = Timeout;
    BOOL Found = FALSE;

    for (; GetTickCount() - Start < Limit; Sleep(10))
    {
        Available = 0;
        if (!PeekNamedPipe(Output, NULL, 0, NULL, &Available, NULL)) break;
        if (!Available) continue;
        Available = min(Available, Size - 1 - *Used);
        if (!Available || !ReadFile(Output, Data + *Used, Available, &Count, NULL)) break;
        *Used += Count;
        Data[*Used] = 0;
        if (!Found && strstr(Data, Text))
        {
            Found = TRUE;
            Start = GetTickCount();
            Limit = 500;
        }
    }
    return Found;
}

/* A terminal that gets lower keeps showing what was printed last: the rows at the top go, not the ones at the
 * cursor. The same when it gets narrower too. */
static VOID
CheckShrink(PCWSTR ExePath, SHORT Width, SHORT Height)
{
    static CHAR Data[65536];
    static WCHAR Screen[WIDE_ROWS][WIDE_COLUMNS];
    HANDLE InRead = NULL, InWrite = NULL, OutRead = NULL, OutWrite = NULL;
    PROCESS_INFORMATION Child;
    WCHAR Command[MAX_PATH * 2], Names[WIDE_ROWS][16];
    const WCHAR *Rows[WIDE_ROWS];
    COORD Size = {80, 25}, NewSize;
    PVOID Pty = NULL;
    HRESULT Status;
    DWORD Used = 0;
    SHORT Row;

    if (!CreatePipe(&InRead, &InWrite, NULL, 0) || !CreatePipe(&OutRead, &OutWrite, NULL, 0))
    {
        ok(FALSE, "CreatePipe failed\n");
        goto Done;
    }
    Status = CreatePty(Size, InRead, OutWrite, 0, &Pty);
    ok(Status == S_OK, "CreatePseudoConsole failed: %08lx\n", Status);
    if (Status != S_OK) goto Done;
    StringCchPrintfW(Command, _countof(Command), L"\"%ls\" ConPtyBuffer helper-shrink", ExePath);
    if (!SpawnWithPty(Pty, Command, FALSE, &Child))
    {
        ok(FALSE, "CreateProcess with the pseudoconsole failed: %lu\n", GetLastError());
        goto Done;
    }
    ok(CollectUntil(OutRead, Data, sizeof(Data), &Used, "SHRINKEND", TEXT_TIMEOUT), "The lines did not reach the terminal\n");

    /* The picture starts over with the new size */
    Used = 0;
    Data[0] = 0;
    NewSize.X = Width;
    NewSize.Y = Height;
    Status = ResizePty(Pty, NewSize);
    ok(Status == S_OK, "ResizePseudoConsole failed: %08lx\n", Status);
    CollectUntil(OutRead, Data, sizeof(Data), &Used, "SHRINKEND", 5000);
    WideClearScreen(Screen);
    WideScreenFeed(Screen, (const UCHAR *)Data, Used);

    /* The cursor is on the empty last row, the end mark above it, and the last lines above that */
    ZeroMemory(Rows, sizeof(Rows));
    for (Row = 0; Row < Height - 2; ++Row)
    {
        StringCchPrintfW(Names[Row], _countof(Names[Row]), L"SHRINK%03d", SHRINK_LINES - (Height - 2) + 1 + Row);
        Rows[Row] = Names[Row];
    }
    Rows[Height - 2] = L"SHRINKEND";
    WideCheckScreen(Screen, Rows, Width < 80 ? "after the terminal got narrower and lower" : "after the terminal got lower");

    WaitForSingleObject(Child.hProcess, 10000);
    CloseHandle(Child.hThread);
    CloseHandle(Child.hProcess);
Done:
    if (Pty) ClosePty(Pty);
    if (InRead) CloseHandle(InRead);
    if (InWrite) CloseHandle(InWrite);
    if (OutRead) CloseHandle(OutRead);
    if (OutWrite) CloseHandle(OutWrite);
}

/* Sets the size of the buffer and looks at buffer, window and cursor afterwards (Cursor -1: any) */
static BOOL
BufferBecomes(HANDLE Output, SHORT Columns, SHORT Rows, SHORT WindowRows, SHORT CursorRow)
{
    CONSOLE_SCREEN_BUFFER_INFO Info;
    COORD Size;

    Size.X = Columns;
    Size.Y = Rows;
    if (!SetConsoleScreenBufferSize(Output, Size) || !GetConsoleScreenBufferInfo(Output, &Info)) return FALSE;
    return Info.dwSize.X == Columns && Info.dwSize.Y == Rows &&
           Info.srWindow.Left == 0 && Info.srWindow.Top == 0 &&
           Info.srWindow.Right == 79 && Info.srWindow.Bottom == WindowRows - 1 &&
           (CursorRow == -1 || (Info.dwCursorPosition.X == 0 && Info.dwCursorPosition.Y == CursorRow));
}

static BOOL
RowHas(HANDLE Output, SHORT Row, PCSTR Text)
{
    CHAR Cells[16];
    COORD From;
    DWORD Count = 0;

    From.X = 0;
    From.Y = Row;
    return ReadConsoleOutputCharacterA(Output, Cells, (DWORD)strlen(Text), From, &Count) &&
           Count == strlen(Text) && !memcmp(Cells, Text, Count);
}

/*
 * Runs inside a pseudoconsole of 80x25: the program makes its buffer lower than the window. Windows 10 22H2 measured:
 * it works, what was printed last stays, and the window keeps its size until the program sets it. The exit code is the
 * step that failed.
 */
static UINT
RunLowBufferHelper(VOID)
{
    HANDLE Output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL);
    HANDLE Second;
    SMALL_RECT Window = {0, 0, 79, 14};
    COORD Below = {0, 20}, Inside = {0, 5};
    CHAR Text[32];
    DWORD Index, Count;

    for (Index = 1; Index <= 40; ++Index)
    {
        StringCchPrintfA(Text, sizeof(Text), "LOWBUF%03lu\r\n", Index);
        ConsoleSay(Text);
    }

    /* A buffer that is not shown */
    Second = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, 0, NULL, CONSOLE_TEXTMODE_BUFFER, NULL);
    if (Second == INVALID_HANDLE_VALUE) return 1;
    for (Index = 1; Index <= 40; ++Index)
    {
        StringCchPrintfA(Text, sizeof(Text), "SECOND%03lu\r\n", Index);
        WriteFile(Second, Text, (DWORD)strlen(Text), &Count, NULL);
    }
    if (!BufferBecomes(Second, 80, 15, 25, 14)) return 2;
    if (!RowHas(Second, 0, "SECOND027") || !RowHas(Second, 13, "SECOND040")) return 3;
    CloseHandle(Second);

    if (!BufferBecomes(Output, 80, 15, 25, 14)) return 4;
    if (!RowHas(Output, 0, "LOWBUF027") || !RowHas(Output, 13, "LOWBUF040")) return 5;
    SetLastError(0xdeadbeef);
    if (SetConsoleCursorPosition(Output, Below) || GetLastError() != ERROR_INVALID_PARAMETER) return 6;
    if (!SetConsoleCursorPosition(Output, Inside)) return 7;
    if (!BufferBecomes(Output, 80, 20, 25, 5)) return 8;
    if (!BufferBecomes(Output, 80, 25, 25, 5)) return 9;
    if (!BufferBecomes(Output, 80, 35, 25, 5)) return 10;
    if (!RowHas(Output, 13, "LOWBUF040")) return 11;

    /* With a window of the size of the buffer the window stays lower when the buffer grows */
    if (!BufferBecomes(Output, 80, 15, 25, 5)) return 12;
    if (!SetConsoleWindowInfo(Output, TRUE, &Window)) return 13;
    if (!BufferBecomes(Output, 80, 25, 15, 5)) return 14;
    return 0;
}

/* The same, then the terminal gets another size: window and buffer take it, and the rows stay where they are */
static UINT
RunLowResizeHelper(VOID)
{
    HANDLE Output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL);
    CONSOLE_SCREEN_BUFFER_INFO Info;
    CHAR Text[32];
    DWORD Index, Start;

    for (Index = 1; Index <= 40; ++Index)
    {
        StringCchPrintfA(Text, sizeof(Text), "LOWBUF%03lu\r\n", Index);
        ConsoleSay(Text);
    }
    if (!BufferBecomes(Output, 80, 15, 25, 14)) return 1;
    SetEvent(TurnEvent);
    for (Start = GetTickCount(); GetTickCount() - Start < TEXT_TIMEOUT; Sleep(10))
    {
        if (!GetConsoleScreenBufferInfo(Output, &Info)) return 2;
        if (Info.dwSize.X == 100 && Info.dwSize.Y == 30 && Info.srWindow.Right == 99 && Info.srWindow.Bottom == 29) break;
    }
    if (Info.dwSize.X != 100 || Info.dwSize.Y != 30) return 3;
    if (Info.srWindow.Left != 0 || Info.srWindow.Top != 0 || Info.srWindow.Right != 99 || Info.srWindow.Bottom != 29) return 4;
    if (Info.dwCursorPosition.X != 0 || Info.dwCursorPosition.Y != 14) return 5;
    if (!RowHas(Output, 0, "LOWBUF027") || !RowHas(Output, 13, "LOWBUF040")) return 6;
    return 0;
}

/*
 * Puts a character that nothing else here writes into the first cell, and waits until the test has seen it on the
 * terminal. The cursor does not move: in a buffer of one cell a character that is written scrolls away at once.
 */
static BOOL
Painted(HANDLE Output, CHAR Mark)
{
    COORD First = {0, 0};
    DWORD Written;

    return WriteConsoleOutputCharacterA(Output, &Mark, 1, First, &Written) && Written == 1 &&
           WaitForSingleObject(TurnEvent, TEXT_TIMEOUT) == WAIT_OBJECT_0;
}

#define NARROW_MARKS    "{|}~^@"

/* The same with buffers narrower than the window, and with one row and one cell: the console must go on */
static UINT
RunNarrowBufferHelper(VOID)
{
    static const COORD Sizes[] = {{60, 25}, {60, 15}, {80, 1}, {1, 1}, {79, 24}};
    HANDLE Output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL);
    HANDLE Second;
    DWORD Index;

    for (Index = 0; Index < _countof(Sizes); ++Index)
    {
        ConsoleSay("before\r\n");
        if (!BufferBecomes(Output, Sizes[Index].X, Sizes[Index].Y, 25, -1)) return 10 * Index + 1;
        ConsoleSay("a line that is longer than sixty columns, so that it takes a second row in the narrow buffer\r\n");
        if (!Painted(Output, NARROW_MARKS[Index])) return 10 * Index + 3;
        if (!BufferBecomes(Output, 80, 25, 25, -1)) return 10 * Index + 2;
    }
    Second = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                       CONSOLE_TEXTMODE_BUFFER, NULL);
    if (Second == INVALID_HANDLE_VALUE) return 91;
    if (!BufferBecomes(Second, 60, 15, 25, 0)) return 92;
    if (!SetConsoleActiveScreenBuffer(Second)) return 93;
    if (!Painted(Second, NARROW_MARKS[_countof(Sizes)])) return 94;
    if (!SetConsoleActiveScreenBuffer(Output)) return 95;
    CloseHandle(Second);
    return 0;
}

#define SECOND_MARKS    "{|}~^@`$"

/*
 * The terminal shows the active screen buffer however it is shared (Windows 10 22H2 measured), and other programs can
 * open it only as it is shared.
 */
static UINT
RunSecondBufferHelper(VOID)
{
    static const DWORD Shares[] = {0, FILE_SHARE_READ, FILE_SHARE_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE};
    HANDLE Output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL);
    HANDLE Second, Other;
    DWORD Index, Error;

    for (Index = 0; Index < _countof(Shares); ++Index)
    {
        Second = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, Shares[Index], NULL, CONSOLE_TEXTMODE_BUFFER, NULL);
        if (Second == INVALID_HANDLE_VALUE) return 10 * Index + 1;
        if (!SetConsoleActiveScreenBuffer(Second)) return 10 * Index + 2;
        if (!Painted(Second, SECOND_MARKS[2 * Index])) return 10 * Index + 3;
        SetLastError(0xdeadbeef);
        Other = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, 0, NULL);
        Error = GetLastError();
        if (Index == _countof(Shares) - 1)
        {
            if (Other == INVALID_HANDLE_VALUE) return 10 * Index + 4;
            CloseHandle(Other);
        }
        else if (Other != INVALID_HANDLE_VALUE || Error != ERROR_SHARING_VIOLATION) return 10 * Index + 5;
        if (!Painted(Second, SECOND_MARKS[2 * Index + 1])) return 10 * Index + 6;
        if (!SetConsoleActiveScreenBuffer(Output)) return 10 * Index + 7;
        CloseHandle(Second);
    }
    return 0;
}

static VOID
CheckBufferBelowWindow(PCWSTR ExePath, PCSTR Mode, PCSTR End, PCSTR Marks, BOOL Resize)
{
    HANDLE InRead = NULL, InWrite = NULL, OutRead = NULL, OutWrite = NULL;
    PROCESS_INFORMATION Child;
    WCHAR Command[MAX_PATH * 2];
    COORD Size = {80, 25};
    PVOID Pty = NULL;
    HRESULT Status;
    DWORD ExitCode = 0xdeadbeef;

    if (!CreatePipe(&InRead, &InWrite, NULL, 0) || !CreatePipe(&OutRead, &OutWrite, NULL, 0))
    {
        ok(FALSE, "CreatePipe failed\n");
        goto Done;
    }
    Status = CreatePty(Size, InRead, OutWrite, 0, &Pty);
    ok(Status == S_OK, "CreatePseudoConsole failed: %08lx\n", Status);
    if (Status != S_OK) goto Done;
    StringCchPrintfW(Command, _countof(Command), L"\"%ls\" ConPtyBuffer %hs %ls", ExePath, Mode, TurnName);
    if (!SpawnWithPty(Pty, Command, FALSE, &Child))
    {
        ok(FALSE, "CreateProcess with the pseudoconsole failed: %lu\n", GetLastError());
        goto Done;
    }
    for (; *Marks; ++Marks)
    {
        CHAR Mark[2] = {*Marks, 0};

        if (!WaitForText(OutRead, Mark, TEXT_TIMEOUT))
        {
            ok(FALSE, "%s: the text before '%s' did not reach the terminal\n", Mode, Mark);
            break;
        }
        SetEvent(TurnEvent);
    }
    if (Resize)
    {
        COORD NewSize = {100, 30};

        ok(WaitForSingleObject(TurnEvent, TEXT_TIMEOUT) == WAIT_OBJECT_0, "%s: the buffer did not get lower\n", Mode);
        Status = ResizePty(Pty, NewSize);
        ok(Status == S_OK, "ResizePseudoConsole failed: %08lx\n", Status);
    }
    ok(WaitForText(OutRead, End, TEXT_TIMEOUT), "%s: the last line did not reach the terminal\n", Mode);
    WaitForSingleObject(Child.hProcess, 8000);
    GetExitCodeProcess(Child.hProcess, &ExitCode);
    ok(ExitCode == 0, "%s: step %lu failed\n", Mode, ExitCode);
    CloseHandle(Child.hThread);
    CloseHandle(Child.hProcess);
Done:
    if (Pty) ClosePty(Pty);
    if (InRead) CloseHandle(InRead);
    if (InWrite) CloseHandle(InWrite);
    if (OutRead) CloseHandle(OutRead);
    if (OutWrite) CloseHandle(OutWrite);
}

/* Titles, and what the terminal gets for them (Windows 10 22H2 measured). NULL: nothing */
#define LONG_TITLE "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz"
#define WIDEN2(Text) L##Text
#define WIDEN(Text) WIDEN2(Text)
static const struct
{
    PCWSTR Title;
    PCSTR Sent;
} Titles[] =
{
    { L"TITLE ONE", "TITLE ONE" },
    { L"TITLE ONE", NULL },
    { L"", "" },
    { L"Gr\x00fc\x00df" L"e \x65e5\x672c", "Gr\xc3\xbc\xc3\x9f" "e \xe6\x97\xa5\xe6\x9c\xac" },
    { L"a\ab", "ab" },
    { L"a\x1b]0;x\ab", "a]0;xb" },
    { L"a\r\n\tb", "ab" },
    { L"a\x009c" L"b\x007f" L"c\x0001" L"d", "a\xc2\x9c" "b\x7f" "cd" },
    { WIDEN(LONG_TITLE), LONG_TITLE },
    { L"  spaces  ", "  spaces  " },
    { L"\x1b]2;BY SEQUENCE\a", "BY SEQUENCE" }, /* written to the console */
};

/* Runs inside a pseudoconsole: one title after another. The exit code is the step that failed. */
static UINT
RunTitleHelper(VOID)
{
    HANDLE Output = GetStdHandle(STD_OUTPUT_HANDLE);
    WCHAR Title[MAX_PATH], Own[MAX_PATH];
    CHAR Text[32];
    DWORD Index, Mode, Written;

    /* A program that was started without a title: its path */
    GetModuleFileNameW(NULL, Own, _countof(Own));
    if (!GetConsoleTitleW(Title, _countof(Title)) || _wcsicmp(Title, Own)) return 90;
    ConsoleSay("TITLESTART");
    if (WaitForSingleObject(TurnEvent, TEXT_TIMEOUT) != WAIT_OBJECT_0) return 91;
    for (Index = 0; Index < _countof(Titles); ++Index)
    {
        if (Index == _countof(Titles) - 1)
        {
            if (!GetConsoleMode(Output, &Mode) ||
                !SetConsoleMode(Output, Mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) ||
                !WriteConsoleW(Output, Titles[Index].Title, lstrlenW(Titles[Index].Title), &Written, NULL))
                return Index + 1;
        }
        else if (!SetConsoleTitleW(Titles[Index].Title)) return Index + 1;
        StringCchPrintfA(Text, sizeof(Text), "TITLESTEP%02lu\r\n", Index);
        ConsoleSay(Text);
        if (WaitForSingleObject(TurnEvent, TEXT_TIMEOUT) != WAIT_OBJECT_0) return 50 + Index;
    }
    return 0;
}

/* The title sequences in what the terminal got, one after another in Found; returns how many */
static DWORD
FindTitles(const CHAR *Data, CHAR *Found, DWORD Size)
{
    const CHAR *Start, *End;
    DWORD Count = 0;

    Found[0] = 0;
    for (Start = strstr(Data, "\033]0;"); Start; Start = strstr(End, "\033]0;"))
    {
        Start += 4;
        End = strchr(Start, '\a');
        if (!End) return Count + 100;
        StringCchCatNA(Found, Size, Start, End - Start);
        ++Count;
    }
    return Count;
}

static VOID
CheckTitles(PCWSTR ExePath)
{
    static CHAR Data[65536];
    HANDLE InRead = NULL, InWrite = NULL, OutRead = NULL, OutWrite = NULL;
    PROCESS_INFORMATION Child;
    WCHAR Command[MAX_PATH * 2];
    CHAR Found[600], Path[MAX_PATH], Text[32];
    COORD Size = {80, 25};
    PVOID Pty = NULL;
    HRESULT Status;
    DWORD Index, Count, Used = 0, ExitCode = 0xdeadbeef;
    BOOL Came;

    if (!CreatePipe(&InRead, &InWrite, NULL, 0) || !CreatePipe(&OutRead, &OutWrite, NULL, 0))
    {
        ok(FALSE, "CreatePipe failed\n");
        goto Done;
    }
    Status = CreatePty(Size, InRead, OutWrite, 0, &Pty);
    ok(Status == S_OK, "CreatePseudoConsole failed: %08lx\n", Status);
    if (Status != S_OK) goto Done;
    StringCchPrintfW(Command, _countof(Command), L"\"%ls\" ConPtyBuffer helper-title %ls", ExePath, TurnName);
    if (!SpawnWithPty(Pty, Command, FALSE, &Child))
    {
        ok(FALSE, "CreateProcess with the pseudoconsole failed: %lu\n", GetLastError());
        goto Done;
    }

    /* The title of the program, not one of the host before it */
    Data[0] = 0;
    Came = CollectUntil(OutRead, Data, sizeof(Data), &Used, "TITLESTART", TEXT_TIMEOUT);
    ok(Came, "The program did not start with its path as the title\n");
    Count = FindTitles(Data, Found, sizeof(Found));
    WideCharToMultiByte(CP_UTF8, 0, ExePath, -1, Path, sizeof(Path), NULL, NULL);
    ok(Count == 1 && !_stricmp(Found, Path), "At the start: %lu titles, '%s'\n", Count, Found);
    SetEvent(TurnEvent);

    for (Index = 0; Came && Index < _countof(Titles); ++Index)
    {
        Used = 0;
        Data[0] = 0;
        StringCchPrintfA(Text, sizeof(Text), "TITLESTEP%02lu", Index);
        Came = CollectUntil(OutRead, Data, sizeof(Data), &Used, Text, TEXT_TIMEOUT);
        ok(Came, "Step %lu did not come\n", Index);
        if (!Came) break;
        Count = FindTitles(Data, Found, sizeof(Found));
        ok(Count == (Titles[Index].Sent ? 1 : 0) && !strcmp(Found, Titles[Index].Sent ? Titles[Index].Sent : ""),
           "Title %lu: sent %lu times, '%s'\n", Index, Count, Found);
        ok(!Count || strstr(Data, "\033]0;") < strstr(Data, "TITLESTEP"), "Title %lu: sent after the text\n", Index);
        SetEvent(TurnEvent);
    }
    WaitForSingleObject(Child.hProcess, 8000);
    GetExitCodeProcess(Child.hProcess, &ExitCode);
    ok(ExitCode == 0, "Step %lu failed\n", ExitCode);
    CloseHandle(Child.hThread);
    CloseHandle(Child.hProcess);
Done:
    if (Pty) ClosePty(Pty);
    if (InRead) CloseHandle(InRead);
    if (InWrite) CloseHandle(InWrite);
    if (OutRead) CloseHandle(OutRead);
    if (OutWrite) CloseHandle(OutWrite);
}

START_TEST(ConPtyBuffer)
{
    PSTR *argv;
    int argc = winetest_get_mainargs(&argv);
    PCSTR Mode = argc >= 3 ? argv[2] : "";
    WCHAR ExePath[MAX_PATH];

    if (!strcmp(Mode, "helper-scroll") || !strcmp(Mode, "helper-scrollfast"))
    {
        RunScrollHelper(!strcmp(Mode, "helper-scroll"));
        return;
    }
    if (!strcmp(Mode, "helper-early"))
    {
        RunEarlyHelper();
        return;
    }
    if (!strcmp(Mode, "helper-shrink"))
    {
        RunShrinkHelper();
        return;
    }
    if (argc >= 4)
    {
        UINT Step = 99;

        TurnEvent = OpenEventA(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, argv[3]);
        if (!TurnEvent) ExitProcess(98);
        if (!strcmp(Mode, "helper-lowbuffer"))
            Step = RunLowBufferHelper();
        else if (!strcmp(Mode, "helper-lowresize"))
            Step = RunLowResizeHelper();
        else if (!strcmp(Mode, "helper-narrowbuffer"))
            Step = RunNarrowBufferHelper();
        else if (!strcmp(Mode, "helper-secondbuffer"))
            Step = RunSecondBufferHelper();
        else if (!strcmp(Mode, "helper-title"))
            Step = RunTitleHelper();
        ConsoleSay("BUFFEREND\r\n");
        ExitProcess(Step);
    }

    if (!LoadPtyFunctions()) return;
    GetModuleFileNameW(NULL, ExePath, _countof(ExePath));
    CheckScrollback(ExePath, TRUE, FALSE);
    CheckScrollback(ExePath, FALSE, FALSE);
    CheckScrollback(ExePath, FALSE, TRUE);
    CheckEarlyScrollback(ExePath, 0, FALSE);
    CheckEarlyScrollback(ExePath, 1, FALSE);
    CheckEarlyScrollback(ExePath, 2, FALSE);
    CheckEarlyScrollback(ExePath, 3, FALSE);
    CheckEarlyScrollback(ExePath, 0, TRUE);
    CheckEarlyScrollback(ExePath, 1, TRUE);
    CheckShrink(ExePath, 80, 15);
    CheckShrink(ExePath, 60, 15);

    StringCchPrintfW(TurnName, _countof(TurnName), L"ConPtyBuffer%lu", GetCurrentProcessId());
    TurnEvent = CreateEventW(NULL, FALSE, FALSE, TurnName);
    ok(TurnEvent != NULL, "CreateEvent failed: %lu\n", GetLastError());
    if (!TurnEvent) return;
    CheckBufferBelowWindow(ExePath, "helper-lowbuffer", "BUFFEREND", "", FALSE);
    CheckBufferBelowWindow(ExePath, "helper-lowresize", "BUFFEREND", "", TRUE);
    /* Windows 10 22H2 takes these sizes too, but its console stops working at the next output (measured) */
    if (is_reactos())
        CheckBufferBelowWindow(ExePath, "helper-narrowbuffer", "BUFFEREND", NARROW_MARKS, FALSE);
    /* So does it after a buffer that is not shared was shown (measured) */
    if (is_reactos())
        CheckBufferBelowWindow(ExePath, "helper-secondbuffer", "BUFFEREND", SECOND_MARKS, FALSE);
    CheckTitles(ExePath);
    CloseHandle(TurnEvent);
}
