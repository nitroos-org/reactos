/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The command history popup of a console is closed by the keys of that console only
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <winuser.h>

#define STEP_TIMEOUT_MS 10000
#define FILL_CHAR L'.'

/*
 * Two child processes with a console each. Both consoles stay alive for the whole test.
 * "A" opens its history popup with F7; "B" presses Esc and F7 in its own console.
 */
typedef struct _CHILD
{
    HANDLE hIn, hOut;
    HANDLE hThread;
    WCHAR Line[64];
} CHILD;

static
DWORD
WINAPI
ReadThread(
    _In_ PVOID Parameter)
{
    CHILD *Child = Parameter;
    DWORD Read;

    if (!ReadConsoleW(Child->hIn, Child->Line, ARRAYSIZE(Child->Line) - 1, &Read, NULL))
        Read = 0;
    Child->Line[Read] = UNICODE_NULL;
    return 0;
}

static
VOID
SendKey(
    _In_ CHILD *Child,
    _In_ WORD VirtualKey,
    _In_ WCHAR Char)
{
    INPUT_RECORD Records[2];
    DWORD Written;

    RtlZeroMemory(Records, sizeof(Records));
    Records[0].EventType = KEY_EVENT;
    Records[0].Event.KeyEvent.bKeyDown = TRUE;
    Records[0].Event.KeyEvent.wRepeatCount = 1;
    Records[0].Event.KeyEvent.wVirtualKeyCode = VirtualKey;
    Records[0].Event.KeyEvent.uChar.UnicodeChar = Char;
    Records[1] = Records[0];
    Records[1].Event.KeyEvent.bKeyDown = FALSE;
    WriteConsoleInputW(Child->hIn, Records, 2, &Written);
}

static
VOID
StartLine(
    _In_ CHILD *Child)
{
    Child->hThread = CreateThread(NULL, 0, ReadThread, Child, 0, NULL);
}

/* Ends the pending line; every key sent before has been processed when this returns */
static
VOID
EndLine(
    _In_ CHILD *Child)
{
    SendKey(Child, VK_RETURN, L'\r');
    ok(WaitForSingleObject(Child->hThread, STEP_TIMEOUT_MS) == WAIT_OBJECT_0, "The line was not read\n");
    CloseHandle(Child->hThread);
}

/* The cell in the middle of the window, where a popup is drawn */
static
WCHAR
MiddleCell(
    _In_ CHILD *Child)
{
    CONSOLE_SCREEN_BUFFER_INFO Info;
    COORD Position;
    WCHAR Char = 0;
    DWORD Read;

    GetConsoleScreenBufferInfo(Child->hOut, &Info);
    Position.X = Info.srWindow.Left + (Info.srWindow.Right - Info.srWindow.Left + 1) / 2;
    Position.Y = Info.srWindow.Top + (Info.srWindow.Bottom - Info.srWindow.Top + 1) / 2;
    ReadConsoleOutputCharacterW(Child->hOut, &Char, 1, Position, &Read);
    return Char;
}

static
BOOL
WaitForMiddleCell(
    _In_ CHILD *Child,
    _In_ BOOL Popup)
{
    DWORD Start = GetTickCount();

    do
    {
        if ((MiddleCell(Child) != FILL_CHAR) == Popup)
            return TRUE;
        Sleep(20);
    } while (GetTickCount() - Start < STEP_TIMEOUT_MS);
    return FALSE;
}

/* A console of our own with one line in its history and a filled screen */
static
BOOL
Prepare(
    _Out_ CHILD *Child)
{
    CONSOLE_SCREEN_BUFFER_INFO Info;
    COORD Zero = { 0, 0 };
    DWORD Written;

    Child->hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    Child->hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Child->hIn == INVALID_HANDLE_VALUE || Child->hOut == INVALID_HANDLE_VALUE)
        return FALSE;
    SetConsoleMode(Child->hIn, ENABLE_PROCESSED_INPUT | ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT);

    StartLine(Child);
    SendKey(Child, 'A', L'a');
    EndLine(Child);

    GetConsoleScreenBufferInfo(Child->hOut, &Info);
    FillConsoleOutputCharacterW(Child->hOut, FILL_CHAR, Info.dwSize.X * Info.dwSize.Y, Zero, &Written);
    SetConsoleCursorPosition(Child->hOut, Zero);
    return TRUE;
}

