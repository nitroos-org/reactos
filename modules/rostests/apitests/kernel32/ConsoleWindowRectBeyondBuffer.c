/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SetConsoleWindowInfo refuses a window that does not lie inside the screen buffer
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static VOID
Refused(HANDLE hOut, BOOL Absolute, SHORT Left, SHORT Top, SHORT Right, SHORT Bottom, PCSTR What)
{
    SMALL_RECT Rect = { Left, Top, Right, Bottom };
    CONSOLE_SCREEN_BUFFER_INFO Before, After;
    BOOL Success;
    DWORD Error;

    ok(GetConsoleScreenBufferInfo(hOut, &Before), "%s: info failed: %lu\n", What, GetLastError());
    SetLastError(0xdeadbeef);
    Success = SetConsoleWindowInfo(hOut, Absolute, &Rect);
    Error = GetLastError();
    ok(!Success, "%s: the window was taken\n", What);
    ok(Success || Error == ERROR_INVALID_PARAMETER, "%s: error %lu\n", What, Error);
    ok(GetConsoleScreenBufferInfo(hOut, &After), "%s: info failed: %lu\n", What, GetLastError());
    ok(After.srWindow.Left == Before.srWindow.Left && After.srWindow.Top == Before.srWindow.Top &&
       After.srWindow.Right == Before.srWindow.Right && After.srWindow.Bottom == Before.srWindow.Bottom,
       "%s: the window changed to (%d,%d)-(%d,%d)\n", What,
       After.srWindow.Left, After.srWindow.Top, After.srWindow.Right, After.srWindow.Bottom);
    ok(After.srWindow.Left >= 0 && After.srWindow.Top >= 0 &&
       After.srWindow.Right < After.dwSize.X && After.srWindow.Bottom < After.dwSize.Y &&
       After.srWindow.Left <= After.srWindow.Right && After.srWindow.Top <= After.srWindow.Bottom,
       "%s: the window is not inside the buffer\n", What);
}

START_TEST(ConsoleWindowRectBeyondBuffer)
{
    HANDLE hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, 0, NULL);
    CONSOLE_SCREEN_BUFFER_INFO Org, Info;
    SMALL_RECT Small = { 0, 0, 9, 4 };
    COORD Size = { 80, 50 };
    SHORT W, H;

    if (hOut == INVALID_HANDLE_VALUE || !GetConsoleScreenBufferInfo(hOut, &Org))
    {
        skip("no console\n");
        return;
    }
    SetConsoleWindowInfo(hOut, TRUE, &Small);
    ok(SetConsoleScreenBufferSize(hOut, Size), "SetConsoleScreenBufferSize failed: %lu\n", GetLastError());
    ok(GetConsoleScreenBufferInfo(hOut, &Info), "info failed: %lu\n", GetLastError());
    W = Info.dwSize.X;
    H = Info.dwSize.Y;

    /* The last column or row is W - 1 / H - 1: one past it is outside */
    Refused(hOut, TRUE, W - 9, 0, W, 4, "Right is one past the buffer");
    Refused(hOut, TRUE, 0, H - 4, 9, H, "Bottom is one past the buffer");
    Refused(hOut, TRUE, W, 0, W + 8, 4, "Left is one past the buffer");
    Refused(hOut, TRUE, 0, H, 9, H + 4, "Top is one past the buffer");
    Refused(hOut, TRUE, 32767, 0, 32767, 0, "largest SHORT corner");
    Refused(hOut, TRUE, 0, 32767, 0, 32767, "largest SHORT row");
    /* Negative corners are shifted to 0 and may then end beyond the buffer */
    Refused(hOut, TRUE, -5, -5, W - 3, H - 3, "shifted past the buffer");
    /* Relative: the sums are made in more than 16 bits */
    Refused(hOut, FALSE, 32767, 32767, 32767, 32767, "relative, largest SHORT");
    Refused(hOut, FALSE, W, 0, W, 0, "relative, one past on the right");
    Refused(hOut, FALSE, -32768, -32768, 0, 0, "relative, smallest SHORT");

    SetConsoleWindowInfo(hOut, TRUE, &Small);
    SetConsoleScreenBufferSize(hOut, Org.dwSize);
    SetConsoleWindowInfo(hOut, TRUE, &Org.srWindow);
    CloseHandle(hOut);
}
