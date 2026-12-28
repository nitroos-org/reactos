/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that repainting a part of a graphics screen buffer shows that part of its bitmap
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <wingdi.h>
#include <winuser.h>
#include <wincon_undoc.h>

#ifndef CONSOLE_GRAPHICS_BUFFER
#define CONSOLE_GRAPHICS_BUFFER 2
#endif

#define BUF_W 320
#define BUF_H 200
#define CHILD_TIMEOUT_MS 60000

/* The pixel of column X, row Y (from the top) of picture N */
#define PIXEL(n, x, y) (((DWORD)(0x40 + (n) * 0x80) << 16) | ((DWORD)(y) << 8) | ((x) & 0xFF))

static
VOID
Draw(PDWORD Bits, HANDLE Mutex, ULONG Picture)
{
    ULONG x, y;

    WaitForSingleObject(Mutex, INFINITE);
    for (y = 0; y < BUF_H; y++)
        for (x = 0; x < BUF_W; x++)
            Bits[y * BUF_W + x] = PIXEL(Picture, x, y);
    ReleaseMutex(Mutex);
}

/* The number of pixels of the rectangle that the window does not show as picture N */
static
LONG
CountWrong(HWND hWnd, const SMALL_RECT *Rect, ULONG Picture)
{
    HDC hdc = GetDC(hWnd);
    LONG x, y, Wrong = 0;

    for (y = Rect->Top; y <= Rect->Bottom; y++)
    {
        for (x = Rect->Left; x <= Rect->Right; x++)
        {
            DWORD Want = PIXEL(Picture, x, y);
            if (GetPixel(hdc, x, y) != RGB(Want >> 16, (Want >> 8) & 0xFF, Want & 0xFF))
                Wrong++;
        }
    }
    ReleaseDC(hWnd, hdc);
    return Wrong;
}

static
VOID
RunChild(VOID)
{
    static const SMALL_RECT Parts[] =
    {
        { 0, 0, 99, 29 },      /* at the top */
        { 20, 40, 119, 69 },   /* in the middle */
        { 0, 110, 199, 139 },
    };
    char InfoBuffer[sizeof(BITMAPINFOHEADER)] = { 0 };
    PBITMAPINFO Bmi = (PBITMAPINFO)InfoBuffer;
    CONSOLE_GRAPHICS_BUFFER_INFO Graphics = { 0 };
    SMALL_RECT All = { 0, 0, BUF_W - 1, BUF_H - 1 };
    HANDLE Pipe = GetStdHandle(STD_OUTPUT_HANDLE), Screen;
    HWND hWnd = GetConsoleWindow();
    LONG Wrong[_countof(Parts)] = { -1, -1, -1 }, Full = -1;
    CHAR Line[128];
    DWORD Written, Error = 0, Mode = 0;
    ULONG i;
    HDC hdc;
    INT Depth;

    Bmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    Bmi->bmiHeader.biWidth = BUF_W;
    Bmi->bmiHeader.biHeight = -BUF_H;
    Bmi->bmiHeader.biPlanes = 1;
    Bmi->bmiHeader.biBitCount = 32;
    Bmi->bmiHeader.biCompression = BI_RGB;
    Bmi->bmiHeader.biSizeImage = BUF_W * BUF_H * 4;
    Graphics.dwBitMapInfoLength = sizeof(InfoBuffer);
    Graphics.lpBitMapInfo = Bmi;
    Graphics.dwUsage = DIB_RGB_COLORS;

    hdc = GetDC(NULL);
    Depth = GetDeviceCaps(hdc, BITSPIXEL);
    ReleaseDC(NULL, hdc);
    if (!GetConsoleDisplayMode(&Mode))
        Mode = 0;

    Screen = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                       CONSOLE_GRAPHICS_BUFFER, &Graphics);
    if (Screen == INVALID_HANDLE_VALUE || !hWnd || !SetConsoleActiveScreenBuffer(Screen))
    {
        Error = GetLastError() ? GetLastError() : 1;
    }
    else
    {
        Draw(Graphics.lpBitMap, Graphics.hMutex, 0);
        InvalidateConsoleDIBits(Screen, &All);
        Sleep(1500);
        Full = CountWrong(hWnd, &All, 0);
        for (i = 0; i < _countof(Parts); i++)
        {
            SMALL_RECT Part = Parts[i];

            Draw(Graphics.lpBitMap, Graphics.hMutex, (i + 1) & 1);
            InvalidateConsoleDIBits(Screen, &Part);
            Sleep(700);
            Wrong[i] = CountWrong(hWnd, &Parts[i], (i + 1) & 1);
        }
    }

    StringCbPrintfA(Line, sizeof(Line), "error=%lu full=%ld part=%ld,%ld,%ld bpp=%d mode=%lu\n",
                    Error, Full, Wrong[0], Wrong[1], Wrong[2], Depth, Mode);
    WriteFile(Pipe, Line, (DWORD)strlen(Line), &Written, NULL);
}

