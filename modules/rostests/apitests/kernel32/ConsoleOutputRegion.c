/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ReadConsoleOutput with a region that has no cell in the screen buffer (and WriteConsoleOutput, which succeeds)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define SENTINEL 0xDDDD

static VOID
FillSentinel(CHAR_INFO *Cells, UINT Count)
{
    UINT i;

    for (i = 0; i < Count; i++)
    {
        Cells[i].Char.UnicodeChar = SENTINEL;
        Cells[i].Attributes = SENTINEL;
    }
}

START_TEST(ConsoleOutputRegion)
{
    HANDLE hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, 0, NULL);
    CONSOLE_SCREEN_BUFFER_INFO Info;
    CHAR_INFO Cells[6 * 3];
    COORD Size = { 6, 3 }, Zero = { 0, 0 };
    SMALL_RECT Rect;
    BOOL Ret;
    DWORD Error;
    UINT i;
    SHORT W;

    if (hOut == INVALID_HANDLE_VALUE || !GetConsoleScreenBufferInfo(hOut, &Info))
    {
        skip("no console\n");
        return;
    }
    W = Info.dwSize.X;

    /* Read, Unicode and ANSI: a region right of the buffer is refused with 87 and comes back empty */
    for (i = 0; i < 2; i++)
    {
        FillSentinel(Cells, _countof(Cells));
        Rect.Left = W; Rect.Top = 0; Rect.Right = W + 5; Rect.Bottom = 2;
        SetLastError(0xDEADBEEF);
        Ret = i ? ReadConsoleOutputA(hOut, Cells, Size, Zero, &Rect) : ReadConsoleOutputW(hOut, Cells, Size, Zero, &Rect);
        Error = GetLastError();
        ok(!Ret && Error == ERROR_INVALID_PARAMETER, "read %c outside: ret %d, error %lu\n", i ? 'A' : 'W', Ret, Error);
        ok(Rect.Left == W && Rect.Top == 0 && Rect.Right == W - 1 && Rect.Bottom == -1,
           "read %c outside: region l%d t%d r%d b%d\n", i ? 'A' : 'W', Rect.Left, Rect.Top, Rect.Right, Rect.Bottom);
        ok(Cells[0].Char.UnicodeChar == SENTINEL && Cells[17].Char.UnicodeChar == SENTINEL,
           "read %c outside: the caller buffer was changed\n", i ? 'A' : 'W');
    }

    /*
     * Write, Unicode and ANSI: a region right of the buffer is not refused, it succeeds and the region comes back as
     * it was (nothing is written). NOT MEASURED by us on Windows (VERIFY ON ORACLE); the Wine test
     * test_WriteConsoleOutput in kernel32_winetest console.c expects exactly this.
     */
    for (i = 0; i < 2; i++)
    {
        UINT c;

        for (c = 0; c < _countof(Cells); c++)
        {
            Cells[c].Char.UnicodeChar = L'x';
            Cells[c].Attributes = 7;
        }
        Rect.Left = W; Rect.Top = 0; Rect.Right = W + 5; Rect.Bottom = 2;
        SetLastError(0xDEADBEEF);
        Ret = i ? WriteConsoleOutputA(hOut, Cells, Size, Zero, &Rect) : WriteConsoleOutputW(hOut, Cells, Size, Zero, &Rect);
        ok(Ret, "write %c outside: failed with %lu\n", i ? 'A' : 'W', GetLastError());
        ok(Rect.Left == W && Rect.Top == 0 && Rect.Right == W + 5 && Rect.Bottom == 2,
           "write %c outside: region l%d t%d r%d b%d\n", i ? 'A' : 'W', Rect.Left, Rect.Top, Rect.Right, Rect.Bottom);
    }

    /* A region partly outside is cut to the buffer and succeeds, as before */
    FillSentinel(Cells, _countof(Cells));
    Rect.Left = W - 3; Rect.Top = 0; Rect.Right = W + 2; Rect.Bottom = 2;
    ok(ReadConsoleOutputW(hOut, Cells, Size, Zero, &Rect), "read partly outside failed: %lu\n", GetLastError());
    ok(Rect.Left == W - 3 && Rect.Top == 0 && Rect.Right == W - 1 && Rect.Bottom == 2,
       "read partly outside: region l%d t%d r%d b%d\n", Rect.Left, Rect.Top, Rect.Right, Rect.Bottom);
    ok(Cells[3].Char.UnicodeChar == SENTINEL, "read partly outside: a cell beyond the cut was written\n");

    CloseHandle(hOut);
}
