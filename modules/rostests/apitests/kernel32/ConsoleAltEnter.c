/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that the screen buffer and the window follow the switch to full screen (Alt+Enter)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values were measured on Windows 10 22H2 (build 19045), 1280x800 screen, console 120x30:
 * Alt+Enter switches the console to full screen without changing the display mode. The program is told
 * with ONE WINDOW_BUFFER_SIZE_EVENT, which carries the new buffer size (157x9001): the screen buffer
 * width follows the window (157 columns, 50 rows; the maximum window size is 157x50), the console window
 * covers the screen, and GetConsoleDisplayMode reports full screen. The program reads the Alt key but
 * not the Enter key. The second Alt+Enter brings back the buffer (120x9001), the window size (120x30)
 * and the window position, with one event again.
 *
 * The key is sent with SendInput to a console window of its own, which the test starts as a child
 * process: it reports in a file and its exit code is the number of failed checks.
 *
 * The display mode and the event come first, the window follows (it is minimized and then shown at its new size). On a
 * busy computer that takes several seconds: the test waits for the window, and checks what it is then.
 */

#include "precomp.h"

#include <stdarg.h>
#include <stdio.h>
#include <winuser.h>

#ifndef CONSOLE_FULLSCREEN_MODE
#define CONSOLE_FULLSCREEN_MODE 1
#endif
#ifndef CONSOLE_WINDOWED_MODE
#define CONSOLE_WINDOWED_MODE   2
#endif

#define SWITCH_TIMEOUT  30000   /* the longest wait for the window to follow a switch */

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

static VOID SendKey(WORD Vk, BOOL Up)
{
    INPUT Input;

    ZeroMemory(&Input, sizeof(Input));
    Input.type = INPUT_KEYBOARD;
    Input.ki.wVk = Vk;
    Input.ki.wScan = (WORD)MapVirtualKeyW(Vk, MAPVK_VK_TO_VSC);
    Input.ki.dwFlags = Up ? KEYEVENTF_KEYUP : 0;
    SendInput(1, &Input, sizeof(Input));
    Sleep(30);
}

typedef struct _STATE
{
    CONSOLE_SCREEN_BUFFER_INFO Info;
    RECT Rect;
    DWORD Mode;
    BOOL ModeOk;
} STATE;

static VOID GetState(STATE *State)
{
    ZeroMemory(State, sizeof(*State));
    GetConsoleScreenBufferInfo(hOut, &State->Info);
    GetWindowRect(hWnd, &State->Rect);
    State->ModeOk = GetConsoleDisplayMode(&State->Mode);
}

/* Reads what is in the input queue for up to Ms; the last WINDOW_BUFFER_SIZE_EVENT size is kept */
static VOID Collect(DWORD Ms, int *AltDown, int *EnterAlt, int *Resize, COORD *LastSize)
{
    DWORD End = GetTickCount() + Ms;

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
            else if (Records[i].EventType == KEY_EVENT && Records[i].Event.KeyEvent.bKeyDown)
            {
                if (Records[i].Event.KeyEvent.wVirtualKeyCode == VK_MENU)
                    (*AltDown)++;
                if (Records[i].Event.KeyEvent.wVirtualKeyCode == VK_RETURN)
                    (*EnterAlt)++;
            }
        }
    }
}

/* The window covers the screen, up to the part of a character cell that is left (and a scroll bar) */
static BOOL CoversScreen(const RECT *Rect)
{
    return Rect->right - Rect->left >= GetSystemMetrics(SM_CXSCREEN) - 2 * 17 &&
           Rect->bottom - Rect->top >= GetSystemMetrics(SM_CYSCREEN) - 2 * 17;
}

/*
 * Reads the input queue until the switch is complete: the program was told, the display mode is the new one and the
 * window is where it belongs (at Rect; without one, over the screen or not). Then it reads on for a moment, for an
 * event too many.
 */
static VOID CollectSwitch(BOOL FullScreen, const RECT *Rect, int *AltDown, int *EnterAlt, int *Resize, COORD *LastSize)
{
    DWORD Start = GetTickCount();
    STATE Now;

    do
    {
        Collect(100, AltDown, EnterAlt, Resize, LastSize);
        GetState(&Now);
        if (*Resize != 0 && Now.ModeOk && (Now.Mode != 0) == FullScreen && !IsIconic(hWnd) &&
            (Rect ? EqualRect(&Now.Rect, Rect) : CoversScreen(&Now.Rect) == FullScreen))
            break;
    } while (GetTickCount() - Start < SWITCH_TIMEOUT);
    Collect(1000, AltDown, EnterAlt, Resize, LastSize);
}

