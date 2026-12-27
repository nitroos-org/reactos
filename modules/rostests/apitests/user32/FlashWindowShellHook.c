/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     FlashWindowEx and the shell: what a shell hook window is told of a flash, its end and a stop,
 *              and a shell hook that destroys the flashing window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "precomp.h"

#define SHELL_FLASH (HSHELL_REDRAW | 0x8000)

static HWND g_Watched, g_Front;
static UINT g_ShellMessage;
static char g_Told[64]; /* 'F' for HSHELL_FLASH, 'R' for HSHELL_REDRAW, in the order they came */
static size_t g_Count;
static int g_HookFlashes;
static BOOL g_Destroy;

static LRESULT CALLBACK
ListenerProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    if (Message == g_ShellMessage && (HWND)lParam == g_Watched)
    {
        if ((wParam == SHELL_FLASH || wParam == HSHELL_REDRAW) && g_Count < sizeof(g_Told) - 1)
            g_Told[g_Count++] = (wParam == SHELL_FLASH) ? 'F' : 'R';
        return 0;
    }
    return DefWindowProcW(hwnd, Message, wParam, lParam);
}

static LRESULT CALLBACK
ShellProc(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == SHELL_FLASH && (HWND)wParam == g_Watched)
    {
        g_HookFlashes++;
        if (g_Destroy)
        {
            g_Destroy = FALSE;
            DestroyWindow(g_Watched);
        }
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static void
Pump(DWORD Milliseconds)
{
    DWORD Start = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    } while (GetTickCount() - Start < Milliseconds);
}

static void
Forget(void)
{
    ZeroMemory(g_Told, sizeof(g_Told));
    g_Count = 0;
}

static BOOL
Flash(DWORD Flags, UINT Count, DWORD Timeout)
{
    FLASHWINFO Info = { sizeof(Info), g_Watched, Flags, Count, Timeout };

    return FlashWindowEx(&Info);
}

/* The flashing window behind another window of the same thread, not flashing */
static BOOL
Behind(void)
{
    SetForegroundWindow(g_Watched);
    Flash(FLASHW_STOP, 0, 0);
    SetForegroundWindow(g_Front);
    Pump(200);
    Forget();
    return GetForegroundWindow() == g_Front;
}

/* One request, and all the shell is told until the flash has ended */
static void
Request(int Line, DWORD Flags, UINT Count, BOOL WasOn, DWORD Wait, const char *Expected)
{
    BOOL Result;

    if (!Behind())
    {
        skip("Cannot put a window in the foreground\n");
        return;
    }
    Result = Flash(Flags, Count, 100);
    ok(!!Result == WasOn, "line %d: FlashWindowEx returned %d\n", Line, Result);
    Pump(Wait);
    ok(!strcmp(g_Told, Expected), "line %d: told \"%s\", expected \"%s\"\n", Line, g_Told, Expected);
}

/* A second request while the first one runs: it goes on from the phase the flash is in */
static void
Again(int Line, DWORD Flags, BOOL First, BOOL Second, const char *Expected)
{
    BOOL Result, ResultAgain;

    if (!Behind())
    {
        skip("Cannot put a window in the foreground\n");
        return;
    }
    Result = Flash(Flags, 3, 300);
    ResultAgain = Flash(Flags, 3, 300);
    ok(!!Result == First, "line %d: the first request returned %d\n", Line, Result);
    ok(!!ResultAgain == Second, "line %d: the second request returned %d\n", Line, ResultAgain);
    Pump(3000);
    ok(!strcmp(g_Told, Expected), "line %d: told \"%s\", expected \"%s\"\n", Line, g_Told, Expected);
}

/* The request of another process, which is gone long before the counted flash has run out */
static void
FromAnotherProcess(void)
{
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 64];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    DWORD ExitCode = 0xdead;

    if (!Behind())
    {
        skip("Cannot put a window in the foreground\n");
        return;
    }
    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    wsprintfW(Command, L"\"%s\" FlashWindowShellHook %lu", Path, (ULONG)(ULONG_PTR)g_Watched);
    if (!CreateProcessW(Path, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        ok(0, "CreateProcess failed: %lu\n", GetLastError());
        return;
    }
    ok(WaitForSingleObject(Process.hProcess, 30000) == WAIT_OBJECT_0, "the child did not end\n");
    GetExitCodeProcess(Process.hProcess, &ExitCode);
    ok(ExitCode == 0, "FlashWindowEx of the child returned %lu\n", ExitCode);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    Pump(3000);
    ok(!strcmp(g_Told, "FRFRFRFRF"), "told \"%s\" of the flash of another process\n", g_Told);
}

static HWND
CreatePlain(PCWSTR Title, int y)
{
    return CreateWindowExW(0, L"static", Title, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 10, y, 300, 100,
                           NULL, NULL, NULL, NULL);
}

