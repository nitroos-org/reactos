/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The terminal of a pseudoconsole is told the rows of the console window when a program changes them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include "ConPty.h"

#define FIRST_LINES     40
#define LINES           50
#define STEP_TIMEOUT    10000
#define SHARE_ALL       (FILE_SHARE_READ | FILE_SHARE_WRITE)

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
static HANDLE TurnEvent;
static CHAR Data[1024 * 1024];
static DWORD Used;

/* What the test waits for before the program goes on: a size that the terminal is told, or a text */
typedef struct _STEP
{
    int Rows;
    PCSTR Text;
    int Resize;     /* the terminal takes these rows then */
} STEP;

/* A program changes the size. Measured on Windows 10 22H2: only another number of rows is told, and only once */
static const STEP ProgramSteps[] =
{
    { 0, "SIZE040" }, { 24 }, { 23 }, { 0, "SAMEROWS" }, { 25 }, { 14 }, { 0, "SIZE050" }, { 24 },
    { 0, "OTHERBUFFER" }, { 15 }, { 0, "BUFFERONLY" }, { 25 }, { 0, "PROGRAMEND" }
};

/* The terminal changes the size too, and takes the sizes that it is told */
static const STEP TerminalSteps[] =
{
    { 0, "READYTEXT", 20 }, { 0, "TERMINALROWS" }, { 15, NULL, 15 }, { 20, NULL, 20 }, { 0, "ABOVETERMINAL" },
    { 0, "OTHERWIDTH" }, { 0, "TERMINALEND" }
};

/* Runs inside the pseudoconsole: the number of rows of the window after the call */
static int
SetRows(HANDLE Output, SHORT Rows)
{
    INFOEX Info = {sizeof(Info)};

    if (!pGet(Output, &Info)) return -1;
    Info.dwSize.Y = Info.dwMaximumWindowSize.Y = Rows;
    /* The call takes Bottom - Top for the number of rows */
    Info.srWindow.Bottom = Info.srWindow.Top + Rows;
    if (!pSet(Output, &Info) || !pGet(Output, &Info)) return -1;
    return Info.srWindow.Bottom - Info.srWindow.Top + 1;
}

static BOOL
Turn(VOID)
{
    return WaitForSingleObject(TurnEvent, TEXT_TIMEOUT) == WAIT_OBJECT_0;
}

static BOOL
Say(PCSTR Text)
{
    ConsoleSay(Text);
    ConsoleSay("\r\n");
    return Turn();
}

static VOID
WriteLines(int First, int Last)
{
    CHAR Text[16];

    for (; First <= Last; ++First)
    {
        StringCchPrintfA(Text, _countof(Text), "SIZE%03d\r\n", First);
        ConsoleSay(Text);
    }
}

/* The exit code of the programs is the line of the step that failed */
#define CHECK(Condition) do { if (!(Condition)) return __LINE__; } while (0)

static UINT
RunProgram(VOID)
{
    HANDLE Output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, SHARE_ALL, NULL, OPEN_EXISTING, 0, NULL);
    CONSOLE_SCREEN_BUFFER_INFO Info;
    SMALL_RECT Window = {0, 0, 79, 14};
    COORD Size = {80, 15};
    HANDLE Second;

    WriteLines(1, FIRST_LINES);
    CHECK(Turn());
    CHECK(SetRows(Output, 24) == 24 && Turn());
    CHECK(SetRows(Output, 23) == 23 && Turn());
    CHECK(SetRows(Output, 23) == 23 && Say("SAMEROWS"));
    CHECK(SetRows(Output, 25) == 25 && Turn());
    CHECK(SetRows(Output, 14) == 14 && Turn());
    /* They scroll in the lower window */
    WriteLines(FIRST_LINES + 1, LINES);
    CHECK(Turn());
    CHECK(SetRows(Output, 24) == 24 && Turn());

    /* A buffer that is not shown */
    Second = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, SHARE_ALL, NULL, CONSOLE_TEXTMODE_BUFFER, NULL);
    CHECK(Second != INVALID_HANDLE_VALUE);
    CHECK(SetRows(Second, 20) == 20 && Say("OTHERBUFFER"));
    CloseHandle(Second);

    /* The older calls. A larger buffer leaves the window as it is */
    CHECK(SetConsoleScreenBufferSize(Output, Size) && SetConsoleWindowInfo(Output, TRUE, &Window) && Turn());
    Size.Y = 25;
    CHECK(SetConsoleScreenBufferSize(Output, Size));
    CHECK(GetConsoleScreenBufferInfo(Output, &Info) && Info.dwSize.Y == 25 && Info.srWindow.Bottom == 14);
    CHECK(Say("BUFFERONLY"));
    CHECK(SetRows(Output, 25) == 25 && Turn());
    CHECK(Say("PROGRAMEND"));
    CloseHandle(Output);
    return 0;
}

