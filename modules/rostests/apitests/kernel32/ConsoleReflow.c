/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that the text of a console screen buffer is re-wrapped when the buffer width changes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values were measured on Windows 10 22H2 (build 19045). When the width of the screen
 * buffer changes, rows that were wrapped (a write reached the last column of the row) are joined into
 * one logical line and split again at the new width; a row that was not wrapped is never joined to the
 * next one. The text is the same after the buffer is made wide again, the cursor stays on its text, and
 * the oldest rows are dropped when the narrower buffer needs more rows than it has. A change of the
 * width clears the selection; the screen buffers that are not the active one are not re-wrapped.
 *
 * The width is changed with SetConsoleWindowInfo + SetConsoleScreenBufferSize (the buffer cannot be
 * narrower than the window), and in the last phases with the window itself, as dragging an edge does.
 * Each phase runs in a console of its own, a child process: it reports in a file, its exit code is
 * the number of failed checks. A wide character is written as U+4E2D and shown as '@' in the rows.
 */

#include "precomp.h"

#include <stdarg.h>
#include <stdio.h>
#include <winuser.h>

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

#define PHASES  7
#define BUFW    100
#define NARROWW 70
#define WINH    25

static HANDLE hIn, hOut;
static HWND hWnd;
static FILE *Report;
static int Failures;
static CHAR Pool[256 * 1024];
static SIZE_T PoolUsed;

static VOID Fail(const char *Format, ...)
{
    va_list Args;

    Failures++;
    va_start(Args, Format);
    vfprintf(Report, Format, Args);
    va_end(Args);
    fputc('\n', Report);
    fflush(Report);
}

#define CHECK(Cond, ...) do { if (!(Cond)) Fail(__VA_ARGS__); } while (0)

/* ---- strings of the expected rows (a bump allocator: the child is short-lived) ---- */

static char *Alloc(int Len)
{
    char *p = Pool + PoolUsed;

    PoolUsed += Len + 1;
    if (PoolUsed >= sizeof(Pool)) ExitProcess(0xFFFE);
    return p;
}

/* The characters A..Z repeated, from index a to b - 1 (so Rp(90, 120) is the part of Rp(0, 120) after column 90) */
static const char *Rp(int a, int b)
{
    char *s = Alloc(b - a);
    int i;

    for (i = a; i < b; i++) s[i - a] = (char)('A' + i % 26);
    s[b - a] = 0;
    return s;
}

static const char *Rep(char c, int n)
{
    char *s = Alloc(n);

    memset(s, c, n);
    s[n] = 0;
    return s;
}

static const char *Cat(const char *a, const char *b)
{
    int la = (int)strlen(a), lb = (int)strlen(b);
    char *s = Alloc(la + lb);

    memcpy(s, a, la);
    memcpy(s + la, b, lb);
    s[la + lb] = 0;
    return s;
}

static const char *Cat3(const char *a, const char *b, const char *c)
{
    return Cat(Cat(a, b), c);
}

typedef struct { const char *s[512]; int n; } ROWS;

static VOID Add(ROWS *r, const char *s)
{
    if (r->n < 512) r->s[r->n++] = s;
}

/* ---- the console ---- */

static VOID Wide(const char *s, WCHAR *w, int *n)
{
    int i;

    for (i = 0; s[i]; i++) w[i] = (s[i] == '@') ? 0x4E2D : (WCHAR)s[i];
    *n = i;
}

/* WriteConsoleW; '@' is the wide character */
static VOID Wc(const char *s)
{
    WCHAR *w = (WCHAR *)Alloc(2 * ((int)strlen(s) + 1));
    DWORD Written;
    int n;

    Wide(s, w, &n);
    WriteConsoleW(hOut, w, n, &Written, NULL);
}

static VOID At(int x, int y)
{
    COORD c;

    c.X = (SHORT)x;
    c.Y = (SHORT)y;
    SetConsoleCursorPosition(hOut, c);
}

static VOID Api(int x, int y, const char *s)
{
    WCHAR *w = (WCHAR *)Alloc(2 * ((int)strlen(s) + 1));
    COORD c;
    DWORD Written;
    int n;

    Wide(s, w, &n);
    c.X = (SHORT)x;
    c.Y = (SHORT)y;
    WriteConsoleOutputCharacterW(hOut, w, n, c, &Written);
}

static VOID Fill(WCHAR ch, int n, int x, int y)
{
    COORD c;
    DWORD Written;

    c.X = (SHORT)x;
    c.Y = (SHORT)y;
    FillConsoleOutputCharacterW(hOut, ch, n, c, &Written);
}

static VOID Info(CONSOLE_SCREEN_BUFFER_INFO *Csbi)
{
    ZeroMemory(Csbi, sizeof(*Csbi));
    GetConsoleScreenBufferInfo(hOut, Csbi);
}

/* Reads the input queue for Ms; counts the WINDOW_BUFFER_SIZE_EVENT records and keeps the last size */
static VOID Collect(DWORD Ms, int *Resize, COORD *LastSize)
{
    DWORD End = GetTickCount() + Ms;

    *Resize = 0;
    LastSize->X = LastSize->Y = 0;
    while ((LONG)(End - GetTickCount()) > 0)
    {
        INPUT_RECORD Records[16];
        DWORD Count, i;

        if (WaitForSingleObject(hIn, 50) != WAIT_OBJECT_0)
            continue;
        if (!ReadConsoleInputW(hIn, Records, _countof(Records), &Count))
            return;
        for (i = 0; i < Count; i++)
        {
            if (Records[i].EventType == WINDOW_BUFFER_SIZE_EVENT)
            {
                (*Resize)++;
                *LastSize = Records[i].Event.WindowBufferSizeEvent.dwSize;
            }
        }
    }
}