static
VOID
RunChild(
    _In_ BOOL IsA,
    _In_ PCSTR ParentId)
{
    HANDLE Events[4];
    static const PCWSTR Names[4] = { L"Up1", L"Done1", L"Up2", L"Done2" };
    WCHAR Name[64];
    CHILD Child;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Events); i++)
    {
        /* Named after the parent, so that two runs of the test do not share events */
        StringCchPrintfW(Name, ARRAYSIZE(Name), L"ConsoleHistoryPopup%S-%s", ParentId, Names[i]);
        Events[i] = CreateEventW(NULL, TRUE, FALSE, Name);
    }

    if (!Prepare(&Child))
    {
        ok(0, "No console, error %lu\n", GetLastError());
        return;
    }

    if (IsA)
    {
        /* Esc and F7 work in the popup's own console */
        StartLine(&Child);
        SendKey(&Child, VK_F7, 0);
        ok(WaitForMiddleCell(&Child, TRUE), "No popup after F7\n");
        SendKey(&Child, VK_ESCAPE, 27);
        ok(WaitForMiddleCell(&Child, FALSE), "The popup stays after Esc\n");

        SendKey(&Child, VK_F7, 0);
        ok(WaitForMiddleCell(&Child, TRUE), "No popup after F7\n");

        /* B presses Esc */
        SetEvent(Events[0]);
        ok(WaitForSingleObject(Events[1], STEP_TIMEOUT_MS) == WAIT_OBJECT_0, "B did not finish\n");
        ok(MiddleCell(&Child) != FILL_CHAR, "Esc in another console closed the popup\n");

        /* B presses F7: start again from a known state */
        SendKey(&Child, VK_ESCAPE, 27);
        ok(WaitForMiddleCell(&Child, FALSE), "The popup stays after Esc\n");
        SendKey(&Child, VK_F7, 0);
        ok(WaitForMiddleCell(&Child, TRUE), "No popup after F7\n");
        SetEvent(Events[2]);
        ok(WaitForSingleObject(Events[3], STEP_TIMEOUT_MS) == WAIT_OBJECT_0, "B did not finish\n");
        ok(MiddleCell(&Child) != FILL_CHAR, "F7 in another console closed the popup\n");

        SendKey(&Child, VK_ESCAPE, 27);
        ok(WaitForMiddleCell(&Child, FALSE), "The popup stays after Esc\n");
        EndLine(&Child);
    }
    else
    {
        ok(WaitForSingleObject(Events[0], STEP_TIMEOUT_MS) == WAIT_OBJECT_0, "A did not start\n");
        StartLine(&Child);
        SendKey(&Child, VK_ESCAPE, 27);
        EndLine(&Child);
        SetEvent(Events[1]);

        ok(WaitForSingleObject(Events[2], STEP_TIMEOUT_MS) == WAIT_OBJECT_0, "A did not go on\n");
        StartLine(&Child);
        SendKey(&Child, VK_F7, 0);
        ok(WaitForMiddleCell(&Child, TRUE), "No popup after F7\n");
        SendKey(&Child, VK_ESCAPE, 27);
        ok(WaitForMiddleCell(&Child, FALSE), "The popup stays after Esc\n");
        EndLine(&Child);
        SetEvent(Events[3]);
    }

    for (i = 0; i < ARRAYSIZE(Events); i++)
        CloseHandle(Events[i]);
    CloseHandle(Child.hIn);
    CloseHandle(Child.hOut);
}

START_TEST(ConsoleHistoryPopup)
{
    PROCESS_INFORMATION Process[2];
    STARTUPINFOW Startup;
    WCHAR CommandLine[MAX_PATH + 64];
    char **argv;
    DWORD ExitCode;
    ULONG i;
    BOOL Ret;

    if (winetest_get_mainargs(&argv) >= 4)
    {
        RunChild(!strcmp(argv[2], "a"), argv[3]);
        return;
    }

    for (i = 0; i < 2; i++)
    {
        WCHAR Self[MAX_PATH];

        GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
        StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%s\" ConsoleHistoryPopup %s %lu",
                         Self, i == 0 ? L"a" : L"b", GetCurrentProcessId());
        RtlZeroMemory(&Startup, sizeof(Startup));
        Startup.cb = sizeof(Startup);
        Ret = CreateProcessW(NULL, CommandLine, NULL, NULL, FALSE, CREATE_NEW_CONSOLE,
                             NULL, NULL, &Startup, &Process[i]);
        ok(Ret, "CreateProcessW failed, error %lu\n", GetLastError());
        if (!Ret)
        {
            if (i == 1)
            {
                TerminateProcess(Process[0].hProcess, 1);
                CloseHandle(Process[0].hProcess);
                CloseHandle(Process[0].hThread);
            }
            return;
        }
    }

    for (i = 0; i < 2; i++)
    {
        if (WaitForSingleObject(Process[i].hProcess, 12 * STEP_TIMEOUT_MS) != WAIT_OBJECT_0)
        {
            ok(0, "Child %lu did not exit\n", i);
            TerminateProcess(Process[i].hProcess, 1);
        }
        else
        {
            GetExitCodeProcess(Process[i].hProcess, &ExitCode);
            ok(ExitCode == 0, "Child %lu: %lu failures or exit code %lx\n", i, ExitCode, ExitCode);
        }
        CloseHandle(Process[i].hProcess);
        CloseHandle(Process[i].hThread);
    }
}