static UINT
RunTerminal(VOID)
{
    HANDLE Output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, SHARE_ALL, NULL, OPEN_EXISTING, 0, NULL);
    CONSOLE_SCREEN_BUFFER_INFO Info;
    SMALL_RECT Window = {0, 0, 59, 9};
    COORD Size = {80, 40};
    DWORD Start = GetTickCount();

    CHECK(Say("READYTEXT"));
    do
    {
        Sleep(10);
        CHECK(GetConsoleScreenBufferInfo(Output, &Info) && GetTickCount() - Start < TEXT_TIMEOUT);
    } while (Info.dwSize.Y != 20 || Info.srWindow.Bottom != 19);
    CHECK(Say("TERMINALROWS"));
    CHECK(SetRows(Output, 15) == 15 && Turn());
    CHECK(SetRows(Output, 20) == 20 && Turn());

    /* Not measured, ours only: nothing is told of a window with more rows than the terminal has, or with other columns */
    if (is_reactos())
    {
        CHECK(SetConsoleScreenBufferSize(Output, Size));
        Window.Right = 79;
        Window.Bottom = 29;
        SetConsoleWindowInfo(Output, TRUE, &Window);
    }
    CHECK(Say("ABOVETERMINAL"));
    if (is_reactos())
    {
        Window.Right = 59;
        Window.Bottom = 9;
        CHECK(SetConsoleWindowInfo(Output, TRUE, &Window));
    }
    CHECK(Say("OTHERWIDTH"));
    CHECK(Say("TERMINALEND"));
    CloseHandle(Output);
    return 0;
}

/* A terminal that keeps the rows that scroll away. It takes the size that it is told, or not */
typedef struct _TERMINAL
{
    BOOL Takes;
    int Rows, Row, Column;
    CHAR Screen[WIDE_ROWS][WIDE_COLUMNS];
    int Kept;
    CHAR History[LINES * 4][WIDE_COLUMNS];
} TERMINAL;

static VOID
Scroll(TERMINAL *Terminal)
{
    if (Terminal->Kept < _countof(Terminal->History))
        memcpy(Terminal->History[Terminal->Kept++], Terminal->Screen[0], WIDE_COLUMNS);
    memmove(Terminal->Screen[0], Terminal->Screen[1], (WIDE_ROWS - 1) * WIDE_COLUMNS);
    memset(Terminal->Screen[Terminal->Rows - 1], ' ', WIDE_COLUMNS);
}

static VOID
Feed(TERMINAL *Terminal, const CHAR *Text, DWORD Length)
{
    DWORD Index;

    memset(Terminal->Screen, ' ', sizeof(Terminal->Screen));
    for (Index = 0; Index < Length; ++Index)
    {
        CHAR Character = Text[Index];

        if (Character == '\033' && Index + 1 < Length && Text[Index + 1] == ']')
        {
            while (Index < Length && Text[Index] != '\a') ++Index;
        }
        else if (Character == '\033' && Index + 1 < Length && Text[Index + 1] == '[')
        {
            int Params[4] = {0}, Count = 0;

            for (Index += 2; Index < Length && !(Text[Index] >= 0x40 && Text[Index] <= 0x7E); ++Index)
            {
                if (Text[Index] >= '0' && Text[Index] <= '9' && Count < 4)
                    Params[Count] = Params[Count] * 10 + Text[Index] - '0';
                else if (Text[Index] == ';')
                    ++Count;
            }
            if (Index >= Length) break;
            if (Text[Index] == 'J' && Params[0] == 2)
                memset(Terminal->Screen, ' ', sizeof(Terminal->Screen));
            else if (Text[Index] == 'J' && Params[0] == 0)
            {
                memset(&Terminal->Screen[Terminal->Row][Terminal->Column], ' ', WIDE_COLUMNS - Terminal->Column);
                memset(Terminal->Screen[Terminal->Row + 1], ' ', (WIDE_ROWS - 1 - Terminal->Row) * WIDE_COLUMNS);
            }
            else if (Text[Index] == 'H')
            {
                Terminal->Row = min(max(Params[0], 1), Terminal->Rows) - 1;
                Terminal->Column = min(max(Params[1], 1), WIDE_COLUMNS) - 1;
            }
            else if (Text[Index] == 'K')
                memset(&Terminal->Screen[Terminal->Row][Terminal->Column], ' ', WIDE_COLUMNS - Terminal->Column);
            else if (Text[Index] == 't' && Params[0] == 8 && Terminal->Takes && Params[1] >= 1 && Params[1] <= WIDE_ROWS)
            {
                /* Lower: the rows below the cursor go first, then those at the top */
                while (Terminal->Row >= Params[1])
                {
                    Scroll(Terminal);
                    --Terminal->Row;
                }
                Terminal->Rows = Params[1];
                memset(Terminal->Screen[Terminal->Rows], ' ', (WIDE_ROWS - Terminal->Rows) * WIDE_COLUMNS);
            }
        }
        else if (Character == '\r')
            Terminal->Column = 0;
        else if (Character == '\n')
        {
            if (Terminal->Row == Terminal->Rows - 1)
                Scroll(Terminal);
            else
                ++Terminal->Row;
        }
        else if ((UCHAR)Character >= ' ' && Terminal->Column < WIDE_COLUMNS)
            Terminal->Screen[Terminal->Row][Terminal->Column++] = Character;
    }
}

