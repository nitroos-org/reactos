/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the console window events (EVENT_CONSOLE_*) that a WinEvent hook receives
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * An out-of-context hook on EVENT_CONSOLE_CARET..EVENT_CONSOLE_END_APPLICATION collects what the console of a child
 * process raises. The child (a new console with a window) does one console action at a time and reports each step
 * through its output pipe, after waiting long enough for the events (the caret event is coalesced and comes after a
 * short delay); the parent reads the step marker, lets the hook drain, and answers on the child's input pipe.
 *
 * What is checked is what was measured on Windows 10 (the events a hook gets for the same actions): the caret event
 * carries the cursor position and comes once for a burst of moves, also for a move to the same place, and not for
 * the cursor's size or visibility; a fill raises one region event, the right edge one past the last cell filled; the
 * output of one character raises a simple event (position, character and attribute), of more text a region event
 * for each line it wrote and as far as it wrote; the Write*Output* functions raise nothing; scrolling raises a
 * scroll event (the output scrolling the view also a layout event); a new buffer size raises a region event for the
 * whole buffer and a layout event; a program starting or ending in the console raises the start and end events with
 * its process id. A console without a window raises nothing.
 * Not as measured: the scroll event of ScrollConsoleScreenBuffer reports another vertical shift on Windows 10 (only
 * the horizontal one is checked), and a new buffer size raises two layout events there (one or more here).
 */

#include "precomp.h"
#include <winuser.h>

#ifndef SW_SHOWNOACTIVATE
#define SW_SHOWNOACTIVATE 4
#endif

#define STEP_MS             500     /* what the child waits after an action: longer than the caret event's delay */
#define DRAIN_MS            150
#define CHILD_TIMEOUT_MS    240000
#define MAX_EVENTS          4096
#define MAX_STEPS           40

typedef struct _EVENT
{
    DWORD Event;
    HWND hWnd;
    LONG Object;
    LONG Child;
} EVENT;

static EVENT g_Events[MAX_EVENTS];
static ULONG g_EventCount;

static
VOID
CALLBACK
HookProc(
    _In_ HWINEVENTHOOK hHook,
    _In_ DWORD Event,
    _In_ HWND hWnd,
    _In_ LONG idObject,
    _In_ LONG idChild,
    _In_ DWORD dwEventThread,
    _In_ DWORD dwmsEventTime)
{
    if (g_EventCount < MAX_EVENTS)
    {
        g_Events[g_EventCount].Event = Event;
        g_Events[g_EventCount].hWnd = hWnd;
        g_Events[g_EventCount].Object = idObject;
        g_Events[g_EventCount].Child = idChild;
        g_EventCount++;
    }
}

/* ------------------------------------------------------------------------------------------------ the child */

static HANDLE g_hOut, g_hPipeOut, g_hPipeIn;

static
VOID
SendLine(
    _In_ const char *Line)
{
    DWORD Written;

    WriteFile(g_hPipeOut, Line, (DWORD)strlen(Line), &Written, NULL);
}

/* The end of a step: wait for the events to come, tell the parent, wait for its answer */
static
VOID
Step(VOID)
{
    char Ack;
    DWORD Read;

    Sleep(STEP_MS);
    SendLine("S\n");
    ReadFile(g_hPipeIn, &Ack, 1, &Read, NULL);
}

static
VOID
Cursor(
    _In_ SHORT X,
    _In_ SHORT Y)
{
    COORD Pos = { X, Y };

    SetConsoleCursorPosition(g_hOut, Pos);
}

static
VOID
Text(
    _In_ PCWSTR String)
{
    DWORD Written;

    WriteConsoleW(g_hOut, String, (DWORD)wcslen(String), &Written, NULL);
}