/* A console of Width x Height cells, the window Width columns wide from row Top */
static BOOL Setup(int Width, int Height, int Top)
{
    CONSOLE_SCREEN_BUFFER_INFO Csbi;
    COORD Size, Largest;
    SMALL_RECT View;
    int Dummy;
    COORD Last;

    Largest = GetLargestConsoleWindowSize(hOut);
    if (Largest.X < Width)
    {
        fprintf(Report, "SKIP the screen has no room for a console window of %d columns\n", Width);
        return FALSE;
    }
    Info(&Csbi);
    Size.X = (SHORT)max(Csbi.dwSize.X, Width);
    Size.Y = (SHORT)max(Csbi.dwSize.Y, Height);
    SetConsoleScreenBufferSize(hOut, Size);
    View.Left = 0;
    View.Right = (SHORT)(Width - 1);
    View.Top = 0;
    View.Bottom = WINH - 1;
    SetConsoleWindowInfo(hOut, TRUE, &View);
    Size.X = (SHORT)Width;
    Size.Y = (SHORT)Height;
    SetConsoleScreenBufferSize(hOut, Size);
    View.Top = (SHORT)Top;
    View.Bottom = (SHORT)(Top + WINH - 1);
    SetConsoleWindowInfo(hOut, TRUE, &View);
    Collect(300, &Dummy, &Last);
    SetConsoleTextAttribute(hOut, 7);
    At(0, 0);
    return TRUE;
}

/* The buffer is never narrower than the window: the window goes first when narrowing, the buffer first when widening */
static BOOL SetWidth(int Width, int Height, int Top, DWORD *Error)
{
    CONSOLE_SCREEN_BUFFER_INFO Csbi;
    SMALL_RECT View;
    COORD Size;
    BOOL Ok = TRUE;

    Info(&Csbi);
    if (Top < 0) Top = Csbi.srWindow.Top;
    View.Left = 0;
    View.Right = (SHORT)(Width - 1);
    View.Top = (SHORT)Top;
    View.Bottom = (SHORT)(Top + WINH - 1);
    Size.X = (SHORT)Width;
    Size.Y = (SHORT)Height;
    SetLastError(0);
    if (Width < Csbi.dwSize.X)
    {
        Ok = SetConsoleWindowInfo(hOut, TRUE, &View);
        if (Ok) Ok = SetConsoleScreenBufferSize(hOut, Size);
    }
    else
    {
        Ok = SetConsoleScreenBufferSize(hOut, Size);
        if (Ok) Ok = SetConsoleWindowInfo(hOut, TRUE, &View);
    }
    if (Error) *Error = Ok ? 0 : GetLastError();
    return Ok;
}

/* The text of the rows as strings: no trailing blanks, the second cell of a wide character skipped */
static CHAR Screen[512][300];

static VOID ReadScreen(int Height)
{
    CONSOLE_SCREEN_BUFFER_INFO Csbi;
    static CHAR_INFO Cells[20 * 300];
    int y0, y, x;

    Info(&Csbi);
    ZeroMemory(Screen, sizeof(Screen));
    for (y0 = 0; y0 < Height && y0 < 512; y0 += 20)
    {
        COORD Size, Origin = {0, 0};
        SMALL_RECT Rect;
        int Rows = min(20, Height - y0);

        Size.X = Csbi.dwSize.X;
        Size.Y = (SHORT)Rows;
        Rect.Left = 0;
        Rect.Right = Csbi.dwSize.X - 1;
        Rect.Top = (SHORT)y0;
        Rect.Bottom = (SHORT)(y0 + Rows - 1);
        if (!ReadConsoleOutputW(hOut, Cells, Size, Origin, &Rect))
        {
            Fail("ReadConsoleOutputW rows %d.. failed with %lu", y0, GetLastError());
            return;
        }
        for (y = 0; y < Rows; y++)
        {
            int o = 0;

            for (x = 0; x < Csbi.dwSize.X; x++)
            {
                CHAR_INFO *Cell = &Cells[y * Csbi.dwSize.X + x];
                WCHAR c = Cell->Char.UnicodeChar;

                if (Cell->Attributes & COMMON_LVB_TRAILING_BYTE) continue;
                Screen[y0 + y][o++] = (c >= 0x20 && c < 0x100) ? (CHAR)c : '@';
                /* The flags of the two cells of a wide character are hidden from programs of this version: the second cell holds a blank or the character */
                if (c >= 0x2E80 && x + 1 < Csbi.dwSize.X)
                {
                    CHAR_INFO *Next = &Cells[y * Csbi.dwSize.X + x + 1];

                    if (Next->Char.UnicodeChar == L' ' || Next->Char.UnicodeChar == c) x++;
                }
            }
            while (o > 0 && Screen[y0 + y][o - 1] == ' ') o--;
            Screen[y0 + y][o] = 0;
        }
    }
}

