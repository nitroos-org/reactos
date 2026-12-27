/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the history values the console properties message applies
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The console properties message (WM_SETCONSOLEINFO, sent by the console leader with a section of its
 * own) is a channel of our own console: our properties dialog applies its settings with it. Windows 10
 * leaves the history unchanged whatever the message holds. On our system the message changes the history
 * size and the number of history buffers only when both are at most 32767, the limits SetConsoleHistoryInfo
 * has; otherwise the history stays as it was. The cases that apply values run only on our system; the cases
 * with values above the limits expect the history unchanged on both.
 *
 * The screen buffer, window, cursor and code page settings in the section are the console's current ones;
 * the colour table and the font are fixed values (the child's console is thrown away afterwards).
 *
 * The test starts a child with a console of its own (the child is its leader) and the child sends the
 * message to its console window.
 */

#include "precomp.h"

#include <stdarg.h>
#include <stdio.h>
#include <wingdi.h>
#include <winuser.h>

#define WM_SETCONSOLEINFO_TEST (WM_USER + 201)

#pragma pack(push, 4)
typedef struct _TEST_STATE_INFO
{
    ULONG       cbSize;
    COORD       ScreenBufferSize;
    COORD       WindowSize;
    POINT       WindowPosition;
    COORD       FontSize;
    ULONG       FontFamily;
    ULONG       FontWeight;
    WCHAR       FaceName[LF_FACESIZE];
    ULONG       CursorSize;
    BOOL        FullScreen;
    BOOL        QuickEdit;
    BOOL        AutoPosition;
    BOOL        InsertMode;
    USHORT      ScreenAttributes;
    USHORT      PopupAttributes;
    BOOL        HistoryNoDup;
    ULONG       HistoryBufferSize;
    ULONG       NumberOfHistoryBuffers;
    COLORREF    ColorTable[16];
    ULONG       CodePage;
    HWND        hWnd;
    WCHAR       ConsoleTitle[1];
} TEST_STATE_INFO;
#pragma pack(pop)

#ifndef ENABLE_INSERT_MODE
#define ENABLE_INSERT_MODE      0x0020
#endif
#ifndef ENABLE_QUICK_EDIT_MODE
#define ENABLE_QUICK_EDIT_MODE  0x0040
#endif

/* These structures and their functions are not declared for the Windows version these tests are built for */
typedef struct _TEST_HISTORY_INFO
{
    ULONG cbSize;
    UINT HistoryBufferSize;
    UINT NumberOfHistoryBuffers;
    DWORD dwFlags;
} TEST_HISTORY_INFO;

#define TEST_HISTORY_NO_DUP_FLAG 0x0001

typedef BOOL (WINAPI *PFN_HISTORY_INFO)(TEST_HISTORY_INFO *);

static FILE *Report;
static int Failures;
static PFN_HISTORY_INFO pGetConsoleHistoryInfo, pSetConsoleHistoryInfo;

/* A colour table to send (any valid one does: the child's console is thrown away) */
static const COLORREF Colors[16] =
{
    RGB(0, 0, 0), RGB(0, 0, 128), RGB(0, 128, 0), RGB(0, 128, 128),
    RGB(128, 0, 0), RGB(128, 0, 128), RGB(128, 128, 0), RGB(192, 192, 192),
    RGB(128, 128, 128), RGB(0, 0, 255), RGB(0, 255, 0), RGB(0, 255, 255),
    RGB(255, 0, 0), RGB(255, 0, 255), RGB(255, 255, 0), RGB(255, 255, 255)
};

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

/* Sends the properties message with the given history values */
static BOOL SendProperties(ULONG Size, ULONG Buffers, BOOL NoDup)
{
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE), hIn = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE hSection;
    TEST_STATE_INFO *Info;
    CONSOLE_SCREEN_BUFFER_INFO Csbi;
    CONSOLE_FONT_INFO Font;
    CONSOLE_CURSOR_INFO Cursor;
    DWORD Mode = 0;
    RECT rc;
    HWND hWnd = GetConsoleWindow();

    ZeroMemory(&Font, sizeof(Font));
    if (!GetConsoleScreenBufferInfo(hOut, &Csbi) || !GetCurrentConsoleFont(hOut, FALSE, &Font) ||
        !GetConsoleCursorInfo(hOut, &Cursor))
    {
        Fail("reading the current settings failed with %lu", GetLastError());
        return FALSE;
    }
    GetConsoleMode(hIn, &Mode);
    GetWindowRect(hWnd, &rc);

    hSection = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(*Info), NULL);
    if (!hSection)
    {
        Fail("CreateFileMappingW failed with %lu", GetLastError());
        return FALSE;
    }
    Info = MapViewOfFile(hSection, FILE_MAP_WRITE, 0, 0, sizeof(*Info));
    if (!Info)
    {
        Fail("MapViewOfFile failed with %lu", GetLastError());
        CloseHandle(hSection);
        return FALSE;
    }
    ZeroMemory(Info, sizeof(*Info));
    Info->cbSize = sizeof(*Info);
    Info->ScreenBufferSize = Csbi.dwSize;
    Info->WindowSize.X = Csbi.srWindow.Right - Csbi.srWindow.Left + 1;
    Info->WindowSize.Y = Csbi.srWindow.Bottom - Csbi.srWindow.Top + 1;
    Info->WindowPosition.x = rc.left;
    Info->WindowPosition.y = rc.top;
    Info->FontSize = Font.dwFontSize;
    Info->FontWeight = FW_NORMAL;
    Info->CursorSize = Cursor.bVisible ? Cursor.dwSize : 0;
    Info->QuickEdit = !!(Mode & ENABLE_QUICK_EDIT_MODE);
    Info->InsertMode = !!(Mode & ENABLE_INSERT_MODE);
    Info->ScreenAttributes = Csbi.wAttributes;
    Info->PopupAttributes = Csbi.wAttributes;
    Info->HistoryNoDup = NoDup;
    Info->HistoryBufferSize = Size;
    Info->NumberOfHistoryBuffers = Buffers;
    memcpy(Info->ColorTable, Colors, sizeof(Info->ColorTable));
    Info->CodePage = GetConsoleOutputCP();
    Info->hWnd = hWnd;
    UnmapViewOfFile(Info);

    SendMessageW(hWnd, WM_SETCONSOLEINFO_TEST, (WPARAM)hSection, 0);
    CloseHandle(hSection);
    return TRUE;
}

