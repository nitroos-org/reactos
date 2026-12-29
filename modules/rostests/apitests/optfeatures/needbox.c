/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     optfeatures /need:<id>: the question names the program that asks
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/* optfeatures.exe is a NitroOS program: the expectations are ours. The box is answered No, nothing is installed. */

#include <apitest.h>
#include <winuser.h>
#include <wchar.h>
#include <wctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
    DWORD Pid;
    HWND Box;
} FIND_BOX;

/* The feature asked for and a word of its name. Setup installs the HTML engine, which mshtml asks for; where it is there,
 * no question is asked for it, and the box is tested with a feature that no image carries. */
static const WCHAR *Feature = L"wine-gecko";
static const WCHAR *FeatureWord = L"gecko";

static void PickFeature(void)
{
    static const WCHAR Engine[] = L"\\gecko\\2.47.4\\wine_gecko\\xul.dll";
    WCHAR Path[MAX_PATH + 40];
    UINT Len;

    Len = GetSystemWow64DirectoryW(Path, MAX_PATH);
    if (!Len)
        Len = GetSystemDirectoryW(Path, MAX_PATH);
    wcscpy(Path + Len, Engine);
    if (GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES)
    {
        Feature = L"dotnet-framework-4.8";
        FeatureWord = L"framework";
    }
}

static BOOL CALLBACK FindBoxProc(HWND hwnd, LPARAM lParam)
{
    FIND_BOX *Find = (FIND_BOX *)lParam;
    WCHAR Class[16];
    DWORD Pid = 0;

    GetWindowThreadProcessId(hwnd, &Pid);
    if (Pid == Find->Pid && GetClassNameW(hwnd, Class, ARRAYSIZE(Class)) && !wcscmp(Class, L"#32770") &&
        IsWindowVisible(hwnd))
    {
        Find->Box = hwnd;
        return FALSE;
    }
    return TRUE;
}

typedef struct
{
    WCHAR *Text;
    size_t Cch;
} BOX_TEXT;

static BOOL CALLBACK CollectTextProc(HWND hwnd, LPARAM lParam)
{
    BOX_TEXT *Box = (BOX_TEXT *)lParam;
    WCHAR Class[16];
    size_t Len = wcslen(Box->Text);

    if (GetClassNameW(hwnd, Class, ARRAYSIZE(Class)) && !_wcsicmp(Class, L"Static") && Len + 2 < Box->Cch)
    {
        GetWindowTextW(hwnd, Box->Text + Len, (int)(Box->Cch - Len - 1));
        wcscat(Box->Text, L"\n");
    }
    return TRUE;
}

/* Waits for the box of optfeatures (process Pid); FALSE when the process ended or no box came up */
static BOOL WaitBox(HANDLE Process, DWORD Pid, HWND *Box, DWORD *Wait)
{
    FIND_BOX Find;
    DWORD Start;

    Find.Pid = Pid;
    Find.Box = NULL;
    Start = GetTickCount();
    do
    {
        *Wait = WaitForSingleObject(Process, 200);
        if (*Wait == WAIT_OBJECT_0)
            break;
        EnumWindows(FindBoxProc, (LPARAM)&Find);
    } while (!Find.Box && GetTickCount() - Start < 30000);
    *Box = Find.Box;
    return Find.Box != NULL;
}

/* No (Yes/No box of an administrator) or OK (box of a user who cannot install) */
static void AnswerNo(HWND Box, HANDLE Process)
{
    DWORD Wait, ExitCode = 0;

    PostMessageW(Box, WM_COMMAND, IDNO, 0);
    PostMessageW(Box, WM_COMMAND, IDOK, 0);
    Wait = WaitForSingleObject(Process, 10000);
    ok(Wait == WAIT_OBJECT_0, "optfeatures did not end after the answer\n");
    GetExitCodeProcess(Process, &ExitCode);
    ok(ExitCode == 2 || ExitCode == 3, "exit code %lu, expected 2 (declined) or 3 (not an administrator)\n", ExitCode);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(Process, 1);
}

