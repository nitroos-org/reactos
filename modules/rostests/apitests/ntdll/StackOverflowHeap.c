/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A stack overflow inside the heap functions ends the process with STATUS_STACK_OVERFLOW
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Each case runs in a child process with a time limit, so a hang is a failure line and not a hung test, and the
 * child is ended by its own process handle. After the first child that does not end the test stops, so a build
 * where they hang costs at most CHILD_TIME_LIMIT_MS + CHILD_END_WAIT_MS for it, and the children that end with
 * another code only their own run time. In the child one thread takes a block of the process heap in every
 * level of a recursion without end while another thread takes and frees blocks. Where the stack runs out inside the
 * heap code depends on the size of the frames, so the child runs with several frame sizes. With no handler the
 * process ends with STATUS_STACK_OVERFLOW whatever the code was doing, and no case keeps running.
 */

#include "precomp.h"

#define CHILD_TIME_LIMIT_MS 5000
#define CHILD_END_WAIT_MS   3000

static volatile LONG g_Depth;
static volatile LONG g_ContenderLoops;
static PVOID volatile g_Block;
static ULONG g_Pad;     /* more stack in each frame */

static VOID (*volatile g_Touch)(volatile char *);

static VOID TouchBuffer(volatile char *Buffer)
{
    Buffer[0]++;
}

static
__declspec(noinline)
ULONG
Recurse(ULONG Level)
{
    volatile char Buffer[256];

    Buffer[0] = (char)Level;
    g_Touch(Buffer);
    if (g_Pad)
    {
        volatile char *Pad = _alloca(g_Pad);

        Pad[0] = 1;
        Pad[g_Pad - 1] = 1;
    }
    g_Block = HeapAlloc(GetProcessHeap(), 0, 64);
    g_Depth++;
    return Recurse(Level + 1) + Buffer[0];
}

static
DWORD
WINAPI
HeapContender(LPVOID Context)
{
    for (;;)
    {
        PVOID p = HeapAlloc(GetProcessHeap(), 0, 48);

        if (p)
            HeapFree(GetProcessHeap(), 0, p);
        g_ContenderLoops++;
    }
    return 0;
}

static
DWORD
RunChildProcess(ULONG Pad, DWORD *pElapsed)
{
    WCHAR FileName[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 64];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    DWORD ExitCode = 0xFFFFFFFF, Start = GetTickCount();

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" StackOverflowHeap child %lu", FileName, Pad);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        ok(0, "CreateProcess failed with %lu\n", GetLastError());
        return ExitCode;
    }
    CloseHandle(ProcessInfo.hThread);
    if (WaitForSingleObject(ProcessInfo.hProcess, CHILD_TIME_LIMIT_MS) != WAIT_OBJECT_0)
    {
        ExitCode = 0xDEAD0000;
        TerminateProcess(ProcessInfo.hProcess, 0xDEAD);
        WaitForSingleObject(ProcessInfo.hProcess, CHILD_END_WAIT_MS);
    }
    else
    {
        GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);
    }
    CloseHandle(ProcessInfo.hProcess);
    *pElapsed = GetTickCount() - Start;
    return ExitCode;
}

START_TEST(StackOverflowHeap)
{
    /* frame sizes where the stack ran out inside the heap code on the builds this was written on, and a few that did not */
    static const ULONG Pads[] =
    {
        0, 8, 16, 24, 32, 56, 64, 88, 96, 120, 136, 200, 264, 272, 296, 344, 360, 456, 504, 760, 840
    };
    char **argv;
    int argc;
    ULONG i;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        g_Pad = strtoul(argv[3], NULL, 10);
        g_Touch = TouchBuffer;
        CloseHandle(CreateThread(NULL, 0, HeapContender, NULL, 0, NULL));
        Recurse(0);
        ExitProcess(0xE0);
    }

    for (i = 0; i < _countof(Pads); i++)
    {
        DWORD Elapsed = 0;
        DWORD ExitCode = RunChildProcess(Pads[i], &Elapsed);

        ok(ExitCode == STATUS_STACK_OVERFLOW, "frame padding %lu: exit code 0x%08lx after %lu ms, expected 0x%08lx\n",
           Pads[i], ExitCode, Elapsed, (DWORD)STATUS_STACK_OVERFLOW);
        if (ExitCode == 0xDEAD0000)
            break;
    }
}