/* Waits until the window is not minimized and stays where it is for half a second */
static VOID WaitForWindow(VOID)
{
    DWORD Start = GetTickCount(), Since = Start;
    RECT Last, Now;

    GetWindowRect(hWnd, &Last);
    while (GetTickCount() - Start < SWITCH_TIMEOUT && GetTickCount() - Since < 500)
    {
        Sleep(50);
        GetWindowRect(hWnd, &Now);
        if (IsIconic(hWnd) || !EqualRect(&Now, &Last))
            Since = GetTickCount();
        Last = Now;
    }
}

static BOOL LostFocus;

/* TRUE when the keys were sent; a console window that lost the focus is not a failure of the console */
static BOOL SendAltEnter(VOID)
{
    int i;

    for (i = 0; i < 5 && GetForegroundWindow() != hWnd; i++)
    {
        keybd_event(VK_MENU, 0, 0, 0);
        keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
        ShowWindow(hWnd, SW_RESTORE);
        SetForegroundWindow(hWnd);
        Sleep(150);
    }
    if (GetForegroundWindow() != hWnd)
    {
        if (!LostFocus)
            fprintf(Report, "SKIP the console window lost the keyboard focus\n");
        LostFocus = TRUE;
        return FALSE;
    }
    SendKey(VK_MENU, FALSE);
    SendKey(VK_RETURN, FALSE);
    SendKey(VK_RETURN, TRUE);
    SendKey(VK_MENU, TRUE);
    return TRUE;
}

#define WIDTH(r)  ((r).Right - (r).Left + 1)
#define HEIGHT(r) ((r).Bottom - (r).Top + 1)

#define LINE_LENGTH 120

static VOID WriteLine(HANDLE hBuf)
{
    WCHAR Line[LINE_LENGTH];
    COORD Origin = {0, 0};
    DWORD Written;
    int i;

    for (i = 0; i < LINE_LENGTH; i++)
        Line[i] = (WCHAR)(L'A' + i % 26);
    WriteConsoleOutputCharacterW(hBuf, Line, LINE_LENGTH, Origin, &Written);
}

/* The first row of the buffer, 120 characters, as WriteLine wrote it */
static VOID CheckLine(const char *What, HANDLE hBuf)
{
    WCHAR Line[LINE_LENGTH];
    COORD Origin = {0, 0};
    DWORD Read = 0;
    int i, Wrong = 0;

    if (!ReadConsoleOutputCharacterW(hBuf, Line, LINE_LENGTH, Origin, &Read) || Read != LINE_LENGTH)
    {
        Fail("%s: the first row cannot be read (%lu)", What, Read);
        return;
    }
    for (i = 0; i < LINE_LENGTH; i++)
        if (Line[i] != (WCHAR)(L'A' + i % 26)) Wrong++;
    CHECK(Wrong == 0, "%s: %d of the %d characters of the first row changed (the first one at %d)", What, Wrong, LINE_LENGTH,
          Line[LINE_LENGTH - 1] != (WCHAR)(L'A' + (LINE_LENGTH - 1) % 26) ? LINE_LENGTH - 1 : 0);
}

/* The buffer is as wide as the window when the window is wider than the buffer was, and never narrower than the window */
static VOID CheckFitted(const char *What, HANDLE hBuf, const CONSOLE_SCREEN_BUFFER_INFO *Was, const CONSOLE_SCREEN_BUFFER_INFO *Win)
{
    CONSOLE_SCREEN_BUFFER_INFO Now;
    int W = WIDTH(Win->srWindow);

    GetConsoleScreenBufferInfo(hBuf, &Now);
    if (W >= Was->dwSize.X)
        CHECK(Now.dwSize.X == W, "%s: the screen buffer is %d columns wide, the window %d", What, Now.dwSize.X, W);
    else
        CHECK(Now.dwSize.X >= W, "%s: the screen buffer is %d columns wide, the window %d", What, Now.dwSize.X, W);
}

static VOID CheckRestored(const char *What, HANDLE hBuf, const CONSOLE_SCREEN_BUFFER_INFO *Was)
{
    CONSOLE_SCREEN_BUFFER_INFO Now;

    GetConsoleScreenBufferInfo(hBuf, &Now);
    CHECK(Now.dwSize.X == Was->dwSize.X && Now.dwSize.Y == Was->dwSize.Y,
          "%s: the screen buffer is %dx%d, was %dx%d", What, Now.dwSize.X, Now.dwSize.Y, Was->dwSize.X, Was->dwSize.Y);
}