static
VOID
RunChild(VOID)
{
    CONSOLE_SCREEN_BUFFER_INFO Info;
    CONSOLE_CURSOR_INFO CursorInfo;
    COORD Zero = { 0, 0 }, Size;
    SMALL_RECT Rect;
    CHAR_INFO Cell, Cells[30];
    COORD CellSize;
    SMALL_RECT Region;
    DWORD Written;
    WCHAR Wide[1];
    char Line[128];
    ULONG i;
    STARTUPINFOW Si;
    PROCESS_INFORMATION Pi;
    WCHAR Cmd[] = L"cmd.exe /c exit 0";

    g_hPipeOut = GetStdHandle(STD_OUTPUT_HANDLE);
    g_hPipeIn = GetStdHandle(STD_INPUT_HANDLE);
    g_hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         NULL, OPEN_EXISTING, 0, NULL);
    if (g_hOut == INVALID_HANDLE_VALUE || !GetConsoleWindow() || !IsWindowVisible(GetConsoleWindow()))
    {
        SendLine("noconsole\n");
        return;
    }
    StringCbPrintfA(Line, sizeof(Line), "hwnd=%I64x pid=%lu\n", (ULONGLONG)(ULONG_PTR)GetConsoleWindow(), GetCurrentProcessId());
    SendLine(Line);

    /* 0: the buffer is taller and wider than the window, the text is gray on black */
    SetConsoleTextAttribute(g_hOut, FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE);
    Size.X = 120; Size.Y = 300;
    SetConsoleScreenBufferSize(g_hOut, Size);
    Step();

    /* 1: the cursor moves; 2: moves to the place it is at; 3: 20 moves without a pause */
    Cursor(10, 5);
    Step();
    Cursor(10, 5);
    Step();
    for (i = 0; i < 20; i++)
        Cursor((SHORT)(20 + i), 7);
    Step();

    /* 4: its visibility and size are not the caret event's business */
    GetConsoleCursorInfo(g_hOut, &CursorInfo);
    CursorInfo.bVisible = FALSE;
    SetConsoleCursorInfo(g_hOut, &CursorInfo);
    CursorInfo.bVisible = TRUE;
    SetConsoleCursorInfo(g_hOut, &CursorInfo);
    CursorInfo.dwSize = 100;
    SetConsoleCursorInfo(g_hOut, &CursorInfo);
    Step();

    /* 5, 6, 7: fills */
    FillConsoleOutputCharacterW(g_hOut, L'F', 1, (COORD){ 23, 8 }, &Written);
    Step();
    FillConsoleOutputCharacterW(g_hOut, L'#', 40, (COORD){ 0, 15 }, &Written);
    Step();
    FillConsoleOutputAttribute(g_hOut, 0x70, 40, (COORD){ 0, 16 }, &Written);
    Step();

    /* 8: the Write*Output* functions */
    WriteConsoleOutputCharacterW(g_hOut, L"abcdefghijklmnopqrst", 20, (COORD){ 0, 14 }, &Written);
    Cells[0].Char.UnicodeChar = L'X'; Cells[0].Attributes = 0x07;
    WriteConsoleOutputAttribute(g_hOut, &Cells[0].Attributes, 1, (COORD){ 21, 8 }, &Written);
    Cell.Char.UnicodeChar = L'Y'; Cell.Attributes = 0x07;
    CellSize.X = 1; CellSize.Y = 1;
    Region.Left = 22; Region.Top = 8; Region.Right = 22; Region.Bottom = 8;
    WriteConsoleOutputW(g_hOut, &Cell, CellSize, Zero, &Region);
    Step();

    /* 9, 10: one character at the cursor */
    Cursor(11, 5);
    Step();
    Wide[0] = L'q';
    WriteConsoleW(g_hOut, Wide, 1, &Written, NULL);
    Step();

    /* 11, 12: text on one line; two lines */
    Cursor(0, 18);
    Step();
    Text(L"hello world");
    Step();
    Cursor(0, 19);
    Step();
    Text(L"one\r\ntwo\r\n");
    Step();

    /* 15, 16: ScrollConsoleScreenBuffer up and to the right */
    {
        SMALL_RECT Scroll;
        CHAR_INFO Fill;

        Fill.Char.UnicodeChar = L' '; Fill.Attributes = 0x07;
        Scroll.Left = 0; Scroll.Top = 1; Scroll.Right = 119; Scroll.Bottom = 20;
        ScrollConsoleScreenBufferW(g_hOut, &Scroll, NULL, (COORD){ 0, 0 }, &Fill);
        Step();
        Scroll.Left = 0; Scroll.Top = 14; Scroll.Right = 40; Scroll.Bottom = 16;
        ScrollConsoleScreenBufferW(g_hOut, &Scroll, NULL, (COORD){ 3, 14 }, &Fill);
        Step();
    }

    /* 17, 18: the output scrolls the view (the cursor is on the last row of the window, the buffer goes on) */
    GetConsoleScreenBufferInfo(g_hOut, &Info);
    Cursor(0, Info.srWindow.Bottom);
    Step();
    Text(L"\r\n");
    Step();

    /* 19, 20: the buffer wider, then taller */
    GetConsoleScreenBufferInfo(g_hOut, &Info);
    Size = Info.dwSize;
    Size.X += 10;
    SetConsoleScreenBufferSize(g_hOut, Size);
    Step();
    Size.Y += 10;
    SetConsoleScreenBufferSize(g_hOut, Size);
    Step();

    /* 21, 22: the window one row shorter, the view one row down */
    GetConsoleScreenBufferInfo(g_hOut, &Info);
    Rect = Info.srWindow;
    Rect.Bottom -= 2;
    SetConsoleWindowInfo(g_hOut, TRUE, &Rect);
    Step();
    Rect.Top += 1; Rect.Bottom += 1;
    SetConsoleWindowInfo(g_hOut, TRUE, &Rect);
    Step();

    /* 23: the title */
    SetConsoleTitleW(L"ConsoleWinEvents");
    Step();

    /* 24: a program in this console, waited for: it starts and ends */
    memset(&Si, 0, sizeof(Si));
    Si.cb = sizeof(Si);
    if (CreateProcessW(NULL, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        StringCbPrintfA(Line, sizeof(Line), "pid=%lu\n", Pi.dwProcessId);
        SendLine(Line);
        WaitForSingleObject(Pi.hProcess, 20000);
        CloseHandle(Pi.hProcess);
        CloseHandle(Pi.hThread);
    }
    else
        SendLine("pid=0\n");
    Step();

    SendLine("done\n");
    /* the console goes away with this process: its end event is raised while the window is still there */
}