static VOID CheckHistory(const char *What, UINT Size, UINT Buffers, DWORD Flags)
{
    TEST_HISTORY_INFO Hist;

    ZeroMemory(&Hist, sizeof(Hist));
    Hist.cbSize = sizeof(Hist);
    if (!pGetConsoleHistoryInfo(&Hist))
    {
        Fail("%s: GetConsoleHistoryInfo failed with %lu", What, GetLastError());
        return;
    }
    if (Hist.HistoryBufferSize != Size || Hist.NumberOfHistoryBuffers != Buffers || Hist.dwFlags != Flags)
        Fail("%s: size %u buffers %u flags %lu, expected %u %u %lu", What, Hist.HistoryBufferSize,
             Hist.NumberOfHistoryBuffers, Hist.dwFlags, Size, Buffers, Flags);
}

static VOID SetHistory(UINT Size, UINT Buffers, DWORD Flags)
{
    TEST_HISTORY_INFO Hist;

    Hist.cbSize = sizeof(Hist);
    Hist.HistoryBufferSize = Size;
    Hist.NumberOfHistoryBuffers = Buffers;
    Hist.dwFlags = Flags;
    if (!pSetConsoleHistoryInfo(&Hist))
        Fail("SetConsoleHistoryInfo(%u, %u, %lu) failed with %lu", Size, Buffers, Flags, GetLastError());
}

static int ChildMain(PCWSTR ReportFile)
{
    HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
    UINT Size = 50, Buffers = 4;

    Report = _wfopen(ReportFile, L"w");
    if (!Report) return 100;

    pGetConsoleHistoryInfo = (PFN_HISTORY_INFO)GetProcAddress(hKernel32, "GetConsoleHistoryInfo");
    pSetConsoleHistoryInfo = (PFN_HISTORY_INFO)GetProcAddress(hKernel32, "SetConsoleHistoryInfo");
    if (!GetConsoleWindow() || !pGetConsoleHistoryInfo || !pSetConsoleHistoryInfo)
    {
        fprintf(Report, "SKIP no console window or no console history functions\n");
        fclose(Report);
        return 0;
    }

    /* The section holds a window handle: a 32-bit process on a 64-bit system sends the 32-bit layout, which the
       64-bit console does not take (its size is below that of the 64-bit layout) */
    {
        BOOL Wow64 = FALSE;

        if (IsWow64Process(GetCurrentProcess(), &Wow64) && Wow64)
        {
            fprintf(Report, "SKIP the properties section of a 32-bit process does not fit a 64-bit console\n");
            fclose(Report);
            return 0;
        }
    }

    SetHistory(50, 4, 0);
    CheckHistory("start", 50, 4, 0);

    /* Our system: values in the limits are taken */
    if (is_reactos())
    {
        if (SendProperties(60, 5, TRUE)) CheckHistory("60 5 no-dup", 60, 5, TEST_HISTORY_NO_DUP_FLAG);
        if (SendProperties(32767, 32767, FALSE)) CheckHistory("32767 32767", 32767, 32767, 0);
        if (SendProperties(0, 0, FALSE)) CheckHistory("0 0", 0, 0, 0);
        if (SendProperties(70, 6, FALSE)) CheckHistory("70 6", 70, 6, 0);
        Size = 70;
        Buffers = 6;
    }

    /* Both: values above the limits leave the history as it was, the no-duplicates state too */
    if (SendProperties(32768, 6, TRUE)) CheckHistory("size 32768", Size, Buffers, 0);
    if (SendProperties(70, 32768, TRUE)) CheckHistory("buffers 32768", Size, Buffers, 0);
    if (SendProperties(0xFFFFFFFF, 0xFFFFFFFF, TRUE)) CheckHistory("both 0xFFFFFFFF", Size, Buffers, 0);

    /* Our system: the next good values are taken */
    if (is_reactos() && SendProperties(50, 4, FALSE)) CheckHistory("50 4 again", 50, 4, 0);

    fclose(Report);
    return Failures;
}

START_TEST(ConsolePropsHistory)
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
    StringCbPrintfW(ReportFile, sizeof(ReportFile), L"%lscprops-%lu.txt", TempPath, GetCurrentProcessId());
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsolePropsHistory child \"%ls\"", FileName, ReportFile);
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
    else
    {
        ok(0, "no report from the child (exit code %lu)\n", ExitCode);
    }
    DeleteFileW(ReportFile);
    ok(ExitCode == 0, "%lu checks failed\n", ExitCode);
}