static BOOL TestFullScreen(const STATE *Windowed)
{
    STATE Full;
    int AltDown = 0, Enter = 0, Resize = 0;
    COORD Size = {0, 0};
    int CX = GetSystemMetrics(SM_CXSCREEN), CY = GetSystemMetrics(SM_CYSCREEN);

    FlushConsoleInputBuffer(hIn);
    if (!SendAltEnter())
        return FALSE;
    CollectSwitch(TRUE, NULL, &AltDown, &Enter, &Resize, &Size);
    GetState(&Full);

    CHECK(AltDown >= 1, "full screen: the program read no Alt key press");
    CHECK(Enter == 0, "full screen: the program read %d Enter key presses (expected 0)", Enter);
    CHECK(Full.ModeOk && Full.Mode != 0, "full screen: GetConsoleDisplayMode gives %d, mode %lu (expected full screen)",
          Full.ModeOk, Full.Mode);
    CHECK(Resize == 1, "full screen: the program read %d WINDOW_BUFFER_SIZE_EVENT records (expected 1)", Resize);
    CHECK(Size.X == Full.Info.dwSize.X && Size.Y == Full.Info.dwSize.Y,
          "full screen: the event says %dx%d, the screen buffer is %dx%d", Size.X, Size.Y,
          Full.Info.dwSize.X, Full.Info.dwSize.Y);
    CheckFitted("full screen", hOut, &Windowed->Info, &Full.Info);
    CHECK(Full.Info.dwSize.X != Windowed->Info.dwSize.X || Full.Info.srWindow.Right != Windowed->Info.srWindow.Right ||
          Full.Info.srWindow.Bottom != Windowed->Info.srWindow.Bottom,
          "full screen: the window is still %dx%d", WIDTH(Full.Info.srWindow), HEIGHT(Full.Info.srWindow));
    /* The window may be as large as the screen allows, and no larger than the buffer; it is the screen when the buffer is as wide */
    CHECK(Full.Info.dwMaximumWindowSize.X >= WIDTH(Full.Info.srWindow) &&
          Full.Info.dwMaximumWindowSize.Y >= HEIGHT(Full.Info.srWindow) &&
          (Full.Info.dwSize.X != WIDTH(Full.Info.srWindow) ||
           (Full.Info.dwMaximumWindowSize.X == WIDTH(Full.Info.srWindow) &&
            Full.Info.dwMaximumWindowSize.Y == HEIGHT(Full.Info.srWindow))),
          "full screen: the maximum window size is %dx%d, the window %dx%d",
          Full.Info.dwMaximumWindowSize.X, Full.Info.dwMaximumWindowSize.Y,
          WIDTH(Full.Info.srWindow), HEIGHT(Full.Info.srWindow));
    CHECK(Full.Rect.left >= 0 && Full.Rect.top >= 0 && Full.Rect.right <= CX && Full.Rect.bottom <= CY,
          "full screen: the console window (%ld,%ld)-(%ld,%ld) is not within the %dx%d screen",
          Full.Rect.left, Full.Rect.top, Full.Rect.right, Full.Rect.bottom, CX, CY);
    CHECK(CoversScreen(&Full.Rect),
          "full screen: the console window is %ldx%ld on a %dx%d screen",
          Full.Rect.right - Full.Rect.left, Full.Rect.bottom - Full.Rect.top, CX, CY);
    return TRUE;
}

/*
 * A program may set the buffer size in full screen: accepted, with one WINDOW_BUFFER_SIZE_EVENT (measured on
 * Windows 10: 120x9001 fitted to 157, asked for 167x9001: accepted). It is dropped when the console leaves
 * full screen: the size the buffer had before comes back (checked by TestBackToWindow).
 */