/* A child in a console without a window does the same kind of output */
static
VOID
RunQuietChild(VOID)
{
    HANDLE hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, 0, NULL);
    DWORD Written;
    COORD Pos = { 3, 3 };

    if (hOut == INVALID_HANDLE_VALUE)
        return;
    SetConsoleCursorPosition(hOut, Pos);
    WriteConsoleW(hOut, L"x", 1, &Written, NULL);
    WriteConsoleW(hOut, L"quiet text\r\nmore\r\n", 17, &Written, NULL);
    FillConsoleOutputCharacterW(hOut, L'#', 10, Pos, &Written);
    Sleep(STEP_MS);
}

/* ------------------------------------------------------------------------------------------------ the parent */

static ULONG g_StepEnd[MAX_STEPS];  /* g_EventCount at the end of each step */
static ULONG g_Steps;
static HWND g_hChildWnd;

static
VOID
Pump(
    _In_ DWORD Ms)
{
    DWORD End = GetTickCount() + Ms;
    MSG Msg;

    for (;;)
    {
        LONG Left = (LONG)(End - GetTickCount());

        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        if (Left <= 0)
            break;
        MsgWaitForMultipleObjects(0, NULL, FALSE, min((DWORD)Left, 20), QS_ALLINPUT);
    }
}

/* The events of the child's console in step N (1-based; 0 is everything before the first step ended) */
static
ULONG
StepEvents(
    _In_ ULONG N,
    _Out_ EVENT **First)
{
    ULONG Start = N ? g_StepEnd[N - 1] : 0, End = g_StepEnd[N], i, Count = 0;
    static EVENT Mine[MAX_EVENTS];

    for (i = Start; i < End; i++)
    {
        if (g_Events[i].hWnd == g_hChildWnd)
            Mine[Count++] = g_Events[i];
    }
    *First = Mine;
    return Count;
}

static
ULONG
CountOf(
    _In_ EVENT *E,
    _In_ ULONG Count,
    _In_ DWORD Event)
{
    ULONG i, n = 0;

    for (i = 0; i < Count; i++)
        if (E[i].Event == Event)
            n++;
    return n;
}

static
EVENT *
Nth(
    _In_ EVENT *E,
    _In_ ULONG Count,
    _In_ DWORD Event,
    _In_ ULONG N)
{
    ULONG i;

    for (i = 0; i < Count; i++)
        if (E[i].Event == Event && N-- == 0)
            return &E[i];
    return NULL;
}

