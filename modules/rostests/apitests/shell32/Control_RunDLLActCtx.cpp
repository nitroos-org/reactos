/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Control_RunDLLW with a file that cannot be used as a control panel applet
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/* The expectations are ReactOS behaviour: the caller's activation context is the active one after the call, and a
 * 64-bit rundll32 given a 32-bit applet ends without an unhandled exception. What Windows shows in that case is not
 * measured and not checked. */

#include "shelltest.h"

#include <stdio.h>

extern "C"
void WINAPI Control_RunDLLW(HWND hWnd, HINSTANCE hInst, LPCWSTR cmd, DWORD nCmdShow);

/* A dll with an applet manifest (resource 123) and no CPlApplet export */
static void TestNoAppletExport(void)
{
    WCHAR Path[MAX_PATH];
    HANDLE Before = NULL, After = NULL;

    GetSystemDirectoryW(Path, MAX_PATH);
    wcscat(Path, L"\\shell32.dll");

    ok(GetCurrentActCtx(&Before), "GetCurrentActCtx failed: %lu\n", GetLastError());
    Control_RunDLLW(GetDesktopWindow(), 0, Path, 0);
    ok(GetCurrentActCtx(&After), "GetCurrentActCtx failed: %lu\n", GetLastError());
    ok(After == Before, "the active activation context changed: %p before, %p after\n", Before, After);
    if (Before)
        ReleaseActCtx(Before);
    if (After)
        ReleaseActCtx(After);
}

/* The 64-bit rundll32 with a 32-bit dll that has an applet manifest (shell32.dll of SysWOW64), run under this test as
 * its debugger */
static void TestRundll32OtherBitness(void)
{
    WCHAR Wow64Dir[MAX_PATH], SysDir[MAX_PATH], Applet[MAX_PATH], App[MAX_PATH], Cmd[3 * MAX_PATH];
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    DEBUG_EVENT Event;
    DWORD Start, ExitCode = STILL_ACTIVE, Unhandled = 0;
    PVOID UnhandledAddress = NULL;
    BOOL Ended = FALSE;

    if (sizeof(void *) != 8)
    {
        skip("not a 64-bit test program\n");
        return;
    }
    if (!GetSystemWow64DirectoryW(Wow64Dir, MAX_PATH))
    {
        skip("no SysWOW64\n");
        return;
    }
    swprintf(Applet, _countof(Applet), L"%ls\\shell32.dll", Wow64Dir);
    if (GetFileAttributesW(Applet) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%ls not found\n", Applet);
        return;
    }
    GetSystemDirectoryW(SysDir, MAX_PATH);
    swprintf(App, _countof(App), L"%ls\\rundll32.exe", SysDir);
    swprintf(Cmd, _countof(Cmd), L"\"%ls\" shell32.dll,Control_RunDLL \"%ls\"", App, Applet);

    if (!CreateProcessW(App, Cmd, NULL, NULL, FALSE, DEBUG_ONLY_THIS_PROCESS, NULL, NULL, &Si, &Pi))
    {
        ok(0, "CreateProcessW failed: %lu\n", GetLastError());
        return;
    }

    Start = GetTickCount();
    while (!Ended && GetTickCount() - Start < 30000)
    {
        DWORD Status = DBG_CONTINUE;

        if (!WaitForDebugEvent(&Event, 1000))
            continue;
        switch (Event.dwDebugEventCode)
        {
            case EXCEPTION_DEBUG_EVENT:
            {
                EXCEPTION_RECORD *Rec = &Event.u.Exception.ExceptionRecord;

                if (Rec->ExceptionCode == (DWORD)EXCEPTION_BREAKPOINT && Event.u.Exception.dwFirstChance)
                    break;
                if (!Event.u.Exception.dwFirstChance)
                {
                    Unhandled = Rec->ExceptionCode;
                    UnhandledAddress = Rec->ExceptionAddress;
                    TerminateProcess(Pi.hProcess, Unhandled);
                }
                Status = DBG_EXCEPTION_NOT_HANDLED;
                break;
            }
            case CREATE_PROCESS_DEBUG_EVENT:
                if (Event.u.CreateProcessInfo.hFile)
                    CloseHandle(Event.u.CreateProcessInfo.hFile);
                break;
            case LOAD_DLL_DEBUG_EVENT:
                if (Event.u.LoadDll.hFile)
                    CloseHandle(Event.u.LoadDll.hFile);
                break;
            case EXIT_PROCESS_DEBUG_EVENT:
                ExitCode = Event.u.ExitProcess.dwExitCode;
                Ended = TRUE;
                break;
        }
        ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, Status);
    }

    ok(Ended, "rundll32 did not end\n");
    ok(Unhandled == 0, "rundll32 raised the unhandled exception 0x%08lx at %p\n", Unhandled, UnhandledAddress);
    ok(ExitCode == 0, "rundll32 exit code 0x%08lx\n", ExitCode);
    if (!Ended)
    {
        TerminateProcess(Pi.hProcess, 1);
        DebugActiveProcessStop(Pi.dwProcessId);
    }
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
}

START_TEST(Control_RunDLLActCtx)
{
    TestNoAppletExport();
    TestRundll32OtherBitness();
}
