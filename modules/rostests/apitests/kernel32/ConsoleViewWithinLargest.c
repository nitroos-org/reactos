/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window of a console is never larger than the largest console window it reports
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define TEST_SWP_NOMOVE     0x0002
#define TEST_SWP_NOZORDER   0x0004
#define TEST_SWP_NOACTIVATE 0x0010

typedef BOOL (WINAPI *PIS_WINDOW_VISIBLE)(HWND);
typedef BOOL (WINAPI *PGET_WINDOW_RECT)(HWND, LPRECT);
typedef BOOL (WINAPI *PSET_WINDOW_POS)(HWND, HWND, int, int, int, int, UINT);

/* A size message of a console window that is wider than the screen must not give the console a view wider than
 * dwMaximumWindowSize (the window of a new console starts at 120 x 30 columns and the screen may hold less) */
START_TEST(ConsoleViewWithinLargest)
{
    HANDLE hConOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 NULL, OPEN_EXISTING, 0, NULL);
    HWND hWnd = GetConsoleWindow();
    HMODULE hUser = LoadLibraryW(L"user32.dll");
    PIS_WINDOW_VISIBLE pIsWindowVisible = hUser ? (PIS_WINDOW_VISIBLE)GetProcAddress(hUser, "IsWindowVisible") : NULL;
    PGET_WINDOW_RECT pGetWindowRect = hUser ? (PGET_WINDOW_RECT)GetProcAddress(hUser, "GetWindowRect") : NULL;
    PSET_WINDOW_POS pSetWindowPos = hUser ? (PSET_WINDOW_POS)GetProcAddress(hUser, "SetWindowPos") : NULL;
    CONSOLE_SCREEN_BUFFER_INFO csbi, after;
    RECT Original;
    SHORT BeforeWidth;
    int Wide, i;

    if (hConOut == INVALID_HANDLE_VALUE || !hWnd || !pIsWindowVisible || !pGetWindowRect || !pSetWindowPos ||
        !pIsWindowVisible(hWnd))
    {
        skip("no console window\n");
        return;
    }
    ok(GetConsoleScreenBufferInfo(hConOut, &csbi), "GetConsoleScreenBufferInfo failed: %lu\n", GetLastError());
    if (csbi.dwSize.X <= csbi.dwMaximumWindowSize.X)
    {
        skip("the screen buffer is not wider than the largest window\n");
        CloseHandle(hConOut);
        return;
    }

    /* Make the window as wide as the whole buffer, in pixels: the size message asks for more columns than may be shown */
    pGetWindowRect(hWnd, &Original);
    BeforeWidth = csbi.srWindow.Right - csbi.srWindow.Left + 1;
    Wide = (Original.right - Original.left) * csbi.dwSize.X / max(BeforeWidth, 1);
    pSetWindowPos(hWnd, NULL, 0, 0, Wide, Original.bottom - Original.top,
                  TEST_SWP_NOZORDER | TEST_SWP_NOACTIVATE | TEST_SWP_NOMOVE);
    for (i = 0; i < 40; i++)
        Sleep(50);
    ok(GetConsoleScreenBufferInfo(hConOut, &after), "GetConsoleScreenBufferInfo failed: %lu\n", GetLastError());
    ok(after.srWindow.Right - after.srWindow.Left + 1 <= after.dwMaximumWindowSize.X,
       "window width %d after a wider window, the largest is %d\n",
       after.srWindow.Right - after.srWindow.Left + 1, after.dwMaximumWindowSize.X);

    pSetWindowPos(hWnd, NULL, 0, 0, Original.right - Original.left, Original.bottom - Original.top,
                  TEST_SWP_NOZORDER | TEST_SWP_NOACTIVATE | TEST_SWP_NOMOVE);
    CloseHandle(hConOut);
}