/* Every line of the program is in the terminal once, in its history or on its screen, and in order */
static VOID
CheckLines(BOOL Takes)
{
    static TERMINAL Terminal;
    CHAR Text[16];
    int Row, Next = 1, Wrong = 0;

    ZeroMemory(&Terminal, sizeof(Terminal));
    Terminal.Takes = Takes;
    Terminal.Rows = WIDE_ROWS;
    Feed(&Terminal, Data, Used);
    for (Row = 0; Row < Terminal.Kept + WIDE_ROWS; ++Row)
    {
        const CHAR *Line = Row < Terminal.Kept ? Terminal.History[Row] : Terminal.Screen[Row - Terminal.Kept];

        if (memcmp(Line, "SIZE", 4)) continue;
        StringCchPrintfA(Text, _countof(Text), "SIZE%03d", Next);
        if (memcmp(Line, Text, 7))
        {
            if (!Wrong++)
                ok(FALSE, "A terminal that %s the size has %.7s where %s belongs\n", Takes ? "takes" : "ignores", Line, Text);
        }
        else
            ++Next;
    }
    ok(Next == LINES + 1 && !Wrong, "A terminal that %s the size has %d of %d lines, %d wrong\n",
       Takes ? "takes" : "ignores", Next - 1, LINES, Wrong);
}

static VOID
Receive(HANDLE Output)
{
    DWORD Available = 0, Count;

    if (!PeekNamedPipe(Output, NULL, 0, NULL, &Available, NULL) || !Available)
        return;
    Available = min(Available, sizeof(Data) - 1 - Used);
    if (Available && ReadFile(Output, Data + Used, Available, &Count, NULL))
        Used += Count;
    Data[Used] = 0;
}

/* The place behind the size that is told as number Index, and its rows. 0 when there are not that many */
static DWORD
FindSize(int Index, int *Told)
{
    const CHAR *Position = Data;

    while ((Position = strstr(Position, "\033[8;")))
    {
        int Rows = 0, Columns = 0;

        for (Position += 4; *Position >= '0' && *Position <= '9'; ++Position) Rows = Rows * 10 + *Position - '0';
        if (*Position == ';') ++Position;
        for (; *Position >= '0' && *Position <= '9'; ++Position) Columns = Columns * 10 + *Position - '0';
        if (*Position == 't' && !Index--)
        {
            *Told = Columns == 80 ? Rows : -Rows;
            return (DWORD)(Position - Data);
        }
    }
    return 0;
}

static int
Told(int Index)
{
    int Rows;

    return FindSize(Index, &Rows) ? Rows : -1;
}

/* Waits until Text is there after From, and gives the place behind it. 0: it did not come */
static DWORD
WaitForPicture(HANDLE Output, PCSTR Text, DWORD From, DWORD Timeout)
{
    DWORD Start = GetTickCount();
    const CHAR *Found;

    do
    {
        Receive(Output);
        Found = strstr(Data + From, Text);
        if (Found) return (DWORD)(Found - Data + strlen(Text));
        Sleep(10);
    } while (GetTickCount() - Start < Timeout);
    return 0;
}

static BOOL
WaitForSize(HANDLE Output, int Count)
{
    DWORD Start = GetTickCount();

    do
    {
        Receive(Output);
        if (Told(Count) != -1) return TRUE;
        Sleep(10);
    } while (GetTickCount() - Start < STEP_TIMEOUT);
    return FALSE;
}