static VOID TestSetSizeInFullScreen(VOID)
{
    CONSOLE_SCREEN_BUFFER_INFO Info, After;
    COORD Wanted;
    int AltDown = 0, Enter = 0, Resize = 0;
    COORD Size = {0, 0};
    BOOL Ret;
    DWORD Error;
    int i;

    GetConsoleScreenBufferInfo(hOut, &Info);
    Wanted.X = Info.dwSize.X + 10;
    Wanted.Y = Info.dwSize.Y;
    FlushConsoleInputBuffer(hIn);
    SetLastError(0xdeadbeef);
    Ret = SetConsoleScreenBufferSize(hOut, Wanted);
    Error = GetLastError();
    for (i = 0; i < 100 && Resize == 0; i++)
        Collect(100, &AltDown, &Enter, &Resize, &Size);
    Collect(500, &AltDown, &Enter, &Resize, &Size);
    GetConsoleScreenBufferInfo(hOut, &After);
    CHECK(Ret, "full screen: SetConsoleScreenBufferSize(%dx%d) failed with %lu", Wanted.X, Wanted.Y, Error);
    CHECK(After.dwSize.X == Wanted.X && After.dwSize.Y == Wanted.Y,
          "full screen: the screen buffer is %dx%d after the request for %dx%d", After.dwSize.X, After.dwSize.Y, Wanted.X, Wanted.Y);
    CHECK(Resize == 1 && Size.X == Wanted.X && Size.Y == Wanted.Y,
          "full screen: the program read %d WINDOW_BUFFER_SIZE_EVENT records, the last of %dx%d (expected 1 of %dx%d)",
          Resize, Size.X, Size.Y, Wanted.X, Wanted.Y);
}

static BOOL TestBackToWindow(const STATE *Windowed)
{
    STATE After;
    int AltDown = 0, Enter = 0, Resize = 0;
    COORD Size = {0, 0};

    FlushConsoleInputBuffer(hIn);
    if (!SendAltEnter())
        return FALSE;
    CollectSwitch(FALSE, &Windowed->Rect, &AltDown, &Enter, &Resize, &Size);
    GetState(&After);

    CHECK(Resize == 1, "windowed again: the program read %d WINDOW_BUFFER_SIZE_EVENT records (expected 1)", Resize);
    CHECK(Size.X == After.Info.dwSize.X && Size.Y == After.Info.dwSize.Y,
          "windowed again: the event says %dx%d, the screen buffer is %dx%d", Size.X, Size.Y,
          After.Info.dwSize.X, After.Info.dwSize.Y);
    CheckRestored("windowed again", hOut, &Windowed->Info);
    CHECK(WIDTH(After.Info.srWindow) == WIDTH(Windowed->Info.srWindow) &&
          HEIGHT(After.Info.srWindow) == HEIGHT(Windowed->Info.srWindow),
          "windowed again: the window is %dx%d, was %dx%d", WIDTH(After.Info.srWindow), HEIGHT(After.Info.srWindow),
          WIDTH(Windowed->Info.srWindow), HEIGHT(Windowed->Info.srWindow));
    CHECK(After.Rect.left == Windowed->Rect.left && After.Rect.top == Windowed->Rect.top &&
          After.Rect.right == Windowed->Rect.right && After.Rect.bottom == Windowed->Rect.bottom,
          "windowed again: the console window is (%ld,%ld)-(%ld,%ld), was (%ld,%ld)-(%ld,%ld)",
          After.Rect.left, After.Rect.top, After.Rect.right, After.Rect.bottom,
          Windowed->Rect.left, Windowed->Rect.top, Windowed->Rect.right, Windowed->Rect.bottom);
    CHECK(After.ModeOk && After.Mode == 0, "windowed again: GetConsoleDisplayMode gives %d, mode %lu (expected 0)",
          After.ModeOk, After.Mode);
    return TRUE;
}

/*
 * A program that switches screen buffers while the console is full screen (an editor, a pager): the buffer
 * activated in full screen is fitted too, and when the console leaves full screen both buffers are back
 * as they were, the one that is not active included.
 */