START_TEST(FlashWindowShellHook)
{
    BOOL (WINAPI *pRegisterShellHookWindow)(HWND);
    BOOL (WINAPI *pDeregisterShellHookWindow)(HWND);
    WNDCLASSW Class = { 0 };
    HWND Listener;
    HHOOK Hook;
    BOOL Result;
    char **argv;

    /* the child of FromAnotherProcess() */
    if (winetest_get_mainargs(&argv) >= 3)
    {
        g_Watched = (HWND)(ULONG_PTR)strtoul(argv[2], NULL, 10);
        ExitProcess(Flash(FLASHW_TRAY | FLASHW_TIMER, 4, 300));
    }

    pRegisterShellHookWindow =(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "RegisterShellHookWindow");
    pDeregisterShellHookWindow = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "DeregisterShellHookWindow");
    if (!pRegisterShellHookWindow || !pDeregisterShellHookWindow)
    {
        skip("No shell hook windows\n");
        return;
    }

    Class.lpfnWndProc = ListenerProc;
    Class.lpszClassName = L"FlashWindowShellHook";
    RegisterClassW(&Class);
    Listener = CreateWindowExW(0, Class.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, NULL, NULL);
    g_ShellMessage = RegisterWindowMessageW(L"SHELLHOOK");
    ok(pRegisterShellHookWindow(Listener), "RegisterShellHookWindow failed: %lu\n", GetLastError());

    g_Watched = CreatePlain(L"flashing", 10);
    g_Front = CreatePlain(L"in front", 130);
    Pump(200);
    if (!Behind())
    {
        skip("Cannot put a window in the foreground\n");
        goto done;
    }

    /* a stop is told, also when nothing flashes */
    Flash(FLASHW_STOP, 0, 0);
    Pump(200);
    ok(!strcmp(g_Told, "R"), "told \"%s\" of a stop\n", g_Told);

    /* on and off in turn; a counted flash ends on */
    Request(__LINE__, FLASHW_TRAY, 0, FALSE, 600, "F");
    Request(__LINE__, FLASHW_TRAY, 1, FALSE, 800, "FRF");
    /* activating the window is told as an activation, not as a redraw */
    SetForegroundWindow(g_Watched);
    Pump(200);
    ok(!strcmp(g_Told, "FRF"), "told \"%s\" after the activation\n", g_Told);
    Request(__LINE__, FLASHW_TRAY, 3, FALSE, 1200, "FRFRFRF");
    Request(__LINE__, FLASHW_TRAY, 4, FALSE, 1400, "FRFRFRFRF");

    /* until the foreground: another window of the same thread in front ends it on the first tick */
    Request(__LINE__, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, FALSE, 800, "FR");
    Request(__LINE__, FLASHW_ALL | FLASHW_TIMERNOFG, 0, TRUE, 800, "RR");

    /* a counted caption flash tells the shell only of its end */
    Request(__LINE__, FLASHW_CAPTION, 3, TRUE, 1200, "F");

    Again(__LINE__, FLASHW_TRAY, FALSE, TRUE, "FRFRFRF");
    Again(__LINE__, FLASHW_ALL, TRUE, FALSE, "RFRFRFF");
    Again(__LINE__, FLASHW_CAPTION, TRUE, FALSE, "F");
    FromAnotherProcess();

    /* stopped while it is on */
    if (Behind())
    {
        Flash(FLASHW_TRAY | FLASHW_TIMER, 100, 2000);
        Pump(200);
        Result = Flash(FLASHW_STOP, 0, 0);
        ok(Result == 32768, "a stop of a flash that is on returned %d\n", Result);
        Pump(2500);
        ok(!strcmp(g_Told, "FR"), "told \"%s\" of a flash and its stop\n", g_Told);
    }

    /* stopped while it is off */
    if (Behind())
    {
        Flash(FLASHW_TRAY | FLASHW_TIMER, 100, 600);
        Pump(900);
        Result = Flash(FLASHW_STOP, 0, 0);
        ok(Result == 0, "a stop of a flash that is off returned %d\n", Result);
        Pump(1500);
        ok(!strcmp(g_Told, "FRR"), "told \"%s\" of a flash and its stop\n", g_Told);
    }

    /* the window in front: the number returned is 32768, nothing is marked, and a flash until foreground is ended
       by its first tick */
    SetForegroundWindow(g_Watched);
    Flash(FLASHW_STOP, 0, 0);
    Pump(200);
    if (GetForegroundWindow() == g_Watched)
    {
        Forget();
        Result = Flash(FLASHW_TRAY, 0, 0);
        ok(Result == 32768, "FlashWindowEx returned %d\n", Result);
        Pump(1200);
        ok(!strcmp(g_Told, "R"), "told \"%s\" of a flash of the window in front\n", g_Told);

        Forget();
        Result = Flash(FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0);
        ok(Result == 32768, "FlashWindowEx returned %d\n", Result);
        Pump(1800);
        ok(!strcmp(g_Told, "RR"), "told \"%s\" of a flash until foreground of the window in front\n", g_Told);
    }
    else
        skip("Cannot put a window in the foreground\n");

    /* FlashWindow is one counted flash of caption and button */
    if (Behind())
    {
        ok(FlashWindow(g_Watched, TRUE), "FlashWindow returned FALSE\n");
        Pump(2000);
        ok(!strcmp(g_Told, "RFF"), "told \"%s\" of FlashWindow\n", g_Told);
    }

    /* a shell hook destroys the window while it is being told of the flash */
    if (Behind())
    {
        Hook = SetWindowsHookExW(WH_SHELL, ShellProc, NULL, GetCurrentThreadId());
        ok(Hook != NULL, "SetWindowsHookEx failed: %lu\n", GetLastError());
        g_HookFlashes = 0;
        g_Destroy = TRUE;
        Flash(FLASHW_TRAY | FLASHW_TIMER, 0, 100);
        Pump(500);
        ok(g_HookFlashes == 1, "the hook was called %d times\n", g_HookFlashes);
        ok(!IsWindow(g_Watched), "the window is still there\n");
        ok(!Flash(FLASHW_TRAY, 0, 0), "a destroyed window can flash\n");
        UnhookWindowsHookEx(Hook);
    }

done:
    if (IsWindow(g_Watched))
        DestroyWindow(g_Watched);
    DestroyWindow(g_Front);
    pDeregisterShellHookWindow(Listener);
    DestroyWindow(Listener);
    UnregisterClassW(Class.lpszClassName, NULL);
}