#define PACK(x, y) ((LONG)MAKELONG((x), (y)))

static
VOID
ExpectCaret(
    _In_ PCSTR Row,
    _In_ EVENT *E,
    _In_ ULONG Count,
    _In_ ULONG Which,
    _In_ SHORT X,
    _In_ SHORT Y)
{
    EVENT *C = Nth(E, Count, EVENT_CONSOLE_CARET, Which);

    ok(C != NULL, "%s: no caret event\n", Row);
    if (!C)
        return;
    ok(C->Object == 2 && C->Child == PACK(X, Y), "%s: caret event 0x%08lx,0x%08lx, expected 0x00000002,0x%08lx\n",
       Row, C->Object, C->Child, PACK(X, Y));
}

static
VOID
ExpectRegion(
    _In_ PCSTR Row,
    _In_ EVENT *E,
    _In_ ULONG Count,
    _In_ ULONG Which,
    _In_ SHORT Left,
    _In_ SHORT Top,
    _In_ SHORT Right,
    _In_ SHORT Bottom)
{
    EVENT *R = Nth(E, Count, EVENT_CONSOLE_UPDATE_REGION, Which);

    ok(R != NULL, "%s: no region event %lu\n", Row, Which);
    if (!R)
        return;
    ok(R->Object == PACK(Left, Top) && R->Child == PACK(Right, Bottom),
       "%s: region event 0x%08lx,0x%08lx, expected 0x%08lx,0x%08lx\n", Row, R->Object, R->Child,
       PACK(Left, Top), PACK(Right, Bottom));
}

static
VOID
OnlyKinds(
    _In_ PCSTR Row,
    _In_ EVENT *E,
    _In_ ULONG Count,
    _In_ ULONG Mask)
{
    ULONG i;

    for (i = 0; i < Count; i++)
        ok((Mask >> (E[i].Event - EVENT_CONSOLE_CARET)) & 1, "%s: event 0x%04lx (0x%08lx,0x%08lx) not expected\n",
           Row, E[i].Event, E[i].Object, E[i].Child);
}

#define K(ev) (1u << ((ev) - EVENT_CONSOLE_CARET))