/* The rows from the top equal Expected, every row below is empty */
static VOID CheckRows(const char *What, const ROWS *Expected, int Height)
{
    int y, Bad = 0;

    ReadScreen(Height);
    for (y = 0; y < Height && y < 512 && Bad < 4; y++)
    {
        const char *Want = (y < Expected->n) ? Expected->s[y] : "";

        if (strcmp(Screen[y], Want))
        {
            Fail("%s: row %d is \"%s\", expected \"%s\"", What, y, Screen[y], Want);
            Bad++;
        }
    }
}

/* ---- phase 1: what is joined, what is not ---- */

/* The rows of a logical line cut at Width, without trailing blanks */
static VOID AddSplit(ROWS *r, const char *Line, int Width)
{
    int Len = (int)strlen(Line), i, n;

    if (Len == 0)
    {
        Add(r, "");
        return;
    }
    for (i = 0; i < Len; i += Width)
    {
        char *Row;

        n = min(Width, Len - i);
        Row = Alloc(n);
        memcpy(Row, Line + i, n);
        Row[n] = 0;
        while (n > 0 && Row[n - 1] == ' ') Row[--n] = 0;
        Add(r, Row);
    }
}

static VOID Phase1(VOID)
{
    ROWS Before = {{0}, 0}, Narrow = {{0}, 0};
    CONSOLE_SCREEN_BUFFER_INFO Csbi;
    DWORD Mode;
    int Resize, r;
    COORD Last;

    if (!Setup(BUFW, 100, 0)) return;

    /* a: a full row, CRLF, text: the blank row of the CRLF is part of the line (consumed on narrowing) */
    r = Before.n;
    At(0, r);
    Wc(Cat(Rp(0, BUFW), "\r\nTAILA\r\n"));
    Add(&Before, Rp(0, BUFW)); Add(&Before, ""); Add(&Before, "TAILA"); Add(&Before, "");
    AddSplit(&Narrow, Rp(0, BUFW), NARROWW); Add(&Narrow, "TAILA"); Add(&Narrow, "");

    /* b: more than a row wraps, the continuation is joined */
    r = Before.n;
    At(0, r);
    Wc(Cat(Rp(0, BUFW + 10), "\r\n"));
    Add(&Before, Rp(0, BUFW)); Add(&Before, Rp(BUFW, BUFW + 10)); Add(&Before, "");
    AddSplit(&Narrow, Rp(0, BUFW + 10), NARROWW); Add(&Narrow, "");

    /* c1: an API write that reaches the last column is a wrapped row, the next row is glued on */
    r = Before.n;
    Api(0, r, Rp(0, BUFW));
    Api(0, r + 1, "NEXTC");
    Add(&Before, Rp(0, BUFW)); Add(&Before, "NEXTC"); Add(&Before, "");
    AddSplit(&Narrow, Cat(Rp(0, BUFW), "NEXTC"), NARROWW); Add(&Narrow, "");

    /* c2: the last column is never written: not wrapped, nothing is glued although the cells look the same */
    r = Before.n;
    Api(0, r, Rp(0, BUFW - 1));
    Api(0, r + 1, "NEXT2");
    Add(&Before, Rp(0, BUFW - 1)); Add(&Before, "NEXT2"); Add(&Before, "");
    AddSplit(&Narrow, Rp(0, BUFW - 1), NARROWW); Add(&Narrow, "NEXT2"); Add(&Narrow, "");

    /* c3: WriteConsoleOutputW of two full rows; the empty row after the last full row is consumed too */
    r = Before.n;
    {
        CHAR_INFO Block[2 * BUFW];
        COORD Size = {BUFW, 2}, Origin = {0, 0};
        SMALL_RECT Rect;
        int i;

        for (i = 0; i < 2 * BUFW; i++)
        {
            Block[i].Char.UnicodeChar = (WCHAR)(i < BUFW ? 'B' : 'C');
            Block[i].Attributes = 7;
        }
        Rect.Left = 0; Rect.Right = BUFW - 1; Rect.Top = (SHORT)r; Rect.Bottom = (SHORT)(r + 1);
        WriteConsoleOutputW(hOut, Block, Size, Origin, &Rect);
    }
    Add(&Before, Rep('B', BUFW)); Add(&Before, Rep('C', BUFW)); Add(&Before, "");
    AddSplit(&Narrow, Cat(Rep('B', BUFW), Rep('C', BUFW)), NARROWW);   /* no empty row: it was part of the line */

    /* d: FillConsoleOutputCharacterW over more than a row wraps like text */
    r = Before.n;
    Fill(L'F', BUFW + 10, 0, r);
    Add(&Before, Rep('F', BUFW)); Add(&Before, Rep('F', 10)); Add(&Before, "");
    AddSplit(&Narrow, Rep('F', BUFW + 10), NARROWW); Add(&Narrow, "");

    /* d3: FillConsoleOutputCharacterW of a full-width character wraps like text as well (55 characters: 50 cells pairs fill a row) */
    r = Before.n;
    Fill(0x4E2D, 55, 0, r);
    Add(&Before, Rep('@', BUFW / 2)); Add(&Before, Rep('@', 5)); Add(&Before, "");
    Add(&Narrow, Rep('@', NARROWW / 2)); Add(&Narrow, Rep('@', 55 - NARROWW / 2)); Add(&Narrow, "");

    /* d4: from the last cell of a row the cell is left blank and the characters go on in the next row: the row is not wrapped */
    r = Before.n;
    Api(0, r, Rep('k', BUFW - 1));
    Fill(0x4E2D, 3, BUFW - 1, r);
    Add(&Before, Rep('k', BUFW - 1)); Add(&Before, Rep('@', 3)); Add(&Before, "");
    AddSplit(&Narrow, Rep('k', BUFW - 1), NARROWW); Add(&Narrow, Rep('@', 3)); Add(&Narrow, "");   /* measured: the row is not wrapped, the padding blank ends it */

    /* d2: a Fill with blanks (a cls) of a whole row marks nothing */
    r = Before.n;
    Fill(L' ', BUFW, 0, r);
    Api(0, r + 1, "NEXTD");
    Add(&Before, ""); Add(&Before, "NEXTD"); Add(&Before, "");
    Add(&Narrow, ""); Add(&Narrow, "NEXTD"); Add(&Narrow, "");

    /* e: erase line (virtual terminal) clears the mark of the row: the next row is not glued */
    GetConsoleMode(hOut, &Mode);
    SetConsoleMode(hOut, Mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    r = Before.n;
    At(0, r);
    Wc(Cat(Rp(0, BUFW + 10), "\r\n"));
    At(0, r);
    Wc("\x1b[2KY");
    Add(&Before, "Y"); Add(&Before, Rp(BUFW, BUFW + 10)); Add(&Before, "");
    Add(&Narrow, "Y"); Add(&Narrow, Rp(BUFW, BUFW + 10)); Add(&Narrow, "");

    /* f: ScrollConsoleScreenBufferW carries the wrapped rows with it, the rows it fills are not wrapped */
    r = Before.n;
    At(0, r);
    Wc(Cat(Rp(0, BUFW + 10), "\r\n"));
    {
        SMALL_RECT Src;
        CHAR_INFO FillCell;
        COORD Dest;

        Src.Left = 0; Src.Right = BUFW - 1; Src.Top = (SHORT)r; Src.Bottom = (SHORT)(r + 1);
        Dest.X = 0; Dest.Y = (SHORT)(r + 3);
        FillCell.Char.UnicodeChar = L' ';
        FillCell.Attributes = 7;
        ScrollConsoleScreenBufferW(hOut, &Src, NULL, Dest, &FillCell);
    }
    Add(&Before, ""); Add(&Before, ""); Add(&Before, ""); Add(&Before, Rp(0, BUFW)); Add(&Before, Rp(BUFW, BUFW + 10)); Add(&Before, "");
    Add(&Narrow, ""); Add(&Narrow, ""); Add(&Narrow, ""); AddSplit(&Narrow, Rp(0, BUFW + 10), NARROWW); Add(&Narrow, "");

    /* g1: a wide character that does not fit the last column leaves a padding blank, dropped when joined */
    r = Before.n;
    At(0, r);
    Wc(Cat3(Rep('b', BUFW - 1), "@tl", "\r\n"));
    Add(&Before, Rep('b', BUFW - 1)); Add(&Before, "@tl"); Add(&Before, "");
    AddSplit(&Narrow, Cat(Rep('b', BUFW - 1), "@tl"), NARROWW); Add(&Narrow, "");

    /* g2: a wide character that fits at the old width but would straddle the new boundary moves whole */
    r = Before.n;
    At(0, r);
    Wc(Cat3(Rep('c', NARROWW - 1), "@tl", "\r\n"));
    Add(&Before, Cat(Rep('c', NARROWW - 1), "@tl")); Add(&Before, "");
    Add(&Narrow, Rep('c', NARROWW - 1)); Add(&Narrow, "@tl"); Add(&Narrow, "");

    /* g3: a wide character that ends exactly at the new width stays on the row */
    r = Before.n;
    At(0, r);
    Wc(Cat3(Rep('d', NARROWW - 2), "@tl", "\r\n"));
    Add(&Before, Cat(Rep('d', NARROWW - 2), "@tl")); Add(&Before, "");
    Add(&Narrow, Cat(Rep('d', NARROWW - 2), "@")); Add(&Narrow, "tl"); Add(&Narrow, "");

    /* h1: blanks (cells) at the end of a full row are kept inside the line */
    r = Before.n;
    At(0, r);
    Wc(Cat3(Rep('a', BUFW - 10), Rep(' ', 10), "bbbb\r\n"));
    Add(&Before, Rep('a', BUFW - 10)); Add(&Before, "bbbb"); Add(&Before, "");
    AddSplit(&Narrow, Cat3(Rep('a', BUFW - 10), Rep(' ', 10), "bbbb"), NARROWW); Add(&Narrow, "");

    /* h2: a tab is made of blank cells, which stay in the line when it is re-wrapped (here across the new boundary) */
    r = Before.n;
    At(0, r);
    Wc(Cat3(Rep('a', NARROWW - 5), "\t", Cat(Rep('t', 50), "\r\n")));
    {
        const char *Line = Cat3(Rep('a', NARROWW - 5), Rep(' ', 72 - (NARROWW - 5)), Rep('t', 50));   /* the tab stops are 8 columns apart */

        AddSplit(&Before, Line, BUFW);
        AddSplit(&Narrow, Line, NARROWW);
    }
    Add(&Before, ""); Add(&Narrow, "");

    /* h3: trailing blanks and a hard newline: two lines */
    r = Before.n;
    At(0, r);
    Wc(Cat("x", Cat(Rep(' ', 5), "\r\ny\r\n")));
    Add(&Before, "x"); Add(&Before, "y"); Add(&Before, "");
    Add(&Narrow, "x"); Add(&Narrow, "y"); Add(&Narrow, "");

    /* h4: blanks across the new boundary are cells of the line */
    r = Before.n;
    At(0, r);
    Wc(Cat3(Rep('e', NARROWW - 5), Rep(' ', 10), "tail5\r\n"));
    {
        const char *Line = Cat3(Rep('e', NARROWW - 5), Rep(' ', 10), "tail5");

        Add(&Before, Line);
        AddSplit(&Narrow, Line, NARROWW);
    }
    Add(&Before, ""); Add(&Narrow, "");

    SetConsoleMode(hOut, Mode);
    Collect(200, &Resize, &Last);
    CheckRows("before", &Before, 100);

    /* i: the buffer cannot be narrower than the window; nothing changes when it is refused */
    {
        COORD Size;
        BOOL Ok;

        Size.X = NARROWW;
        Size.Y = 100;
        SetLastError(0);
        Ok = SetConsoleScreenBufferSize(hOut, Size);
        CHECK(!Ok && GetLastError() == ERROR_INVALID_PARAMETER, "buffer narrower than the window: returned %d, error %lu", Ok, GetLastError());
        Info(&Csbi);
        CHECK(Csbi.dwSize.X == BUFW, "buffer narrower than the window: the width is %d", Csbi.dwSize.X);
        Collect(300, &Resize, &Last);
        CHECK(Resize == 0, "buffer narrower than the window: %d WINDOW_BUFFER_SIZE_EVENT records", Resize);
    }

    /* the window first: an event that carries the unchanged buffer size */
    {
        SMALL_RECT View = {0, 0, NARROWW - 1, WINH - 1};

        CHECK(SetConsoleWindowInfo(hOut, TRUE, &View), "narrow window: error %lu", GetLastError());
        Collect(500, &Resize, &Last);
        CHECK(Resize == 1 && Last.X == BUFW && Last.Y == 100, "narrow window: %d events, the last %dx%d, expected 1 of %dx100", Resize, Last.X, Last.Y, BUFW);
    }
    {
        COORD Size = {NARROWW, 100};

        CHECK(SetConsoleScreenBufferSize(hOut, Size), "narrow buffer: error %lu", GetLastError());
        Collect(500, &Resize, &Last);
        CHECK(Resize == 1 && Last.X == NARROWW && Last.Y == 100, "narrow buffer: %d events, the last %dx%d, expected 1 of %dx100", Resize, Last.X, Last.Y, NARROWW);
    }
    CheckRows("narrow", &Narrow, 100);

    /* wider again: the same rows as before, one event for the buffer and one for the window */
    {
        COORD Size = {BUFW, 100};
        SMALL_RECT View = {0, 0, BUFW - 1, WINH - 1};

        CHECK(SetConsoleScreenBufferSize(hOut, Size), "wide buffer: error %lu", GetLastError());
        Collect(500, &Resize, &Last);
        CHECK(Resize == 1 && Last.X == BUFW && Last.Y == 100, "wide buffer: %d events, the last %dx%d, expected 1 of %dx100", Resize, Last.X, Last.Y, BUFW);
        CHECK(SetConsoleWindowInfo(hOut, TRUE, &View), "wide window: error %lu", GetLastError());
        Collect(500, &Resize, &Last);
        CHECK(Resize == 1, "wide window: %d events, expected 1", Resize);
    }
    CheckRows("widened", &Before, 100);
}

/* ---- phase 2: output scrolls past wrapped lines; the narrower buffer needs more rows than it has ---- */

#define OVER_H 40
#define OVER_LEN (2 * BUFW)

static const char *OverLine(int n)
{
    char *s = Alloc(OVER_LEN);
    int i;

    s[0] = 'L';
    s[1] = (char)('0' + n / 10);
    s[2] = (char)('0' + n % 10);
    for (i = 3; i < OVER_LEN; i++) s[i] = (char)('A' + i % 26);
    s[OVER_LEN] = 0;
    return s;
}

static VOID Phase2(VOID)
{
    ROWS Narrow = {{0}, 0}, Widened = {{0}, 0};
    CONSOLE_SCREEN_BUFFER_INFO Csbi;
    int i;
    DWORD Error;

    if (!Setup(BUFW, OVER_H, 0)) return;

    /* 25 lines of two full rows and CRLF (the CRLF leaves an empty row after each): the output scrolls, wrapped rows move up with it */
    for (i = 0; i < 25; i++)
        Wc(Cat(OverLine(i), "\r\n"));
    Info(&Csbi);
    CHECK(Csbi.dwCursorPosition.Y == OVER_H - 1, "scrolled: the cursor is on row %d", Csbi.dwCursorPosition.Y);

    /* the narrower buffer needs about 60 rows of 40: the oldest are dropped, lines 12..24 stay, three rows each */
    CHECK(SetWidth(NARROWW, OVER_H, -1, &Error), "narrow: error %lu", Error);
    for (i = 12; i < 25; i++)
        AddSplit(&Narrow, OverLine(i), NARROWW);
    Add(&Narrow, "");
    CheckRows("overflow narrow", &Narrow, OVER_H);
    Info(&Csbi);
    CHECK(Csbi.dwCursorPosition.Y == Narrow.n - 1 && Csbi.dwCursorPosition.X == 0, "overflow narrow: the cursor is at (%d,%d), expected (0,%d)",
          Csbi.dwCursorPosition.X, Csbi.dwCursorPosition.Y, Narrow.n - 1);
    CHECK(Csbi.srWindow.Top <= Csbi.dwCursorPosition.Y && Csbi.srWindow.Bottom >= Csbi.dwCursorPosition.Y,
          "overflow narrow: the window rows %d..%d do not show the cursor row %d", Csbi.srWindow.Top, Csbi.srWindow.Bottom, Csbi.dwCursorPosition.Y);

    /* wider again: the lines that were dropped do not come back */
    CHECK(SetWidth(BUFW, OVER_H, -1, &Error), "widen: error %lu", Error);
    for (i = 12; i < 25; i++)
    {
        AddSplit(&Widened, OverLine(i), BUFW);
        Add(&Widened, "");      /* the empty row the CRLF left after the full row, restored */
    }
    Add(&Widened, "");
    CheckRows("overflow widened", &Widened, OVER_H);
    Info(&Csbi);
    CHECK(Csbi.dwCursorPosition.Y == Widened.n - 1 && Csbi.dwCursorPosition.X == 0, "overflow widened: the cursor is at (%d,%d), expected (0,%d)",
          Csbi.dwCursorPosition.X, Csbi.dwCursorPosition.Y, Widened.n - 1);
}

/* ---- phases 3..5: the cursor follows its text ---- */

/* what: 0 = (3,1) -> (33,1); 1 = (80,0) -> (10,1); 2 = the window scrolled, (4,41) -> (34,41) */
static VOID PhaseCursor(int What)
{
    static const int FromX[3] = {3, 80, 4}, FromY[3] = {1, 0, 41}, ToX[3] = {33, 10, 34}, ToY[3] = {1, 1, 41};
    CONSOLE_SCREEN_BUFFER_INFO Csbi;
    int Top = (What == 2) ? 30 : 0, Row = (What == 2) ? 40 : 0;
    DWORD Error;

    if (!Setup(BUFW, 100, Top)) return;
    At(0, Row);
    Wc(Rp(0, BUFW + 10));
    At(FromX[What], FromY[What]);
    Info(&Csbi);
    CHECK(Csbi.dwCursorPosition.X == FromX[What] && Csbi.dwCursorPosition.Y == FromY[What], "case %d: the cursor is at (%d,%d) before", What,
          Csbi.dwCursorPosition.X, Csbi.dwCursorPosition.Y);
    CHECK(SetWidth(NARROWW, 100, Top, &Error), "case %d: narrow: error %lu", What, Error);
    Info(&Csbi);
    CHECK(Csbi.dwCursorPosition.X == ToX[What] && Csbi.dwCursorPosition.Y == ToY[What], "case %d: narrowed: the cursor is at (%d,%d), expected (%d,%d)",
          What, Csbi.dwCursorPosition.X, Csbi.dwCursorPosition.Y, ToX[What], ToY[What]);
    CHECK(Csbi.srWindow.Top <= Csbi.dwCursorPosition.Y && Csbi.srWindow.Bottom >= Csbi.dwCursorPosition.Y,
          "case %d: narrowed: the window rows %d..%d do not show the cursor row %d", What, Csbi.srWindow.Top, Csbi.srWindow.Bottom, Csbi.dwCursorPosition.Y);
}

/* ---- phase 6: the selection ---- */

static VOID Key(WORD Vk, BOOL Up)
{
    INPUT In;

    ZeroMemory(&In, sizeof(In));
    In.type = INPUT_KEYBOARD;
    In.ki.wVk = Vk;
    In.ki.wScan = (WORD)MapVirtualKeyW(Vk, 0);
    In.ki.dwFlags = Up ? KEYEVENTF_KEYUP : 0;
    SendInput(1, &In, sizeof(In));
    Sleep(40);
}

static VOID SetWindowWidth(int Delta)
{
    RECT Rect;

    GetWindowRect(hWnd, &Rect);
    SetWindowPos(hWnd, NULL, 0, 0, Rect.right - Rect.left + Delta, Rect.bottom - Rect.top, SWP_NOMOVE | SWP_NOZORDER);
}

static VOID SetWindowHeight(int Delta)
{
    RECT Rect;

    GetWindowRect(hWnd, &Rect);
    SetWindowPos(hWnd, NULL, 0, 0, Rect.right - Rect.left, Rect.bottom - Rect.top + Delta, SWP_NOMOVE | SWP_NOZORDER);
}

static VOID Phase6(VOID)
{
    CONSOLE_SELECTION_INFO Sel, Sel2;
    DWORD Mode;
    int i, Dummy;
    COORD Last;
    RECT ClientRect, Screen;
    POINT P0, P1;
    CONSOLE_SCREEN_BUFFER_INFO Csbi;
    int Cw, Ch;

    if (!Setup(BUFW, 100, 0)) return;
    for (i = 0; i < 9; i++)
        Wc(Cat(Rp(0, 100), "\r\n"));
    SetWindowPos(hWnd, NULL, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    for (i = 0; i < 6 && GetForegroundWindow() != hWnd; i++)
    {
        keybd_event(VK_MENU, 0, 0, 0);
        keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
        SetForegroundWindow(hWnd);
        Sleep(200);
    }
    if (GetForegroundWindow() != hWnd)
    {
        fprintf(Report, "SKIP the console window cannot be brought to the foreground\n");
        return;
    }
    GetConsoleMode(hIn, &Mode);
    SetConsoleMode(hIn, ENABLE_EXTENDED_FLAGS | ENABLE_QUICK_EDIT_MODE | ENABLE_WINDOW_INPUT | ENABLE_MOUSE_INPUT);
    Info(&Csbi);
    GetClientRect(hWnd, &ClientRect);
    Cw = ClientRect.right / (Csbi.srWindow.Right - Csbi.srWindow.Left + 1);
    Ch = ClientRect.bottom / (Csbi.srWindow.Bottom - Csbi.srWindow.Top + 1);
    if (Cw <= 0 || Ch <= 0)
    {
        fprintf(Report, "SKIP the size of a character cell is unknown\n");
        return;
    }
    P0.x = 10 * Cw + Cw / 2; P0.y = 2 * Ch + Ch / 2;
    P1.x = 30 * Cw + Cw / 2; P1.y = 5 * Ch + Ch / 2;
    ClientToScreen(hWnd, &P0);
    ClientToScreen(hWnd, &P1);
    GetWindowRect(GetDesktopWindow(), &Screen);
    SetCursorPos(P0.x, P0.y); Sleep(100);
    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0); Sleep(100);
    SetCursorPos((P0.x + P1.x) / 2, (P0.y + P1.y) / 2); Sleep(100);
    SetCursorPos(P1.x, P1.y); Sleep(150);
    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
    Collect(500, &Dummy, &Last);

    ZeroMemory(&Sel, sizeof(Sel));
    GetConsoleSelectionInfo(&Sel);
    if (!(Sel.dwFlags & CONSOLE_SELECTION_NOT_EMPTY))
    {
        fprintf(Report, "SKIP the mouse selection did not start (flags %08lx)\n", Sel.dwFlags);
        return;
    }
    /* a height-only change keeps the selection */
    SetWindowHeight(-96);
    Collect(1500, &Dummy, &Last);
    ZeroMemory(&Sel2, sizeof(Sel2));
    GetConsoleSelectionInfo(&Sel2);
    CHECK(Sel2.dwFlags == Sel.dwFlags && !memcmp(&Sel2.srSelection, &Sel.srSelection, sizeof(Sel.srSelection)),
          "a lower window: the selection flags %08lx rect (%d,%d)-(%d,%d), were %08lx (%d,%d)-(%d,%d)", Sel2.dwFlags,
          Sel2.srSelection.Left, Sel2.srSelection.Top, Sel2.srSelection.Right, Sel2.srSelection.Bottom, Sel.dwFlags,
          Sel.srSelection.Left, Sel.srSelection.Top, Sel.srSelection.Right, Sel.srSelection.Bottom);
    /* a change of the width clears it, widening again does not bring it back */
    SetWindowWidth(-240);
    Collect(2000, &Dummy, &Last);
    ZeroMemory(&Sel2, sizeof(Sel2));
    GetConsoleSelectionInfo(&Sel2);
    CHECK(Sel2.dwFlags == 0, "a narrower window: the selection flags are %08lx, expected 0", Sel2.dwFlags);
    SetWindowWidth(240);
    Collect(2000, &Dummy, &Last);
    ZeroMemory(&Sel2, sizeof(Sel2));
    GetConsoleSelectionInfo(&Sel2);
    CHECK(Sel2.dwFlags == 0, "wider again: the selection flags are %08lx, expected 0", Sel2.dwFlags);
    Key(VK_ESCAPE, FALSE);
    Key(VK_ESCAPE, TRUE);
    (void)Screen;
}

/* ---- phase 7: the window path, and a screen buffer that is not the active one ---- */

static VOID Phase7(VOID)
{
    HANDLE hOther;
    CONSOLE_SCREEN_BUFFER_INFO Csbi, Other;
    COORD Size = {BUFW, 50};
    int Dummy, W2;
    COORD Last;
    ROWS Narrow = {{0}, 0}, Widened = {{0}, 0};

    if (!Setup(BUFW, 50, 0)) return;
    hOther = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CONSOLE_TEXTMODE_BUFFER, NULL);
    if (hOther == INVALID_HANDLE_VALUE)
    {
        fprintf(Report, "SKIP CreateConsoleScreenBuffer failed with %lu\n", GetLastError());
        return;
    }
    SetConsoleScreenBufferSize(hOther, Size);
    {
        HANDLE hSave = hOut;
        WCHAR w[BUFW + 10];
        DWORD n;
        int i;

        for (i = 0; i < BUFW + 10; i++) w[i] = (WCHAR)('A' + i % 26);
        hOut = hOther;
        At(0, 0);
        WriteConsoleW(hOther, w, BUFW + 10, &n, NULL);
        Api(0, 3, "NEXTI");
        hOut = hSave;
    }
    Wc(Cat(Rp(0, BUFW + 10), "\r\n"));
    Wc("END\r\n");
    ShowWindow(hWnd, SW_RESTORE);
    Collect(300, &Dummy, &Last);

    /* the window gets narrower with the mouse: the buffer follows it and the active text is re-wrapped */
    SetWindowWidth(-240);
    Collect(2500, &Dummy, &Last);
    Info(&Csbi);
    W2 = Csbi.dwSize.X;
    CHECK(W2 < BUFW && W2 >= 55, "narrower window: the buffer is %d columns wide", W2);
    if (W2 < BUFW && W2 >= 55)
    {
        AddSplit(&Narrow, Rp(0, BUFW + 10), W2); Add(&Narrow, "END");
        CheckRows("window path narrow", &Narrow, 50);
    }
    /* the other screen buffer was not touched */
    Info(&Other);
    GetConsoleScreenBufferInfo(hOther, &Other);
    CHECK(Other.dwSize.X == BUFW && Other.dwSize.Y == 50, "the other buffer is %dx%d, expected %dx50", Other.dwSize.X, Other.dwSize.Y, BUFW);
    {
        WCHAR Row[BUFW];
        COORD Origin = {0, 0};
        DWORD Read = 0;
        int i, Wrong = 0;

        ReadConsoleOutputCharacterW(hOther, Row, BUFW, Origin, &Read);
        for (i = 0; i < BUFW && i < (int)Read; i++)
            if (Row[i] != (WCHAR)('A' + i % 26)) Wrong++;
        CHECK(Read == BUFW && Wrong == 0, "the other buffer: its first row changed (%d of %lu cells)", Wrong, Read);
    }
    SetWindowWidth(240);
    Collect(2500, &Dummy, &Last);
    Add(&Widened, Rp(0, BUFW)); Add(&Widened, Rp(BUFW, BUFW + 10)); Add(&Widened, "END");
    Info(&Csbi);
    if (Csbi.dwSize.X == BUFW)
        CheckRows("window path widened", &Widened, 50);
    CloseHandle(hOther);
}

