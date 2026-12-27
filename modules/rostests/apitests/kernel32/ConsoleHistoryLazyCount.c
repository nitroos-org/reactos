/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A large number of commands for a history costs nothing until the commands are typed
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Many consoles (one child process each) set the number of commands of their history to 100000000, which Windows 10
 * takes, and all of them hold it at the same time. Every child then still stores and recalls lines. A console server
 * that allocated the room for the whole count at the call would need gigabytes for the set of them.
 */

#include "precomp.h"

typedef DWORD (WINAPI *PGET_HISTORY_LENGTH)(LPCWSTR);
typedef DWORD (WINAPI *PGET_HISTORY)(LPWSTR, DWORD, LPCWSTR);
typedef BOOL (WINAPI *PSET_NUMBER_OF_COMMANDS)(DWORD, LPCWSTR);

#define CHILDREN 24
#define COUNT 100000000

#define FAIL_SETUP   0x01
#define FAIL_SET     0x02
#define FAIL_FIRST   0x04
#define FAIL_SECOND  0x08
#define FAIL_WAIT    0x10

static VOID
TypeLine(HANDLE hIn, PCWSTR Text)
{
    INPUT_RECORD Records[64];
    DWORD Count = 0, Written, Read;
    WCHAR Line[64];
    WCHAR Key;

    for (; ; Text++)
    {
        Key = *Text ? *Text : L'\r';
        RtlZeroMemory(&Records[Count], sizeof(Records[Count]));
        Records[Count].EventType = KEY_EVENT;
        Records[Count].Event.KeyEvent.bKeyDown = TRUE;
        Records[Count].Event.KeyEvent.wRepeatCount = 1;
        Records[Count].Event.KeyEvent.uChar.UnicodeChar = Key;
        Records[Count + 1] = Records[Count];
        Records[Count + 1].Event.KeyEvent.bKeyDown = FALSE;
        Count += 2;
        if (!*Text || Count + 2 > _countof(Records))
            break;
    }
    WriteConsoleInputW(hIn, Records, Count, &Written);
    ReadConsoleW(hIn, Line, _countof(Line), &Read, NULL);
}

/* The exit code of a child names what failed; 0 is success */
static DWORD
ChildMain(ULONG ParentId)
{
    HMODULE hKernel = GetModuleHandleW(L"kernel32.dll");
    PGET_HISTORY_LENGTH pLength = (PGET_HISTORY_LENGTH)GetProcAddress(hKernel, "GetConsoleCommandHistoryLengthW");
    PGET_HISTORY pHistory = (PGET_HISTORY)GetProcAddress(hKernel, "GetConsoleCommandHistoryW");
    PSET_NUMBER_OF_COMMANDS pSet = (PSET_NUMBER_OF_COMMANDS)GetProcAddress(hKernel, "SetConsoleNumberOfCommandsW");
    WCHAR Exe[MAX_PATH], Name[64], Buffer[64];
    PWCHAR Base;
    HANDLE hIn, hSet, hGo;
    DWORD Bytes, Code = 0, OldMode;

    hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                      OPEN_EXISTING, 0, NULL);
    swprintf(Name, _countof(Name), L"ConsoleHistoryLazyCountSet%lu", ParentId);
    hSet = OpenSemaphoreW(SEMAPHORE_MODIFY_STATE, FALSE, Name);
    swprintf(Name, _countof(Name), L"ConsoleHistoryLazyCountGo%lu", ParentId);
    hGo = OpenEventW(SYNCHRONIZE, FALSE, Name);
    if (!pLength || !pHistory || !pSet || hIn == INVALID_HANDLE_VALUE || !hSet || !hGo ||
        !GetConsoleMode(hIn, &OldMode))
        return FAIL_SETUP;
    SetConsoleMode(hIn, ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT);
    GetModuleFileNameW(NULL, Exe, _countof(Exe));
    Base = wcsrchr(Exe, L'\\');
    Base = Base ? Base + 1 : Exe;

    TypeLine(hIn, L"first");
    if (!pSet(COUNT, Base))
        Code |= FAIL_SET;
    if (pLength(Base) != (wcslen(L"first") + 1) * sizeof(WCHAR))
        Code |= FAIL_FIRST;

    /* All the children hold the count now */
    ReleaseSemaphore(hSet, 1, NULL);
    if (WaitForSingleObject(hGo, 120000) != WAIT_OBJECT_0)
        return Code | FAIL_WAIT;

    TypeLine(hIn, L"second");
    Bytes = pLength(Base);
    ZeroMemory(Buffer, sizeof(Buffer));
    pHistory(Buffer, sizeof(Buffer), Base);
    if (Bytes != (wcslen(L"first") + 1 + wcslen(L"second") + 1) * sizeof(WCHAR) ||
        wcscmp(Buffer, L"first") || wcscmp(Buffer + 6, L"second"))
        Code |= FAIL_SECOND;
    return Code;
}

START_TEST(ConsoleHistoryLazyCount)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    WCHAR Exe[MAX_PATH], Name[64], Cmd[MAX_PATH + 64];
    HANDLE hSet, hGo, Procs[CHILDREN];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD i, Started = 0, Wait, Code;

    if (argc >= 4 && !strcmp(argv[2], "child"))
        ExitProcess(ChildMain(strtoul(argv[3], NULL, 10)));

    swprintf(Name, _countof(Name), L"ConsoleHistoryLazyCountSet%lu", GetCurrentProcessId());
    hSet = CreateSemaphoreW(NULL, 0, CHILDREN, Name);
    swprintf(Name, _countof(Name), L"ConsoleHistoryLazyCountGo%lu", GetCurrentProcessId());
    hGo = CreateEventW(NULL, TRUE, FALSE, Name);
    if (!hSet || !hGo)
    {
        skip("no events (%lu)\n", GetLastError());
        return;
    }
    GetModuleFileNameW(NULL, Exe, _countof(Exe));
    for (i = 0; i < CHILDREN; i++)
    {
        swprintf(Cmd, _countof(Cmd), L"\"%ls\" ConsoleHistoryLazyCount child %lu", Exe, GetCurrentProcessId());
        RtlZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        if (!CreateProcessW(Exe, Cmd, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &si, &pi))
            break;
        CloseHandle(pi.hThread);
        Procs[Started++] = pi.hProcess;
    }
    ok(Started == CHILDREN, "%lu of %d children started (error %lu)\n", Started, CHILDREN, GetLastError());

    /* Every child holds the count of 100000000 before any of them goes on */
    for (i = 0; i < Started; i++)
    {
        Wait = WaitForSingleObject(hSet, 60000);
        if (Wait != WAIT_OBJECT_0)
            break;
    }
    ok(i == Started, "only %lu of %lu children set the count\n", i, Started);
    SetEvent(hGo);

    for (i = 0; i < Started; i++)
    {
        Wait = WaitForSingleObject(Procs[i], 60000);
        ok(Wait == WAIT_OBJECT_0, "child %lu did not end (%lu)\n", i, Wait);
        if (Wait != WAIT_OBJECT_0)
        {
            TerminateProcess(Procs[i], 9);
            CloseHandle(Procs[i]);
            continue;
        }
        GetExitCodeProcess(Procs[i], &Code);
        ok(Code == 0, "child %lu: failures 0x%lx (1 setup, 2 count refused, 4 first line, 8 second line, 0x10 wait)\n", i, Code);
        CloseHandle(Procs[i]);
    }
    CloseHandle(hSet);
    CloseHandle(hGo);
}