/* The last line of need.log that holds Marker, or an empty string */
static void ReadLogLine(const char *Marker, char *Line, size_t Cch)
{
    WCHAR Path[MAX_PATH];
    HANDLE File;
    static char Data[65536];
    DWORD Got = 0;
    char *Found = NULL, *p, *End;
    UINT Len;

    Line[0] = 0;
    Len = GetWindowsDirectoryW(Path, MAX_PATH);
    if (!Len || Len >= MAX_PATH - 32)
        return;
    wcscpy(Path + Len, L"\\Featmgr\\Logs\\need.log");
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    /* The end of the file */
    Len = GetFileSize(File, NULL);
    if (Len != INVALID_FILE_SIZE && Len > sizeof(Data) - 1)
        SetFilePointer(File, Len - (sizeof(Data) - 1), NULL, FILE_BEGIN);
    ReadFile(File, Data, sizeof(Data) - 1, &Got, NULL);
    CloseHandle(File);
    Data[Got] = 0;
    for (p = strstr(Data, Marker); p; p = strstr(p + 1, Marker))
        Found = p;
    if (!Found)
        return;
    /* From the start of that line to its end */
    while (Found > Data && Found[-1] != '\n')
        --Found;
    End = Found;
    while (*End && *End != '\r' && *End != '\n')
        ++End;
    Len = (UINT)min((size_t)(End - Found), Cch - 1);
    memcpy(Line, Found, Len);
    Line[Len] = 0;
}

/* A program whose description holds a line break and is longer than what is shown */
static void NeedFromDescribedParent(void)
{
    WCHAR Helper[MAX_PATH + 32], Cmd[2 * MAX_PATH + 64], PidFile[MAX_PATH], Dir[MAX_PATH], Text[2048], *p;
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    BOX_TEXT BoxText = { Text, ARRAYSIZE(Text) };
    HANDLE File, Child = NULL;
    HWND Box;
    DWORD Wait = 0, ExitCode = 0, Got, Start, Pid = 0;
    char PidText[16], LogLine[1024];

    GetModuleFileNameW(NULL, Helper, MAX_PATH);
    p = wcsrchr(Helper, L'\\');
    if (!p)
        return;
    wcscpy(p + 1, L"optfeatures_needparent.exe");
    if (GetFileAttributesW(Helper) == INVALID_FILE_ATTRIBUTES)
    {
        ok(0, "%ls not found\n", Helper);
        return;
    }
    GetTempPathW(MAX_PATH, Dir);
    swprintf(PidFile, ARRAYSIZE(PidFile), L"%lsoptfeatures_needparent.pid", Dir);
    DeleteFileW(PidFile);

    swprintf(Cmd, ARRAYSIZE(Cmd), L"\"%ls\" \"%ls\" %ls", Helper, PidFile, Feature);
    if (!CreateProcessW(Helper, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        ok(0, "CreateProcessW failed: %lu\n", GetLastError());
        return;
    }

    /* The helper writes the process id of its optfeatures child */
    Start = GetTickCount();
    do
    {
        File = CreateFileW(PidFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            Got = 0;
            ReadFile(File, PidText, sizeof(PidText) - 1, &Got, NULL);
            CloseHandle(File);
            PidText[Got] = 0;
            Pid = strtoul(PidText, NULL, 10);
        }
        if (!Pid)
            Sleep(100);
    } while (!Pid && GetTickCount() - Start < 10000 && WaitForSingleObject(Pi.hProcess, 0) != WAIT_OBJECT_0);
    if (Pid)
        Child = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Pid);
    ok(Child != NULL, "no optfeatures child of the helper (pid %lu)\n", Pid);

    if (Child && WaitBox(Child, Pid, &Box, &Wait))
    {
        Text[0] = UNICODE_NULL;
        EnumChildWindows(Box, CollectTextProc, (LPARAM)&BoxText);
        trace("box text: %ls\n", Text);
        /* The line break of the description is not one in the box, and the description is cut short */
        ok(wcsstr(Text, L"Line one  Line two   Zed") != NULL, "the description's line break or separators are in the box: %ls\n",
           Text);
        ok(wcsstr(Text, L"tailmark") == NULL, "the whole over-long description is in the box: %ls\n", Text);
        ok(wcsstr(Text, L"...") != NULL, "the cut description does not end with ...: %ls\n", Text);
        AnswerNo(Box, Child);

        /* The same in need.log: one line, cut short */
        ReadLogLine("Line one", LogLine, sizeof(LogLine));
        ok(strstr(LogLine, "Line one  Line two   Zed") != NULL, "need.log line: %s\n", LogLine);
        ok(strstr(LogLine, "tailmark") == NULL, "need.log line: %s\n", LogLine);
    }
    else if (Child)
    {
        GetExitCodeProcess(Child, &ExitCode);
        if (Wait == WAIT_OBJECT_0 && ExitCode == 0)
            skip("%ls is installed already: no question is asked\n", Feature);
        else
            ok(0, "no box from optfeatures /need:%ls (exit code %lu, wait %lu)\n", Feature, ExitCode, Wait);
        if (Wait != WAIT_OBJECT_0)
            TerminateProcess(Child, 1);
    }
    if (Child)
        CloseHandle(Child);
    if (WaitForSingleObject(Pi.hProcess, 10000) != WAIT_OBJECT_0)
        TerminateProcess(Pi.hProcess, 1);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    DeleteFileW(PidFile);
}

