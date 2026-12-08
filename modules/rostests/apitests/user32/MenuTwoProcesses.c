/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test TrackPopupMenu in a second process while a menu is tracked in the first
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The first process tracks a popup menu that a timer of its own ends after LONG_MS with EndMenu, and starts the second
 * process after START_MS. The second process creates a window, asks to become the foreground window and tracks a popup
 * menu that its own timer ends after SHORT_MS. Measured on Windows 10: the second process is not the foreground
 * window while the menu of the first is tracked, its menu runs until its own EndMenu, and the first menu runs until
 * its own EndMenu: neither ends the other one early.
 */

#include "precomp.h"

#define LONG_MS     1500
#define SHORT_MS    400
#define START_MS    250

static VOID CALLBACK
EndMenuTimer(HWND hwnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    KillTimer(hwnd, Id);
    EndMenu();
}

/* Leaves a menu that EndMenu did not end, so that a failure does not hang the test */
static VOID CALLBACK
FailsafeTimer(HWND hwnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    KillTimer(hwnd, Id);
    PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
}

static LRESULT CALLBACK
OwnerProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

/* Creates the window and the menu, tracks the menu until the timer ends it, returns the time it took (-1: failed) */
static LONG
TrackOne(UINT TimerMs, BOOL *pForeground)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    HMENU hMenu;
    DWORD Start, Time;

    wc.lpfnWndProc = OwnerProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MenuTwoProcesses";
    RegisterClassW(&wc);

    hwnd = CreateWindowExW(0, wc.lpszClassName, L"owner", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 20, 20, 300, 300, NULL, NULL,
                           wc.hInstance, NULL);
    hMenu = CreatePopupMenu();
    if (!hwnd || !hMenu)
        return -1;
    AppendMenuW(hMenu, MF_STRING, 1, L"One");
    AppendMenuW(hMenu, MF_STRING, 2, L"Two");
    SetForegroundWindow(hwnd);
    if (pForeground)
        *pForeground = (GetForegroundWindow() == hwnd);

    SetTimer(hwnd, 1, TimerMs, EndMenuTimer);
    SetTimer(hwnd, 2, TimerMs + 2500, FailsafeTimer);
    Start = GetTickCount();
    TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, 60, 60, 0, hwnd, NULL);
    Time = GetTickCount() - Start;
    KillTimer(hwnd, 1);
    KillTimer(hwnd, 2);
    DestroyMenu(hMenu);
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return (LONG)Time;
}

static DWORD WINAPI
StartSecond(PVOID Param)
{
    char Self[MAX_PATH], CommandLine[MAX_PATH + 40];
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    DWORD *pExitCode = Param;

    Sleep(START_MS);
    GetModuleFileNameA(NULL, Self, sizeof(Self));
    sprintf(CommandLine, "\"%s\" MenuTwoProcesses child", Self);
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info))
    {
        ok(0, "CreateProcess failed: %lu\n", GetLastError());
        return 0;
    }
    ok(WaitForSingleObject(Info.hProcess, 20000) == WAIT_OBJECT_0, "the second process did not exit\n");
    GetExitCodeProcess(Info.hProcess, pExitCode);
    CloseHandle(Info.hThread);
    CloseHandle(Info.hProcess);
    return 0;
}

START_TEST(MenuTwoProcesses)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    DWORD ExitCode = 0xFFFFFFFF;
    HANDLE hThread;
    LONG Time;
    BOOL Foreground = FALSE;

    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        /* The exit code carries the time of the menu in units of 10 ms, 255 = failed */
        Time = TrackOne(SHORT_MS, &Foreground);
        ExitProcess(Time < 0 ? 255 : (((Time + 5) / 10) < 250 ? ((Time + 5) / 10) : 250));
        return;
    }

    hThread = CreateThread(NULL, 0, StartSecond, &ExitCode, 0, NULL);
    Time = TrackOne(LONG_MS, NULL);
    WaitForSingleObject(hThread, 30000);
    CloseHandle(hThread);

    trace("menu of the first process %ld ms, menu of the second %lu ms\n", Time, ExitCode * 10);
    ok(ExitCode != 255 && ExitCode != 0xFFFFFFFF, "the second process failed (exit code %lu)\n", ExitCode);
    ok(Time >= LONG_MS - 200, "the menu of the first process ended at %ld ms, before its own timer (%d ms)\n", Time, LONG_MS);
    ok(Time < LONG_MS + 1000, "EndMenu of the first process did not end its menu: %ld ms (timer at %d ms)\n", Time, LONG_MS);
    ok(ExitCode * 10 >= SHORT_MS - 50, "the menu of the second process ended at %lu ms, before its own timer (%d ms)\n",
       ExitCode * 10, SHORT_MS);
}