START_TEST(ConsoleGraphicsRepaint)
{
    char **argv;
    WCHAR FileName[MAX_PATH], CommandLine[MAX_PATH + 60];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    HANDLE Read, Write;
    CHAR Output[128] = { 0 };
    DWORD Count, Used = 0;
    ULONG Error = 0, Mode = 0;
    BOOL Wow64 = FALSE;
    INT Depth = 0;
    LONG Full = -1, Part[3] = { -1, -1, -1 };

    if (winetest_get_mainargs(&argv) >= 3 && !strcmp(argv[2], "child"))
    {
        RunChild();
        return;
    }

    if (!CreatePipe(&Read, &Write, &Sa, 0))
    {
        skip("CreatePipe failed with %lu\n", GetLastError());
        return;
    }
    SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0);
    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleGraphicsRepaint child", FileName);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdOutput = Write;
    Startup.hStdError = Write;
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, TRUE, CREATE_NEW_CONSOLE, NULL, NULL,
                        &Startup, &Process))
    {
        ok(0, "CreateProcessW failed with %lu\n", GetLastError());
        CloseHandle(Read);
        CloseHandle(Write);
        return;
    }
    CloseHandle(Write);
    if (WaitForSingleObject(Process.hProcess, CHILD_TIMEOUT_MS) != WAIT_OBJECT_0)
        TerminateProcess(Process.hProcess, 1);
    while (Used < sizeof(Output) - 1 &&
           ReadFile(Read, Output + Used, sizeof(Output) - 1 - Used, &Count, NULL) && Count)
    {
        Used += Count;
    }
    CloseHandle(Read);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);

    if (sscanf(Output, "error=%lu full=%ld part=%ld,%ld,%ld bpp=%d mode=%lu",
               &Error, &Full, &Part[0], &Part[1], &Part[2], &Depth, &Mode) != 7)
    {
        ok(0, "No result from the child: %s\n", Output);
        return;
    }

    /* The cases in which the window cannot be compared pixel by pixel. A 32 bit process on a 64 bit system gets no
       graphics screen buffer */
    if (Mode & (CONSOLE_FULLSCREEN | CONSOLE_FULLSCREEN_HARDWARE))
    {
        skip("The console is full screen\n");
        return;
    }
    if (Depth < 24)
    {
        skip("The display has %d bits per pixel\n", Depth);
        return;
    }
    IsWow64Process(GetCurrentProcess(), &Wow64);
    if (Wow64 && Error == ERROR_NOT_SUPPORTED)
    {
        skip("No graphics screen buffer under WOW64\n");
        return;
    }

    ok(Error == 0, "No graphics screen buffer in a window: error %lu\n", Error);
    if (Error)
        return;
    trace("error=%lu full=%ld bpp=%d\n", Error, Full, Depth);
    ok(Full == 0, "The whole picture: %ld pixels wrong\n", Full);
    ok(Part[0] == 0, "Top part: %ld pixels wrong\n", Part[0]);
    ok(Part[1] == 0, "Middle part: %ld pixels wrong\n", Part[1]);
    ok(Part[2] == 0, "Lower part: %ld pixels wrong\n", Part[2]);
}