START_TEST(NeedBox)
{
    WCHAR App[MAX_PATH], Cmd[MAX_PATH + 32], Self[MAX_PATH], Text[2048], *SelfName, *p;
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    HWND Box;
    BOX_TEXT BoxText = { Text, ARRAYSIZE(Text) };
    DWORD ExitCode = 0, Wait = 0;
    UINT Len;

    Len = GetSystemDirectoryW(App, MAX_PATH);
    wcscpy(App + Len, L"\\optfeatures.exe");
    if (GetFileAttributesW(App) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%ls not found\n", App);
        return;
    }

    GetModuleFileNameW(NULL, Self, MAX_PATH);
    SelfName = wcsrchr(Self, L'\\');
    SelfName = SelfName ? SelfName + 1 : Self;

    PickFeature();
    swprintf(Cmd, ARRAYSIZE(Cmd), L"\"%ls\" /need:%ls", App, Feature);
    if (!CreateProcessW(App, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        ok(0, "CreateProcessW failed: %lu\n", GetLastError());
        return;
    }

    /* The box comes up, or the process ends at once when the feature is already installed */
    if (!WaitBox(Pi.hProcess, Pi.dwProcessId, &Box, &Wait))
    {
        GetExitCodeProcess(Pi.hProcess, &ExitCode);
        if (Wait == WAIT_OBJECT_0 && ExitCode == 0)
            skip("%ls is installed already: no question is asked\n", Feature);
        else
            ok(0, "no box from optfeatures /need:%ls (exit code %lu, wait %lu)\n", Feature, ExitCode, Wait);
        if (Wait != WAIT_OBJECT_0)
            TerminateProcess(Pi.hProcess, 1);
        CloseHandle(Pi.hProcess);
        CloseHandle(Pi.hThread);
        return;
    }

    Text[0] = UNICODE_NULL;
    EnumChildWindows(Box, CollectTextProc, (LPARAM)&BoxText);
    trace("box text: %ls\n", Text);
    for (p = Text; *p; ++p)
        *p = towlower(*p);
    for (p = SelfName; *p; ++p)
        *p = towlower(*p);
    ok(wcsstr(Text, SelfName) != NULL, "the box does not name the program %ls\n", SelfName);
    ok(wcsstr(Text, FeatureWord) != NULL, "the box does not name the feature\n");
    ok(wcsstr(Text, L"without it") != NULL, "the box does not say what is missing without the feature\n");

    AnswerNo(Box, Pi.hProcess);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);

    NeedFromDescribedParent();
}