static
VOID
CheckSteps(
    _In_ ULONG ChildPid,
    _In_ ULONG ShellPid,
    _In_ SHORT BufferWidth,
    _In_ SHORT BufferHeight,
    _In_ ULONG BufferStep)
{
    EVENT *E, *A, *B;
    ULONG n;

    /* setup */
    n = StepEvents(0, &E);
    ok(n >= 1, "S0: no events for the new console\n");

    /* 1: the cursor moves */
    n = StepEvents(1, &E);
    ok(CountOf(E, n, EVENT_CONSOLE_CARET) == 1, "S1: %lu caret events, expected 1\n", CountOf(E, n, EVENT_CONSOLE_CARET));
    ExpectCaret("S1", E, n, 0, 10, 5);
    OnlyKinds("S1", E, n, K(EVENT_CONSOLE_CARET));

    /* 2: to the same place */
    n = StepEvents(2, &E);
    ok(CountOf(E, n, EVENT_CONSOLE_CARET) == 1, "S2: %lu caret events, expected 1\n", CountOf(E, n, EVENT_CONSOLE_CARET));
    ExpectCaret("S2", E, n, 0, 10, 5);

    /* 3: 20 moves without a pause: one event or a few, the last with the last position */
    n = StepEvents(3, &E);
    ok(CountOf(E, n, EVENT_CONSOLE_CARET) >= 1 && CountOf(E, n, EVENT_CONSOLE_CARET) <= 3,
       "S3: %lu caret events for 20 moves, expected 1 to 3\n", CountOf(E, n, EVENT_CONSOLE_CARET));
    ExpectCaret("S3", E, n, CountOf(E, n, EVENT_CONSOLE_CARET) - 1, 39, 7);
    OnlyKinds("S3", E, n, K(EVENT_CONSOLE_CARET));

    /* 4: visibility and size */
    n = StepEvents(4, &E);
    ok(n == 0, "S4: %lu events for the cursor's visibility and size, expected none\n", n);

    /* 5: a fill of one cell: the right edge is one past it (as on Windows 10) */
    n = StepEvents(5, &E);
    ok(CountOf(E, n, EVENT_CONSOLE_UPDATE_REGION) == 1, "S5: %lu region events, expected 1\n", CountOf(E, n, EVENT_CONSOLE_UPDATE_REGION));
    ExpectRegion("S5", E, n, 0, 23, 8, 24, 8);
    OnlyKinds("S5", E, n, K(EVENT_CONSOLE_UPDATE_REGION));

    /* 6, 7: a fill of 40 cells with a character, with an attribute */
    n = StepEvents(6, &E);
    ok(CountOf(E, n, EVENT_CONSOLE_UPDATE_REGION) == 1, "S6: %lu region events, expected 1\n", CountOf(E, n, EVENT_CONSOLE_UPDATE_REGION));
    ExpectRegion("S6", E, n, 0, 0, 15, 40, 15);
    OnlyKinds("S6", E, n, K(EVENT_CONSOLE_UPDATE_REGION));
    n = StepEvents(7, &E);
    ExpectRegion("S7", E, n, 0, 0, 16, 40, 16);
    OnlyKinds("S7", E, n, K(EVENT_CONSOLE_UPDATE_REGION));

    /* 8: Write*Output* */
    n = StepEvents(8, &E);
    ok(n == 0, "S8: %lu events for WriteConsoleOutput*, expected none\n", n);

    /* 9, 10: the cursor, then one character: a simple event and the caret */
    n = StepEvents(9, &E);
    ExpectCaret("S9", E, n, 0, 11, 5);
    n = StepEvents(10, &E);
    ok(CountOf(E, n, EVENT_CONSOLE_UPDATE_SIMPLE) == 1, "S10: %lu simple events, expected 1\n", CountOf(E, n, EVENT_CONSOLE_UPDATE_SIMPLE));
    A = Nth(E, n, EVENT_CONSOLE_UPDATE_SIMPLE, 0);
    if (A)
        ok(A->Object == PACK(11, 5) && A->Child == PACK(L'q', 7), "S10: simple event 0x%08lx,0x%08lx, expected 0x%08lx,0x%08lx\n",
           A->Object, A->Child, PACK(11, 5), PACK(L'q', 7));
    ExpectCaret("S10", E, n, 0, 12, 5);
    OnlyKinds("S10", E, n, K(EVENT_CONSOLE_UPDATE_SIMPLE) | K(EVENT_CONSOLE_CARET));

    /* 11: text on one line: the region as far as the text goes, then the caret */
    n = StepEvents(12, &E);
    ok(CountOf(E, n, EVENT_CONSOLE_UPDATE_REGION) == 1, "S11: %lu region events, expected 1\n", CountOf(E, n, EVENT_CONSOLE_UPDATE_REGION));
    ExpectRegion("S11", E, n, 0, 0, 18, 10, 18);
    ExpectCaret("S11", E, n, 0, 11, 18);
    OnlyKinds("S11", E, n, K(EVENT_CONSOLE_UPDATE_REGION) | K(EVENT_CONSOLE_CARET));

    /* 12: two lines: a region event for each, then the caret */
    n = StepEvents(14, &E);
    ok(CountOf(E, n, EVENT_CONSOLE_UPDATE_REGION) == 2, "S12: %lu region events, expected 2\n", CountOf(E, n, EVENT_CONSOLE_UPDATE_REGION));
    ExpectRegion("S12", E, n, 0, 0, 19, 2, 19);
    ExpectRegion("S12", E, n, 1, 0, 20, 2, 20);
    ExpectCaret("S12", E, n, 0, 0, 21);
    OnlyKinds("S12", E, n, K(EVENT_CONSOLE_UPDATE_REGION) | K(EVENT_CONSOLE_CARET));

    /* 13, 14: ScrollConsoleScreenBuffer: one scroll event, the horizontal shift (the vertical one differs on Windows 10) */
    n = StepEvents(15, &E);
    ok(CountOf(E, n, EVENT_CONSOLE_UPDATE_SCROLL) == 1, "S13: %lu scroll events, expected 1\n", CountOf(E, n, EVENT_CONSOLE_UPDATE_SCROLL));
    A = Nth(E, n, EVENT_CONSOLE_UPDATE_SCROLL, 0);
    if (A)
        ok(A->Object == 0, "S13: scroll event shift 0x%08lx, expected 0\n", A->Object);
    OnlyKinds("S13", E, n, K(EVENT_CONSOLE_UPDATE_SCROLL));
    n = StepEvents(16, &E);
    ok(CountOf(E, n, EVENT_CONSOLE_UPDATE_SCROLL) == 1, "S14: %lu scroll events, expected 1\n", CountOf(E, n, EVENT_CONSOLE_UPDATE_SCROLL));
    A = Nth(E, n, EVENT_CONSOLE_UPDATE_SCROLL, 0);
    if (A)
        ok(A->Object == 3, "S14: scroll event shift 0x%08lx, expected 3\n", A->Object);
    OnlyKinds("S14", E, n, K(EVENT_CONSOLE_UPDATE_SCROLL));

    /* 15: the output scrolls the view: scroll event, layout event, caret, in this order */
    n = StepEvents(18, &E);
    A = Nth(E, n, EVENT_CONSOLE_UPDATE_SCROLL, 0);
    ok(A && A->Object == 0 && A->Child == -1, "S15: scroll event %s0x%08lx,0x%08lx, expected 0x00000000,0xffffffff\n",
       A ? "" : "missing ", A ? A->Object : 0, A ? A->Child : 0);
    ok(CountOf(E, n, EVENT_CONSOLE_LAYOUT) >= 1, "S15: no layout event\n");
    ok(CountOf(E, n, EVENT_CONSOLE_CARET) == 1, "S15: %lu caret events, expected 1\n", CountOf(E, n, EVENT_CONSOLE_CARET));
    if (n >= 3)
        ok(E[0].Event == EVENT_CONSOLE_UPDATE_SCROLL && E[n - 1].Event == EVENT_CONSOLE_CARET, "S15: order 0x%04lx first, 0x%04lx last\n",
           E[0].Event, E[n - 1].Event);
    OnlyKinds("S15", E, n, K(EVENT_CONSOLE_UPDATE_SCROLL) | K(EVENT_CONSOLE_LAYOUT) | K(EVENT_CONSOLE_CARET));

    /* 16, 17: a new buffer size: the whole buffer as a region, then the layout */
    n = StepEvents(BufferStep, &E);
    ok(n >= 2 && E[0].Event == EVENT_CONSOLE_UPDATE_REGION, "S16: the first event is 0x%04lx, expected the region event\n", n ? E[0].Event : 0);
    ExpectRegion("S16", E, n, 0, 0, 0, BufferWidth + 9, BufferHeight - 1);
    ok(CountOf(E, n, EVENT_CONSOLE_LAYOUT) >= 1, "S16: no layout event\n");
    OnlyKinds("S16", E, n, K(EVENT_CONSOLE_UPDATE_REGION) | K(EVENT_CONSOLE_LAYOUT));
    n = StepEvents(BufferStep + 1, &E);
    ok(n >= 2 && E[0].Event == EVENT_CONSOLE_UPDATE_REGION, "S17: the first event is 0x%04lx, expected the region event\n", n ? E[0].Event : 0);
    ExpectRegion("S17", E, n, 0, 0, 0, BufferWidth + 9, BufferHeight + 9);
    ok(CountOf(E, n, EVENT_CONSOLE_LAYOUT) >= 1, "S17: no layout event\n");
    OnlyKinds("S17", E, n, K(EVENT_CONSOLE_UPDATE_REGION) | K(EVENT_CONSOLE_LAYOUT));

    /* 18, 19: the window or the view alone: the layout event, no region */
    n = StepEvents(BufferStep + 2, &E);
    ok(CountOf(E, n, EVENT_CONSOLE_LAYOUT) >= 1, "S18: no layout event\n");
    OnlyKinds("S18", E, n, K(EVENT_CONSOLE_LAYOUT));
    n = StepEvents(BufferStep + 3, &E);
    ok(CountOf(E, n, EVENT_CONSOLE_LAYOUT) >= 1, "S19: no layout event\n");
    OnlyKinds("S19", E, n, K(EVENT_CONSOLE_LAYOUT));

    /* 20: the title */
    n = StepEvents(BufferStep + 4, &E);
    ok(n == 0, "S20: %lu events for the title, expected none\n", n);

    /* 21: a program in the console: start, then end, with its process id */
    n = StepEvents(BufferStep + 5, &E);
    A = Nth(E, n, EVENT_CONSOLE_START_APPLICATION, 0);
    B = Nth(E, n, EVENT_CONSOLE_END_APPLICATION, 0);
    ok(A && A->Object == (LONG)ShellPid && A->Child == 0, "S21: start event %s0x%08lx,0x%08lx, expected pid %lu\n",
       A ? "" : "missing ", A ? A->Object : 0, A ? A->Child : 0, ShellPid);
    ok(B && B->Object == (LONG)ShellPid && B->Child == 0, "S21: end event %s0x%08lx,0x%08lx, expected pid %lu\n",
       B ? "" : "missing ", B ? B->Object : 0, B ? B->Child : 0, ShellPid);
    if (A && B)
        ok(A < B, "S21: the end event came before the start event\n");
    ok(CountOf(E, n, EVENT_CONSOLE_START_APPLICATION) == 1 && CountOf(E, n, EVENT_CONSOLE_END_APPLICATION) == 1,
       "S21: %lu start and %lu end events, expected 1 and 1\n",
       CountOf(E, n, EVENT_CONSOLE_START_APPLICATION), CountOf(E, n, EVENT_CONSOLE_END_APPLICATION));
    (void)ChildPid;
}

