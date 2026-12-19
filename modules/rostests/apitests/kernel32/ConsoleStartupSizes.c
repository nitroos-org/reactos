/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A new console starts with a usable size whatever sizes the STARTUPINFO of its creator carries
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* The child reports its console: 0 when the buffer is positive and the window is at least one cell inside it */
static int Child(VOID)
{
    HANDLE hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, 0, NULL);
    CONSOLE_SCREEN_BUFFER_INFO Info;
    DWORD Written;
    COORD Origin = { 0, 0 };

    if (hOut == INVALID_HANDLE_VALUE || !GetConsoleScreenBufferInfo(hOut, &Info))
        return 100;
    printf("buffer %d x %d, window (%d,%d)-(%d,%d)\n", Info.dwSize.X, Info.dwSize.Y,
           Info.srWindow.Left, Info.srWindow.Top, Info.srWindow.Right, Info.srWindow.Bottom);
    if (Info.dwSize.X <= 0 || Info.dwSize.Y <= 0)
        return 1;
    if (Info.srWindow.Left < 0 || Info.srWindow.Top < 0 ||
        Info.srWindow.Right >= Info.dwSize.X || Info.srWindow.Bottom >= Info.dwSize.Y ||
        Info.srWindow.Left > Info.srWindow.Right || Info.srWindow.Top > Info.srWindow.Bottom)
        return 2;
    /* the whole buffer can be written */
    if (!FillConsoleOutputCharacterW(hOut, L'x', (DWORD)Info.dwSize.X * Info.dwSize.Y, Origin, &Written))
        return 3;
    return 0;
}

static const struct
{
    DWORD CountX, CountY, SizeX, SizeY;
    PCSTR What;
} Cases[] =
{
    { 0, 0, 0, 0, "all zero" },
    { 0xFFFF, 0xFFFF, 0, 0, "buffer 65535 (-1)" },
    { 0x8000, 0x8000, 80, 25, "buffer -32768" },
    { 80, 0, 80, 25, "buffer height 0" },
    { 0, 25, 80, 25, "buffer width 0" },
    { 32767, 32767, 80, 25, "buffer 32767 x 32767" },
    { 80, 25, 0xFFFF, 0xFFFF, "window 65535 (-1)" },
    { 80, 25, 0, 0, "window zero" },
    { 40, 10, 200, 100, "window larger than the buffer" },
    { 1, 1, 1, 1, "one cell" },
};

START_TEST(ConsoleStartupSizes)
{
    int argc, i;
    char **argv;
    DWORD Start = GetTickCount();
    WCHAR FileName[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 40];

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3 && !strcmp(argv[2], "child"))
        ExitProcess(Child());

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" ConsoleStartupSizes child", FileName);

    for (i = 0; i < _countof(Cases); i++)
    {
        SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
        STARTUPINFOW Si;
        PROCESS_INFORMATION Pi;
        HANDLE Read, Write;
        DWORD Wait, ExitCode = 1, Count;
        CHAR Output[256];

        if (!CreatePipe(&Read, &Write, &Sa, 0x1000))
            continue;
        SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0);
        RtlZeroMemory(&Si, sizeof(Si));
        Si.cb = sizeof(Si);
        Si.dwFlags = STARTF_USESTDHANDLES | STARTF_USECOUNTCHARS | STARTF_USESIZE;
        Si.hStdOutput = Write;
        Si.hStdError = Write;
        Si.hStdInput = INVALID_HANDLE_VALUE;
        Si.dwXCountChars = Cases[i].CountX;
        Si.dwYCountChars = Cases[i].CountY;
        Si.dwXSize = Cases[i].SizeX;
        Si.dwYSize = Cases[i].SizeY;
        if (!CreateProcessW(FileName, CommandLine, NULL, NULL, TRUE, CREATE_NEW_CONSOLE, NULL, NULL, &Si, &Pi))
        {
            skip("%s: CreateProcess failed with %lu\n", Cases[i].What, GetLastError());
            CloseHandle(Write);
            CloseHandle(Read);
            continue;
        }
        CloseHandle(Write);
        CloseHandle(Pi.hThread);
        Wait = WaitForSingleObject(Pi.hProcess, 60000);
        ok(Wait == WAIT_OBJECT_0, "%s: the child did not exit: %lu\n", Cases[i].What, Wait);
        if (Wait != WAIT_OBJECT_0)
            TerminateProcess(Pi.hProcess, 1);
        else
            GetExitCodeProcess(Pi.hProcess, &ExitCode);
        while (ReadFile(Read, Output, sizeof(Output) - 1, &Count, NULL) && Count)
        {
            Output[Count] = 0;
            printf("%s: %s", Cases[i].What, Output);
        }
        ok(ExitCode == 0, "%s: the new console is not usable (%lu: 1 buffer, 2 window, 3 fill, 100 no console)\n",
           Cases[i].What, ExitCode);
        CloseHandle(Read);
        CloseHandle(Pi.hProcess);
    }
    printf("ConsoleStartupSizes: %lu ms\n", GetTickCount() - Start);
}
