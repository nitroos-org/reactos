/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SetConsoleWindowInfo at the edges of the screen buffer: what fits is taken, what does not is refused
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static VOID
CheckWindow(HANDLE hOut, SHORT Left, SHORT Top, SHORT Right, SHORT Bottom, PCSTR What)
{
    CONSOLE_SCREEN_BUFFER_INFO Info;

    ok(GetConsoleScreenBufferInfo(hOut, &Info), "%s: GetConsoleScreenBufferInfo failed: %lu\n", What, GetLastError());
    ok(Info.srWindow.Left == Left && Info.srWindow.Top == Top &&
       Info.srWindow.Right == Right && Info.srWindow.Bottom == Bottom,
       "%s: the window is (%d,%d)-(%d,%d), expected (%d,%d)-(%d,%d)\n", What,
       Info.srWindow.Left, Info.srWindow.Top, Info.srWindow.Right, Info.srWindow.Bottom,
       Left, Top, Right, Bottom);
}

static VOID
TryWindow(HANDLE hOut, BOOL Absolute, SHORT Left, SHORT Top, SHORT Right, SHORT Bottom, BOOL Expected, PCSTR What)
{
    SMALL_RECT Rect = { Left, Top, Right, Bottom };
    BOOL Success;
    DWORD Error;

    SetLastError(0xdeadbeef);
    Success = SetConsoleWindowInfo(hOut, Absolute, &Rect);
    Error = GetLastError();
    ok(Success == Expected, "%s: SetConsoleWindowInfo returned %d, expected %d (error %lu)\n",
       What, Success, Expected, Error);
    if (!Expected)
        ok(Error == ERROR_INVALID_PARAMETER, "%s: error %lu, expected %d\n", What, Error, ERROR_INVALID_PARAMETER);
}

START_TEST(ConsoleWindowRectBounds)
{
    HANDLE hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, 0, NULL);
    CONSOLE_SCREEN_BUFFER_INFO Org, Info;
    SHORT W, H;
    COORD Size;

    if (hOut == INVALID_HANDLE_VALUE)
    {
        skip("no console\n");
        return;
    }
    if (!GetConsoleScreenBufferInfo(hOut, &Org))
    {
        skip("no console info\n");
        CloseHandle(hOut);
        return;
    }

    /* A buffer of 80 x 50: a window of up to 80 x 50 fits, whatever the screen allows is cut by the largest size */
    TryWindow(hOut, TRUE, 0, 0, 0, 0, TRUE, "shrink to one cell");
    Size.X = 80;
    Size.Y = 50;
    ok(SetConsoleScreenBufferSize(hOut, Size), "SetConsoleScreenBufferSize failed: %lu\n", GetLastError());
    ok(GetConsoleScreenBufferInfo(hOut, &Info), "GetConsoleScreenBufferInfo failed: %lu\n", GetLastError());
    W = Info.dwSize.X;
    H = Info.dwSize.Y;
    ok(W == 80 && H == 50, "the buffer is %d x %d, expected 80 x 50\n", W, H);

    /* One cell at each corner of the buffer is taken */
    TryWindow(hOut, TRUE, 0, 0, 0, 0, TRUE, "one cell, top left");
    CheckWindow(hOut, 0, 0, 0, 0, "one cell, top left");
    TryWindow(hOut, TRUE, W - 1, H - 1, W - 1, H - 1, TRUE, "one cell, bottom right");
    CheckWindow(hOut, W - 1, H - 1, W - 1, H - 1, "one cell, bottom right");
    TryWindow(hOut, TRUE, W - 1, 0, W - 1, 0, TRUE, "one cell, top right");
    CheckWindow(hOut, W - 1, 0, W - 1, 0, "one cell, top right");
    TryWindow(hOut, TRUE, 0, H - 1, 0, H - 1, TRUE, "one cell, bottom left");
    CheckWindow(hOut, 0, H - 1, 0, H - 1, "one cell, bottom left");

    /* A window that ends on the last column and row of the buffer is taken */
    TryWindow(hOut, TRUE, W - 10, H - 5, W - 1, H - 1, TRUE, "ends on the last cell");
    CheckWindow(hOut, W - 10, H - 5, W - 1, H - 1, "ends on the last cell");

    /* An empty rectangle is refused, and the window stays */
    TryWindow(hOut, TRUE, 5, 5, 4, 9, FALSE, "Right below Left");
    TryWindow(hOut, TRUE, 5, 5, 9, 4, FALSE, "Bottom below Top");
    CheckWindow(hOut, W - 10, H - 5, W - 1, H - 1, "after the empty rectangles");

    /* Larger than the buffer is refused whatever the corner */
    TryWindow(hOut, TRUE, 0, 0, W, H, FALSE, "one past the buffer on both sides");
    TryWindow(hOut, TRUE, 0, 0, 32767, 32767, FALSE, "largest SHORT");
    TryWindow(hOut, TRUE, -32768, -32768, 32767, 32767, FALSE, "the whole SHORT range");
    CheckWindow(hOut, W - 10, H - 5, W - 1, H - 1, "after the refused rectangles");

    /* Relative: no change is a window of the same place and size */
    TryWindow(hOut, FALSE, 0, 0, 0, 0, TRUE, "relative, no change");
    CheckWindow(hOut, W - 10, H - 5, W - 1, H - 1, "relative, no change");

    /*
     * A negative Left or Top: the call succeeds and the window stays (Windows 10 22H2 measured, absolute and relative).
     * Windows also accepts a window that ends one cell past the buffer and then ends its console host: that is not
     * matched, such a window is refused above.
     */
    TryWindow(hOut, TRUE, -1, 0, 5, 5, TRUE, "negative Left");
    CheckWindow(hOut, W - 10, H - 5, W - 1, H - 1, "negative Left");
    TryWindow(hOut, TRUE, 0, -1, 5, 5, TRUE, "negative Top");
    CheckWindow(hOut, W - 10, H - 5, W - 1, H - 1, "negative Top");
    TryWindow(hOut, TRUE, -5, -5, 20, 20, TRUE, "negative Left and Top");
    CheckWindow(hOut, W - 10, H - 5, W - 1, H - 1, "negative Left and Top");
    TryWindow(hOut, FALSE, -1000, -1000, -1000, -1000, TRUE, "relative, far to the left and up");
    CheckWindow(hOut, W - 10, H - 5, W - 1, H - 1, "relative, far to the left and up");

    /* Restore */
    TryWindow(hOut, TRUE, 0, 0, 0, 0, TRUE, "restore step");
    SetConsoleScreenBufferSize(hOut, Org.dwSize);
    SetConsoleWindowInfo(hOut, TRUE, &Org.srWindow);
    CloseHandle(hOut);
}
