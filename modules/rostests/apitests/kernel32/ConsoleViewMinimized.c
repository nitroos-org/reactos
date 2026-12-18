/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The view of a console is at least one cell and inside the buffer, whatever the size of its window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define TEST_SW_MINIMIZE 6
#define TEST_SW_RESTORE  9
#define TEST_SWP_NOMOVE     0x0002
#define TEST_SWP_NOZORDER   0x0004
#define TEST_SWP_NOACTIVATE 0x0010

typedef BOOL (WINAPI *PIS_WINDOW_VISIBLE)(HWND);
typedef BOOL (WINAPI *PSHOW_WINDOW)(HWND, int);
typedef BOOL (WINAPI *PSET_WINDOW_POS)(HWND, HWND, int, int, int, int, UINT);
typedef BOOL (WINAPI *PGET_WINDOW_RECT)(HWND, LPRECT);
typedef LRESULT (WINAPI *PSEND_MESSAGE)(HWND, UINT, WPARAM, LPARAM);

#define TEST_WM_SIZE            0x0005
#define TEST_SIZE_RESTORED      0
#define TEST_SWP_NOSENDCHANGING 0x0400

static VOID
CheckView(HANDLE hOut, PCSTR What)
{
    CONSOLE_SCREEN_BUFFER_INFO Info;

    ok(GetConsoleScreenBufferInfo(hOut, &Info), "%s: GetConsoleScreenBufferInfo failed: %lu\n", What, GetLastError());
    ok(Info.srWindow.Left >= 0 && Info.srWindow.Top >= 0 &&
       Info.srWindow.Left <= Info.srWindow.Right && Info.srWindow.Top <= Info.srWindow.Bottom &&
       Info.srWindow.Right < Info.dwSize.X && Info.srWindow.Bottom < Info.dwSize.Y,
       "%s: the window (%d,%d)-(%d,%d) is not a cell range inside the buffer %d x %d\n", What,
       Info.srWindow.Left, Info.srWindow.Top, Info.srWindow.Right, Info.srWindow.Bottom, Info.dwSize.X, Info.dwSize.Y);
}

START_TEST(ConsoleViewMinimized)
{
    HANDLE hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, 0, NULL);
    HWND hWnd = GetConsoleWindow();
    HMODULE hUser = LoadLibraryW(L"user32.dll");
    PIS_WINDOW_VISIBLE pIsWindowVisible = hUser ? (PIS_WINDOW_VISIBLE)GetProcAddress(hUser, "IsWindowVisible") : NULL;
    PSHOW_WINDOW pShowWindow = hUser ? (PSHOW_WINDOW)GetProcAddress(hUser, "ShowWindow") : NULL;
    PSET_WINDOW_POS pSetWindowPos = hUser ? (PSET_WINDOW_POS)GetProcAddress(hUser, "SetWindowPos") : NULL;
    PGET_WINDOW_RECT pGetWindowRect = hUser ? (PGET_WINDOW_RECT)GetProcAddress(hUser, "GetWindowRect") : NULL;
    PSEND_MESSAGE pSendMessage = hUser ? (PSEND_MESSAGE)GetProcAddress(hUser, "SendMessageW") : NULL;
    CONSOLE_SCREEN_BUFFER_INFO Info, Saved;
    RECT SavedRect, Rect;
    int i, pass;

    if (hOut == INVALID_HANDLE_VALUE || !hWnd || !pIsWindowVisible || !pShowWindow || !pSetWindowPos ||
        !pGetWindowRect || !pSendMessage || !pIsWindowVisible(hWnd) || !GetConsoleScreenBufferInfo(hOut, &Saved) ||
        !pGetWindowRect(hWnd, &SavedRect))
    {
        skip("no console window\n");
        return;
    }
    CheckView(hOut, "before");

    /* Minimized: this does not reach the size handling of the console window, the view stays as it was */
    pShowWindow(hWnd, TEST_SW_MINIMIZE);
    for (i = 0; i < 10; i++)
        Sleep(50);
    CheckView(hOut, "minimized");

    pShowWindow(hWnd, TEST_SW_RESTORE);
    for (i = 0; i < 10; i++)
        Sleep(50);
    CheckView(hOut, "restored");

    /* A size message that reports a client area without a character cell, sent by a program */
    pSendMessage(hWnd, TEST_WM_SIZE, TEST_SIZE_RESTORED, 0);
    for (i = 0; i < 10; i++)
        Sleep(50);
    CheckView(hOut, "WM_SIZE with a client area of 0 x 0");

    /* A window size set without the size checks (the window is not held to its minimum size) */
    pSetWindowPos(hWnd, NULL, 0, 0, 1, 1,
                  TEST_SWP_NOZORDER | TEST_SWP_NOACTIVATE | TEST_SWP_NOMOVE | TEST_SWP_NOSENDCHANGING);
    for (i = 0; i < 10; i++)
        Sleep(50);
    CheckView(hOut, "window of 1 x 1 pixel set without size checks");

    /*
     * A window made as small as it can be (the minimum window size of the console holds it at a few cells; Windows 10 22H2
     * measured (W4-15) a window of one pixel with a view whose right is below its left; our minimum window size makes
     * the shape different and it is not matched on purpose)
     */
    pSetWindowPos(hWnd, NULL, 0, 0, 1, 1, TEST_SWP_NOZORDER | TEST_SWP_NOACTIVATE | TEST_SWP_NOMOVE);
    for (i = 0; i < 10; i++)
        Sleep(50);
    CheckView(hOut, "window of 1 x 1 pixel");

    /*
     * Leave the console as it was: the narrow window narrowed the buffer. A window that is narrower than the buffer has
     * a horizontal scroll bar, so the window is set again once the buffer is back
     */
    pShowWindow(hWnd, TEST_SW_RESTORE);
    for (pass = 0; pass < 2; pass++)
    {
        pSetWindowPos(hWnd, NULL, SavedRect.left, SavedRect.top, SavedRect.right - SavedRect.left,
                      SavedRect.bottom - SavedRect.top, TEST_SWP_NOZORDER | TEST_SWP_NOACTIVATE);
        for (i = 0; i < 10; i++)
            Sleep(50);
        ok(SetConsoleScreenBufferSize(hOut, Saved.dwSize), "SetConsoleScreenBufferSize failed: %lu\n", GetLastError());
        for (i = 0; i < 10; i++)
            Sleep(50);
    }
    ok(GetConsoleScreenBufferInfo(hOut, &Info), "GetConsoleScreenBufferInfo failed: %lu\n", GetLastError());
    ok(Info.dwSize.X == Saved.dwSize.X && Info.dwSize.Y == Saved.dwSize.Y, "the buffer is %d x %d, was %d x %d\n",
       Info.dwSize.X, Info.dwSize.Y, Saved.dwSize.X, Saved.dwSize.Y);
    ZeroMemory(&Rect, sizeof(Rect));
    ok(pGetWindowRect(hWnd, &Rect), "GetWindowRect failed: %lu\n", GetLastError());
    ok(Rect.left == SavedRect.left && Rect.top == SavedRect.top &&
       Rect.right == SavedRect.right && Rect.bottom == SavedRect.bottom,
       "the window is (%ld,%ld)-(%ld,%ld), was (%ld,%ld)-(%ld,%ld)\n", Rect.left, Rect.top, Rect.right, Rect.bottom,
       SavedRect.left, SavedRect.top, SavedRect.right, SavedRect.bottom);
    CheckView(hOut, "restored at the end");
    CloseHandle(hOut);
}