/* ---- the processes ---- */

static DWORD ChildMain(int Phase, PCWSTR ReportFile)
{
    CHAR Narrow[MAX_PATH];
    DWORD Mode;

    WideCharToMultiByte(CP_ACP, 0, ReportFile, -1, Narrow, sizeof(Narrow), NULL, NULL);
    Report = fopen(Narrow, "w");
    if (!Report) return 0xFFFF;
    hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    hWnd = GetConsoleWindow();
    if (hIn == INVALID_HANDLE_VALUE || hOut == INVALID_HANDLE_VALUE || !hWnd)
    {
        fprintf(Report, "SKIP no console window\n");
        fclose(Report);
        return 0;
    }
    GetConsoleMode(hIn, &Mode);
    SetConsoleMode(hIn, ENABLE_WINDOW_INPUT);
    ShowWindow(hWnd, SW_RESTORE);
    Sleep(300);

    switch (Phase)
    {
        case 1: Phase1(); break;
        case 2: Phase2(); break;
        case 3: case 4: case 5: PhaseCursor(Phase - 3); break;
        case 6: Phase6(); break;
        case 7: Phase7(); break;
    }
    SetConsoleMode(hIn, Mode);
    fclose(Report);
    return Failures;
}

static VOID RunPhase(int Phase, PCWSTR FileName)
{
    WCHAR TempPath[MAX_PATH], ReportFile[MAX_PATH], CommandLine[3 * MAX_PATH];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    DWORD ExitCode = 0, Wait;
    FILE *File;
    char Line[512];

    GetTempPathW(_countof(TempPath), TempPath);
    StringCbPrintfW(ReportFile, sizeof(ReportFile), L"%lsconreflow-%lu-%d.txt", TempPath, GetCurrentProcessId(), Phase);
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleReflow child %d \"%ls\"", FileName, Phase, ReportFile);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        skip("phase %d: CreateProcessW failed with %lu\n", Phase, GetLastError());
        return;
    }
    CloseHandle(ProcessInfo.hThread);
    Wait = WaitForSingleObject(ProcessInfo.hProcess, 90000);
    ok(Wait == WAIT_OBJECT_0, "phase %d: the child did not end\n", Phase);
    if (Wait != WAIT_OBJECT_0)
    {
        TerminateProcess(ProcessInfo.hProcess, 1);
        CloseHandle(ProcessInfo.hProcess);
        DeleteFileW(ReportFile);
        return;
    }
    GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);
    CloseHandle(ProcessInfo.hProcess);

    File = _wfopen(ReportFile, L"r");
    if (File)
    {
        while (fgets(Line, sizeof(Line), File))
        {
            if (!strncmp(Line, "SKIP", 4))
            {
                skip("phase %d: %s", Phase, Line + 5);
                ExitCode = 0;
            }
            else
            {
                ok(0, "phase %d: %s", Phase, Line);
            }
        }
        fclose(File);
    }
    DeleteFileW(ReportFile);
    ok(ExitCode == 0, "phase %d: %lu checks failed\n", Phase, ExitCode);
}

START_TEST(ConsoleReflow)
{
    int argc, Phase;
    char **argv;
    WCHAR FileName[MAX_PATH];

    argc = winetest_get_mainargs(&argv);
    if (argc >= 5 && !strcmp(argv[2], "child"))
    {
        WCHAR Wide[MAX_PATH];

        MultiByteToWideChar(CP_ACP, 0, argv[4], -1, Wide, _countof(Wide));
        ExitProcess(ChildMain(atoi(argv[3]), Wide));
    }

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    for (Phase = 1; Phase <= PHASES; Phase++)
        RunPhase(Phase, FileName);
}
