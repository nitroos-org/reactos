/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that the screen buffer width follows the console window when it gets wider
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values were measured on Windows 10 22H2 (build 19045), 1280x800 screen, default console:
 * when the window gets wider the screen buffer width follows it, and the program is told with ONE
 * WINDOW_BUFFER_SIZE_EVENT that carries the new size (maximise: 90x9001 -> 157x9001). A change of the
 * window height alone changes neither the buffer nor sends an event. When the window gets narrower
 * Windows re-wraps the text to the narrower buffer; the rows here accept a buffer that stays as wide
 * as it was (the rule until the text is re-wrapped), but never a buffer narrower than the window.
 *
 * The window is resized with SetWindowPos, which is what dragging an edge does. The test runs in a
 * console window of its own, a child process: it reports in a file and its exit code is the number
 * of failed checks.
 */

#include "precomp.h"

#include <stdarg.h>
#include <stdio.h>
#include <winuser.h>

static HANDLE hIn, hOut;
static HWND hWnd;
static FILE *Report;
static int Failures;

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

#define WIDTH(r)  ((r).Right - (r).Left + 1)
#define HEIGHT(r) ((r).Bottom - (r).Top + 1)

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

#define LINE_LENGTH 70

static VOID WriteLine(VOID)
{
    WCHAR Line[LINE_LENGTH];
    COORD Origin = {0, 0};
    DWORD Written;
    int i;

    for (i = 0; i < LINE_LENGTH; i++)
        Line[i] = (WCHAR)(L'A' + i % 26);
    WriteConsoleOutputCharacterW(hOut, Line, LINE_LENGTH, Origin, &Written);
}

static VOID CheckLine(const char *What)
{
    WCHAR Line[LINE_LENGTH];
    COORD Origin = {0, 0};
    DWORD Read = 0;
    int i, Wrong = 0;

    if (!ReadConsoleOutputCharacterW(hOut, Line, LINE_LENGTH, Origin, &Read) || Read != LINE_LENGTH)
    {
        Fail("%s: the first row cannot be read (%lu)", What, Read);
        return;
    }
    for (i = 0; i < LINE_LENGTH; i++)
        if (Line[i] != (WCHAR)(L'A' + i % 26)) Wrong++;
    CHECK(Wrong == 0, "%s: %d of the %d characters of the first row changed", What, Wrong, LINE_LENGTH);
}

static VOID Info(CONSOLE_SCREEN_BUFFER_INFO *Csbi)
{
    ZeroMemory(Csbi, sizeof(*Csbi));
    GetConsoleScreenBufferInfo(hOut, Csbi);
}

/* The window is never wider than the buffer; the last event, when there was one, carries the buffer size */
static VOID CheckEvent(const char *What, const CONSOLE_SCREEN_BUFFER_INFO *Now, int Resize, COORD Last)
{
    CHECK(WIDTH(Now->srWindow) <= Now->dwSize.X, "%s: the window is %d columns wide, the buffer %d", What, WIDTH(Now->srWindow), Now->dwSize.X);
    if (Resize > 0)
        CHECK(Last.X == Now->dwSize.X && Last.Y == Now->dwSize.Y, "%s: the event says %dx%d, the buffer is %dx%d",
              What, Last.X, Last.Y, Now->dwSize.X, Now->dwSize.Y);
}