START_TEST(ConsoleWinEvents)
{
    int argc;
    char **argv;
    WCHAR FileName[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 40];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    HANDLE hOutRead, hOutWrite, hInRead, hInWrite;
    HWINEVENTHOOK hHook;
    char Buffer[1024];
    ULONG Used = 0, Done = 0, ChildPid = 0, ShellPid = 0, N = 0;
    ULONGLONG Wnd = 0;
    DWORD Wait, Count;
    BOOL Success;
    ULONG BeforeQuiet, i;
    HWND hParentWnd;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        RunChild();
        return;
    }
    if (argc >= 3 && !strcmp(argv[2], "quiet"))
    {
        RunQuietChild();
        return;
    }

    hParentWnd = GetConsoleWindow();
    hHook = SetWinEventHook(EVENT_CONSOLE_CARET, EVENT_CONSOLE_END_APPLICATION, NULL, HookProc, 0, 0, WINEVENT_OUTOFCONTEXT);
    if (!hHook)
    {
        skip("SetWinEventHook failed with %lu\n", GetLastError());
        return;
    }

    if (!CreatePipe(&hOutRead, &hOutWrite, &Sa, 0) || !CreatePipe(&hInRead, &hInWrite, &Sa, 0))
    {
        skip("CreatePipe failed with %lu\n", GetLastError());
        UnhookWinEvent(hHook);
        return;
    }
    SetHandleInformation(hOutRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hInWrite, HANDLE_FLAG_INHERIT, 0);

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleWinEvents child", FileName);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    StartupInfo.wShowWindow = SW_SHOWNOACTIVATE;
    StartupInfo.hStdOutput = hOutWrite;
    StartupInfo.hStdError = hOutWrite;
    StartupInfo.hStdInput = hInRead;

    Success = CreateProcessW(FileName, CommandLine, NULL, NULL, TRUE, CREATE_NEW_CONSOLE, NULL, NULL, &StartupInfo, &ProcessInfo);
    CloseHandle(hOutWrite);
    CloseHandle(hInRead);
    if (!Success)
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        UnhookWinEvent(hHook);
        return;
    }
    CloseHandle(ProcessInfo.hThread);

    /* Read the child's lines; at each step marker let the hook drain and answer */
    {
        DWORD Start = GetTickCount();

        while (!Done && GetTickCount() - Start < CHILD_TIMEOUT_MS)
        {
            DWORD Avail = 0;
            char *Nl;

            Pump(20);
            if (!PeekNamedPipe(hOutRead, NULL, 0, NULL, &Avail, NULL) && GetLastError() == ERROR_BROKEN_PIPE)
                break;
            if (Avail && Used < sizeof(Buffer) - 1 &&
                ReadFile(hOutRead, Buffer + Used, min(Avail, (DWORD)(sizeof(Buffer) - 1 - Used)), &Count, NULL))
            {
                Used += Count;
                Buffer[Used] = 0;
            }
            while ((Nl = strchr(Buffer, '\n')) != NULL)
            {
                *Nl = 0;
                if (!strncmp(Buffer, "noconsole", 9))
                {
                    skip("The child has no shown console window\n");
                    Done = 2;
                }
                else if (!strncmp(Buffer, "hwnd=", 5))
                {
                    sscanf(Buffer, "hwnd=%I64x pid=%lu", &Wnd, &ChildPid);
                    g_hChildWnd = (HWND)(ULONG_PTR)Wnd;
                }
                else if (!strncmp(Buffer, "pid=", 4))
                    ShellPid = strtoul(Buffer + 4, NULL, 10);
                else if (!strcmp(Buffer, "S"))
                {
                    Pump(DRAIN_MS);
                    if (g_Steps < MAX_STEPS)
                        g_StepEnd[g_Steps++] = g_EventCount;
                    WriteFile(hInWrite, "A", 1, &Count, NULL);
                    N++;
                }
                else if (!strcmp(Buffer, "done"))
                    Done = 1;
                memmove(Buffer, Nl + 1, strlen(Nl + 1) + 1);
                Used = (ULONG)strlen(Buffer);
            }
        }
    }

    Wait = WaitForSingleObject(ProcessInfo.hProcess, 20000);
    ok(Wait == WAIT_OBJECT_0, "The child process did not exit: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(ProcessInfo.hProcess, 1);
    CloseHandle(ProcessInfo.hProcess);
    CloseHandle(hOutRead);
    CloseHandle(hInWrite);

    /* The events that come when the child's console goes away */
    Pump(1000);
    g_StepEnd[g_Steps < MAX_STEPS ? g_Steps : MAX_STEPS - 1] = g_EventCount;

    if (Done == 1 && g_Steps >= 25)
    {
        EVENT *E;
        ULONG n, last;
        EVENT *Start;

        /* g_StepEnd[k] is the end of step k+1 in the child's count (step 0 is the setup) */
        CheckSteps(ChildPid, ShellPid, 120, 300, 19);

        /* the console's own beginning and end: layout and start of the child first, the end of the child last */
        n = StepEvents(0, &E);
        Start = Nth(E, n, EVENT_CONSOLE_START_APPLICATION, 0);
        ok(Start && Start->Object == (LONG)ChildPid, "S0: start event %s0x%08lx, expected pid %lu\n",
           Start ? "" : "missing ", Start ? Start->Object : 0, ChildPid);
        {
            ULONG Total = 0, j;

            n = 0;
            for (j = 0; j < g_EventCount; j++)
                if (g_Events[j].hWnd == g_hChildWnd)
                    Total++;
            last = 0;
            for (j = 0; j < g_EventCount; j++)
                if (g_Events[j].hWnd == g_hChildWnd && g_Events[j].Event == EVENT_CONSOLE_END_APPLICATION &&
                    g_Events[j].Object == (LONG)ChildPid)
                    last = j + 1;
            ok(last != 0, "no end event for the child itself (of %lu events of its console)\n", Total);
            if (last)
                ok(g_Events[last - 1].Child == 0, "end event child 0x%08lx\n", g_Events[last - 1].Child);
        }
    }
    else if (Done != 2)
        ok(0, "The child ended after %lu steps (%lu): not all of them ran\n", g_Steps, Done);

    /* A console without a window raises nothing */
    BeforeQuiet = g_EventCount;
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleWinEvents quiet", FileName);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    if (CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        CloseHandle(ProcessInfo.hThread);
        WaitForSingleObject(ProcessInfo.hProcess, 30000);
        CloseHandle(ProcessInfo.hProcess);
        Pump(1000);
        for (i = BeforeQuiet; i < g_EventCount; i++)
        {
            if (g_Events[i].hWnd != hParentWnd && g_Events[i].hWnd != g_hChildWnd)
                ok(0, "event 0x%04lx for a console without a window (hwnd %p)\n", g_Events[i].Event, g_Events[i].hWnd);
        }
    }
    else
        skip("CreateProcess (no window) failed with %lu\n", GetLastError());

    UnhookWinEvent(hHook);
    (void)N;
}