static VOID
CheckMode(PCWSTR Mode, const STEP *Steps, int StepCount)
{
    HANDLE InRead = NULL, InWrite = NULL, OutRead = NULL, OutWrite = NULL;
    WCHAR FileName[MAX_PATH], Command[MAX_PATH + 80], Name[40];
    PROCESS_INFORMATION Child;
    COORD Size = {80, 25};
    PVOID Pty = NULL;
    HRESULT Status;
    DWORD Exit = 0xdeadbeef;
    DWORD Behind = 0;
    int Index, Count = 0;

    Used = 0;
    Data[0] = 0;
    StringCchPrintfW(Name, _countof(Name), L"ConPtySize%lu%ls", GetCurrentProcessId(), Mode);
    TurnEvent = CreateEventW(NULL, FALSE, FALSE, Name);
    if (!TurnEvent || !CreatePipe(&InRead, &InWrite, NULL, 0) || !CreatePipe(&OutRead, &OutWrite, NULL, 1024 * 1024))
    {
        ok(FALSE, "%ls: no event or no pipes\n", Mode);
        goto Done;
    }
    Status = CreatePty(Size, InRead, OutWrite, 0, &Pty);
    ok(Status == S_OK, "CreatePseudoConsole failed: %08lx\n", Status);
    if (Status != S_OK) goto Done;
    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCchPrintfW(Command, _countof(Command), L"\"%ls\" ConPtySize %ls %ls", FileName, Mode, Name);
    if (!SpawnWithPty(Pty, Command, FALSE, &Child))
    {
        ok(FALSE, "%ls: CreateProcess failed: %lu\n", Mode, GetLastError());
        goto Done;
    }

    for (Index = 0; Index < StepCount; ++Index)
    {
        BOOL Seen;

        if (Steps[Index].Text)
        {
            Behind = WaitForPicture(OutRead, Steps[Index].Text, 0, Index ? STEP_TIMEOUT : TEXT_TIMEOUT);
            Seen = Behind != 0;
            ok(Seen, "%ls: step %d: %s did not reach the terminal\n", Mode, Index, Steps[Index].Text);
        }
        else
        {
            Seen = WaitForSize(OutRead, Count);
            ok(Seen, "%ls: step %d: the terminal is not told %d rows\n", Mode, Index, Steps[Index].Rows);
            if (Seen)
                ok(Told(Count) == Steps[Index].Rows, "%ls: step %d: the terminal is told %d rows, expected %d\n",
                   Mode, Index, Told(Count), Steps[Index].Rows);
            ++Count;
        }
        if (!Seen) break;
        if (Steps[Index].Resize)
        {
            /* The picture comes once with the new size, and again when the terminal has taken it */
            if (!Steps[Index].Text && is_reactos())
            {
                int Rows;

                Behind = WaitForPicture(OutRead, "TERMINALROWS", FindSize(Count - 1, &Rows), STEP_TIMEOUT);
                ok(Behind != 0, "%ls: step %d: no picture after the size\n", Mode, Index);
            }
            Size.Y = (SHORT)Steps[Index].Resize;
            Status = ResizePty(Pty, Size);
            ok(Status == S_OK, "ResizePseudoConsole failed: %08lx\n", Status);
            if (!Steps[Index].Text && is_reactos())
                ok(WaitForPicture(OutRead, "TERMINALROWS", Behind, STEP_TIMEOUT) != 0,
                   "%ls: step %d: no picture after the resize\n", Mode, Index);
        }
        SetEvent(TurnEvent);
    }
    if (Index < StepCount || WaitForSingleObject(Child.hProcess, TEXT_TIMEOUT) != WAIT_OBJECT_0)
    {
        ok(Index < StepCount, "%ls: the program did not end\n", Mode);
        TerminateProcess(Child.hProcess, 1);
    }
    else
    {
        GetExitCodeProcess(Child.hProcess, &Exit);
        ok(Exit == 0, "%ls: the check in line %lu failed\n", Mode, Exit);
        Receive(OutRead);
        ok(Told(Count) == -1, "%ls: the terminal is told %d rows once more\n", Mode, Told(Count));
        if (Steps == ProgramSteps)
        {
            CheckLines(TRUE);
            CheckLines(FALSE);
        }
    }
    CloseHandle(Child.hThread);
    CloseHandle(Child.hProcess);
Done:
    if (Pty) ClosePty(Pty);
    if (InRead) CloseHandle(InRead);
    if (InWrite) CloseHandle(InWrite);
    if (OutRead) CloseHandle(OutRead);
    if (OutWrite) CloseHandle(OutWrite);
    if (TurnEvent) CloseHandle(TurnEvent);
}

START_TEST(ConPtySize)
{
    HMODULE Kernel32 = GetModuleHandleW(L"kernel32.dll");
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    pGet = (PINFOEX_CALL)GetProcAddress(Kernel32, "GetConsoleScreenBufferInfoEx");
    pSet = (PINFOEX_CALL)GetProcAddress(Kernel32, "SetConsoleScreenBufferInfoEx");
    if (!pGet || !pSet)
    {
        skip("The calls are not exported\n");
        return;
    }
    if (argc >= 4)
    {
        TurnEvent = OpenEventA(SYNCHRONIZE, FALSE, argv[3]);
        if (!TurnEvent) ExitProcess(1);
        ExitProcess(!strcmp(argv[2], "program") ? RunProgram() : RunTerminal());
    }
    if (!LoadPtyFunctions()) return;
    CheckMode(L"program", ProgramSteps, _countof(ProgramSteps));
    CheckMode(L"terminal", TerminalSteps, _countof(TerminalSteps));
}