static DWORD ChildMain(PCWSTR ReportFile)
{
    CHAR Narrow[MAX_PATH];
    DWORD Mode;
    CONSOLE_SCREEN_BUFFER_INFO Before, Now;
    RECT Rect, Work;
    int Resize, Screen, Grow;
    COORD Last;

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
    Collect(500, &Resize, &Last);

    /*
     * Start from a console of 80 columns (the window and the buffer), so that there is room to the
     * right of the window on a small screen, and from the left edge of the screen.
     */
    Info(&Before);
    {
        SMALL_RECT View;
        COORD Size;

        View.Left = View.Top = 0;
        View.Right = 79;
        View.Bottom = (SHORT)(HEIGHT(Before.srWindow) - 1);
        SetConsoleWindowInfo(hOut, TRUE, &View);
        Size.X = 80;
        Size.Y = Before.dwSize.Y;
        SetConsoleScreenBufferSize(hOut, Size);
    }
    SetWindowPos(hWnd, NULL, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    Collect(800, &Resize, &Last);
    WriteLine();

    /* A wider window: the buffer follows, one event, the text and the height stay */
    Info(&Before);
    GetWindowRect(hWnd, &Rect);
    Screen = GetSystemMetrics(SM_CXSCREEN);
    Grow = min(240, Screen - (Rect.right - Rect.left));
    if (Grow < 64)
    {
        fprintf(Report, "SKIP the screen has no room to widen the console window\n");
        SetConsoleMode(hIn, Mode);
        fclose(Report);
        return 0;
    }
    Collect(200, &Resize, &Last);
    SetWindowPos(hWnd, NULL, 0, 0, Rect.right - Rect.left + Grow, Rect.bottom - Rect.top, SWP_NOMOVE | SWP_NOZORDER);
    Collect(1500, &Resize, &Last);
    Info(&Now);
    CHECK(WIDTH(Now.srWindow) > WIDTH(Before.srWindow), "wider: the window is %d columns, was %d", WIDTH(Now.srWindow), WIDTH(Before.srWindow));
    CHECK(Now.dwSize.X == WIDTH(Now.srWindow), "wider: the buffer is %d columns wide, the window %d", Now.dwSize.X, WIDTH(Now.srWindow));
    CHECK(Now.dwSize.Y == Before.dwSize.Y, "wider: the buffer has %d rows, had %d", Now.dwSize.Y, Before.dwSize.Y);
    CHECK(Resize == 1, "wider: %d WINDOW_BUFFER_SIZE_EVENT records, expected 1", Resize);
    CheckEvent("wider", &Now, Resize, Last);
    CheckLine("wider");

    /* A lower window: no event, the buffer stays */
    Before = Now;
    GetWindowRect(hWnd, &Rect);
    SetWindowPos(hWnd, NULL, 0, 0, Rect.right - Rect.left, Rect.bottom - Rect.top - 96, SWP_NOMOVE | SWP_NOZORDER);
    Collect(1500, &Resize, &Last);
    Info(&Now);
    CHECK(HEIGHT(Now.srWindow) < HEIGHT(Before.srWindow), "lower: the window has %d rows, had %d", HEIGHT(Now.srWindow), HEIGHT(Before.srWindow));
    CHECK(Now.dwSize.X == Before.dwSize.X && Now.dwSize.Y == Before.dwSize.Y, "lower: the buffer is %dx%d, was %dx%d",
          Now.dwSize.X, Now.dwSize.Y, Before.dwSize.X, Before.dwSize.Y);
    CHECK(Resize == 0, "lower: %d WINDOW_BUFFER_SIZE_EVENT records, expected 0", Resize);

    /* Maximised: the buffer is as wide as the window, one event when the width changed */
    Before = Now;
    ShowWindow(hWnd, SW_MAXIMIZE);
    Collect(2000, &Resize, &Last);
    Info(&Now);
    GetWindowRect(hWnd, &Rect);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    CHECK(Now.dwSize.X == WIDTH(Now.srWindow), "maximised: the buffer is %d columns wide, the window %d", Now.dwSize.X, WIDTH(Now.srWindow));
    CHECK(Now.dwSize.Y == Before.dwSize.Y, "maximised: the buffer has %d rows, had %d", Now.dwSize.Y, Before.dwSize.Y);
    CHECK(Resize == (Now.dwSize.X != Before.dwSize.X ? 1 : 0), "maximised: %d WINDOW_BUFFER_SIZE_EVENT records, the width went %d -> %d",
          Resize, Before.dwSize.X, Now.dwSize.X);
    CheckEvent("maximised", &Now, Resize, Last);
    CheckLine("maximised");

    /* Restored: never a buffer narrower than the window (Windows re-wraps to the window width, here the buffer is kept) */
    Before = Now;
    ShowWindow(hWnd, SW_RESTORE);
    Collect(2000, &Resize, &Last);
    Info(&Now);
    CHECK(Now.dwSize.X >= WIDTH(Now.srWindow), "restored: the buffer is %d columns wide, the window %d", Now.dwSize.X, WIDTH(Now.srWindow));
    CheckEvent("restored", &Now, Resize, Last);

    /* Wider again after the restore: the buffer is at least as wide as the window; it grew with one event, or is wide enough */
    Before = Now;
    GetWindowRect(hWnd, &Rect);
    Grow = min(160, Screen - (Rect.right - Rect.left));
    if (Grow >= 32)
    {
        SetWindowPos(hWnd, NULL, 0, 0, Rect.right - Rect.left + Grow, Rect.bottom - Rect.top, SWP_NOMOVE | SWP_NOZORDER);
        Collect(1500, &Resize, &Last);
        Info(&Now);
        CHECK(Now.dwSize.X >= WIDTH(Now.srWindow), "wider after restore: the buffer is %d columns wide, the window %d", Now.dwSize.X, WIDTH(Now.srWindow));
        CHECK(Resize <= 1, "wider after restore: %d WINDOW_BUFFER_SIZE_EVENT records", Resize);
        if (Now.dwSize.X > Before.dwSize.X)
            CHECK(Resize == 1, "wider after restore: the buffer grew %d -> %d without an event", Before.dwSize.X, Now.dwSize.X);
        CheckEvent("wider after restore", &Now, Resize, Last);
    }

    ShowWindow(hWnd, SW_RESTORE);
    SetConsoleMode(hIn, Mode);
    fclose(Report);
    return Failures;
}

START_TEST(ConsoleResize)
{
    int argc;
    char **argv;
    WCHAR FileName[MAX_PATH], TempPath[MAX_PATH], ReportFile[MAX_PATH], CommandLine[3 * MAX_PATH];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    DWORD ExitCode = 0, Wait;
    FILE *File;
    char Line[512];

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        WCHAR Wide[MAX_PATH];

        MultiByteToWideChar(CP_ACP, 0, argv[3], -1, Wide, _countof(Wide));
        ExitProcess(ChildMain(Wide));
    }

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    GetTempPathW(_countof(TempPath), TempPath);
    StringCbPrintfW(ReportFile, sizeof(ReportFile), L"%lsconresize-%lu.txt", TempPath, GetCurrentProcessId());
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleResize child \"%ls\"", FileName, ReportFile);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, CREATE_NEW_CONSOLE,
                        NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        skip("CreateProcessW failed with %lu\n", GetLastError());
        return;
    }
    CloseHandle(ProcessInfo.hThread);
    Wait = WaitForSingleObject(ProcessInfo.hProcess, 120000);
    ok(Wait == WAIT_OBJECT_0, "the child did not end\n");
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
                skip("%s", Line + 5);
                ExitCode = 0;
            }
            else
            {
                ok(0, "%s", Line);
            }
        }
        fclose(File);
    }
    DeleteFileW(ReportFile);
    ok(ExitCode == 0, "%lu checks failed\n", ExitCode);
}