static VOID TestBuffers(VOID)
{
    HANDLE hSecond;
    CONSOLE_SCREEN_BUFFER_INFO A0, B0, Full, FullA, Now;
    STATE Windowed;
    int AltDown = 0, Enter = 0, Resize = 0;
    COORD Size = {0, 0};

    hSecond = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        NULL, CONSOLE_TEXTMODE_BUFFER, NULL);
    if (hSecond == INVALID_HANDLE_VALUE)
    {
        Fail("CreateConsoleScreenBuffer failed with %lu", GetLastError());
        return;
    }
    WriteLine(hOut);
    WriteLine(hSecond);
    WaitForWindow();
    GetState(&Windowed);
    A0 = Windowed.Info;
    GetConsoleScreenBufferInfo(hSecond, &B0);

    if (!TestFullScreen(&Windowed))
        goto Done;
    GetConsoleScreenBufferInfo(hOut, &FullA);
    SetConsoleActiveScreenBuffer(hSecond);
    Sleep(300);
    GetConsoleScreenBufferInfo(hSecond, &Full);
    CheckFitted("a buffer activated in full screen", hSecond, &B0, &Full);

    FlushConsoleInputBuffer(hIn);
    if (!SendAltEnter())
        goto Done;
    CollectSwitch(FALSE, NULL, &AltDown, &Enter, &Resize, &Size);
    /*
     * Ours: every buffer that was fitted is back as it was. Windows 10 (measured, 1280x800 and 800x600) does not
     * restore a buffer once the program has switched buffers in full screen: the first buffer keeps its full
     * screen width and the second one has a width a little above the one it had (122 for 120, 98 for 95).
     * Either result passes; a buffer narrower than it was, or one of another height, does not.
     * (Windows 10 re-wraps the text of a buffer it makes narrower, so no line is lost there either; ours never
     * narrows a buffer, and the first row of both buffers is checked below in either case.)
     */
    GetConsoleScreenBufferInfo(hOut, &Now);
    CHECK((Now.dwSize.X == A0.dwSize.X && Now.dwSize.Y == A0.dwSize.Y) ||
          (Now.dwSize.X == FullA.dwSize.X && Now.dwSize.Y >= A0.dwSize.Y),
          "the buffer that was fitted first, back in the window: %dx%d, was %dx%d (%dx%d in full screen)",
          Now.dwSize.X, Now.dwSize.Y, A0.dwSize.X, A0.dwSize.Y, FullA.dwSize.X, FullA.dwSize.Y);
    GetConsoleScreenBufferInfo(hSecond, &Now);
    CHECK((Now.dwSize.X == B0.dwSize.X && Now.dwSize.Y == B0.dwSize.Y) ||
          (Now.dwSize.X >= B0.dwSize.X && Now.dwSize.Y == B0.dwSize.Y),
          "the buffer activated in full screen, back in the window: %dx%d, was %dx%d", Now.dwSize.X, Now.dwSize.Y,
          B0.dwSize.X, B0.dwSize.Y);
    CheckLine("the first buffer after the switch", hOut);
    CheckLine("the second buffer after the switch", hSecond);

Done:
    SetConsoleActiveScreenBuffer(hOut);
    CloseHandle(hSecond);
}

static DWORD ChildMain(PCWSTR ReportFile)
{
    CHAR Narrow[MAX_PATH];
    DWORD Mode;
    STATE Windowed;
    COORD Dummy;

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
    SetForegroundWindow(hWnd);
    Sleep(500);
    if (GetForegroundWindow() != hWnd)
    {
        keybd_event(VK_MENU, 0, 0, 0);
        keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
        SetForegroundWindow(hWnd);
        Sleep(500);
    }
    if (GetForegroundWindow() != hWnd)
    {
        fprintf(Report, "SKIP the console window cannot take the keyboard focus\n");
        fclose(Report);
        return 0;
    }

    GetConsoleMode(hIn, &Mode);
    SetConsoleMode(hIn, ENABLE_WINDOW_INPUT);

    /* One buffer: a line of 120 characters survives the round trip, wherever the screen is narrower than it */
    WriteLine(hOut);
    WaitForWindow();
    GetState(&Windowed);
    if (TestFullScreen(&Windowed))
    {
        TestSetSizeInFullScreen();
        if (TestBackToWindow(&Windowed))
            CheckLine("one buffer", hOut);
    }

    /* The window must be as it was before the next part, and a console that is still full screen goes back */
    GetState(&Windowed);
    if (Windowed.ModeOk && Windowed.Mode != 0)
        SetConsoleDisplayMode(hOut, CONSOLE_WINDOWED_MODE, &Dummy);
    if (!LostFocus)
        TestBuffers();

    GetState(&Windowed);
    if (Windowed.ModeOk && Windowed.Mode != 0)
        SetConsoleDisplayMode(hOut, CONSOLE_WINDOWED_MODE, &Dummy);
    SetConsoleMode(hIn, Mode);
    fclose(Report);
    return Failures;
}

START_TEST(ConsoleAltEnter)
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
    StringCbPrintfW(ReportFile, sizeof(ReportFile), L"%lsaltenter-%lu.txt", TempPath, GetCurrentProcessId());
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleAltEnter child \"%ls\"", FileName, ReportFile);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, CREATE_NEW_CONSOLE,
                        NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        skip("CreateProcessW failed with %lu\n", GetLastError());
        return;
    }
    CloseHandle(ProcessInfo.hThread);
    Wait = WaitForSingleObject(ProcessInfo.hProcess, 240000);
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
