/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that a file dropped onto a console window is pasted as its path
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A drop is what a dropping program does when the target window accepts files and has no drop target
 * of its own: it posts WM_DROPFILES with a block of DROPFILES and the file names, and USER copies the
 * block into the process of the window. The console window pastes the first name as typed input, in
 * double quotes when it holds a space; a drop block larger than 16 MB (a drop of very many names) pastes its
 * first name too.
 *
 * The test starts a child with a console of its own. The child starts a poster process that has no
 * console and posts the drop to the child's console window, then reads what was typed.
 */

#include "precomp.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <winuser.h>

typedef struct _TEST_DROPFILES
{
    DWORD pFiles;
    POINT pt;
    BOOL fNC;
    BOOL fWide;
} TEST_DROPFILES;

static HANDLE hIn;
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

/* The size of the large drop block: more than 16 MB */
#define LARGE_DROP_SIZE (17 * 1024 * 1024)

/*
 * A drop block with one name (wide or not), as a dropping program makes it. Large: a wide block of LARGE_DROP_SIZE
 * bytes, the name first, then further names of 'x' to the end.
 */
static HGLOBAL MakeDrop(PCWSTR Name, BOOL Wide, BOOL Large)
{
    SIZE_T Len = wcslen(Name);
    SIZE_T Size = Large ? LARGE_DROP_SIZE : sizeof(TEST_DROPFILES) + (Len + 2) * (Wide ? sizeof(WCHAR) : 1);
    HGLOBAL hDrop = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, Size);
    TEST_DROPFILES *Drop;

    if (!hDrop) return NULL;
    Drop = GlobalLock(hDrop);
    Drop->pFiles = sizeof(TEST_DROPFILES);
    Drop->fWide = Wide;
    if (Wide)
    {
        memcpy(Drop + 1, Name, Len * sizeof(WCHAR));
        if (Large)
        {
            /* "x" names after the first one, the list ended by two zero characters */
            PWCHAR p = (PWCHAR)(Drop + 1) + Len + 1, End = (PWCHAR)((PBYTE)Drop + Size) - 3;
            for (; p < End; p += 2) *p = L'x';
        }
    }
    else
        WideCharToMultiByte(CP_ACP, 0, Name, (int)Len, (LPSTR)(Drop + 1), (int)Len + 1, NULL, NULL);
    GlobalUnlock(hDrop);
    return hDrop;
}

/* The poster: posts a drop of Name onto the window (Mode 0 ANSI, 1 wide, 2 large wide). USER frees the block. */
static int PosterMain(HWND hWnd, PCWSTR Name, int Mode)
{
    HGLOBAL hDrop = MakeDrop(Name, Mode != 0, Mode == 2);

    if (!hDrop) return 2;
    return PostMessageW(hWnd, WM_DROPFILES, (WPARAM)hDrop, 0) ? 0 : 1;
}

/* The characters of the key-down events typed into the console, until nothing comes for a while */
static DWORD ReadTyped(PWSTR Text, DWORD Max)
{
    DWORD Count = 0, Waited = 0, Events, Read, i;
    INPUT_RECORD Records[64];

    while (Waited < (Count ? 600u : 5000u))
    {
        if (!GetNumberOfConsoleInputEvents(hIn, &Events) || Events == 0)
        {
            Sleep(50);
            Waited += 50;
            continue;
        }
        Waited = 0;
        if (!ReadConsoleInputW(hIn, Records, _countof(Records), &Read)) break;
        for (i = 0; i < Read; i++)
        {
            if (Records[i].EventType == KEY_EVENT && Records[i].Event.KeyEvent.bKeyDown &&
                Records[i].Event.KeyEvent.uChar.UnicodeChar && Count + 1 < Max)
            {
                Text[Count++] = Records[i].Event.KeyEvent.uChar.UnicodeChar;
            }
        }
    }
    Text[Count] = UNICODE_NULL;
    return Count;
}

/* Starts the poster for Name onto the console window of this process and waits for it */
static BOOL RunPoster(PCWSTR Name, int Mode)
{
    WCHAR FileName[MAX_PATH], CommandLine[3 * MAX_PATH];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    DWORD ExitCode = 1;

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleDropFiles poster %Iu %d \"%ls\"",
                    FileName, (ULONG_PTR)GetConsoleWindow(), Mode, Name);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, DETACHED_PROCESS,
                        NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        Fail("starting the poster failed with %lu", GetLastError());
        return FALSE;
    }
    CloseHandle(ProcessInfo.hThread);
    if (WaitForSingleObject(ProcessInfo.hProcess, 30000) != WAIT_OBJECT_0)
        TerminateProcess(ProcessInfo.hProcess, 3);
    GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);
    CloseHandle(ProcessInfo.hProcess);
    if (ExitCode != 0)
    {
        Fail("the poster for '%ls' ended with %lu", Name, ExitCode);
        return FALSE;
    }
    return TRUE;
}

static VOID TestDrop(PCWSTR Name, int Mode, PCWSTR Expected)
{
    static const char *Modes[] = { "ANSI", "wide", "large wide" };
    WCHAR Typed[MAX_PATH * 2];

    FlushConsoleInputBuffer(hIn);
    if (!RunPoster(Name, Mode)) return;
    ReadTyped(Typed, _countof(Typed));
    if (wcscmp(Typed, Expected))
        Fail("drop of '%ls' (%s): typed '%ls', expected '%ls'", Name, Modes[Mode], Typed, Expected);
}

static int ChildMain(PCWSTR ReportFile)
{
    DWORD Saved;

    Report = _wfopen(ReportFile, L"w");
    if (!Report) return 100;

    hIn = GetStdHandle(STD_INPUT_HANDLE);
    if (!GetConsoleWindow() || !GetConsoleMode(hIn, &Saved))
    {
        fprintf(Report, "SKIP the child has no console window\n");
        fclose(Report);
        return 0;
    }

    TestDrop(L"C:\\Drop Test\\file one.txt", 1, L"\"C:\\Drop Test\\file one.txt\"");
    TestDrop(L"C:\\DropTest\\file.txt", 1, L"C:\\DropTest\\file.txt");
    TestDrop(L"C:\\Drop Test\\ansi name.txt", 0, L"\"C:\\Drop Test\\ansi name.txt\"");
    TestDrop(L"C:\\DropTest\\ansi.txt", 0, L"C:\\DropTest\\ansi.txt");
    TestDrop(L"C:\\DropTest\\large.txt", 2, L"C:\\DropTest\\large.txt");

    fclose(Report);
    return Failures;
}

START_TEST(ConsoleDropFiles)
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
    if (argc >= 6 && !strcmp(argv[2], "poster"))
    {
        WCHAR Wide[MAX_PATH];

        MultiByteToWideChar(CP_ACP, 0, argv[5], -1, Wide, _countof(Wide));
        ExitProcess(PosterMain((HWND)(ULONG_PTR)_strtoui64(argv[3], NULL, 10), Wide, atoi(argv[4])));
    }
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        WCHAR Wide[MAX_PATH];

        MultiByteToWideChar(CP_ACP, 0, argv[3], -1, Wide, _countof(Wide));
        ExitProcess(ChildMain(Wide));
    }

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    GetTempPathW(_countof(TempPath), TempPath);
    StringCbPrintfW(ReportFile, sizeof(ReportFile), L"%lscdrop-%lu.txt", TempPath, GetCurrentProcessId());
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleDropFiles child \"%ls\"", FileName, ReportFile);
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
